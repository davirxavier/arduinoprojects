//
// Created by xav on 11/21/26.
//

#ifndef STAND_MIXER_CONTROLLER_MOTOR_H
#define STAND_MIXER_CONTROLLER_MOTOR_H

#include <Arduino.h>
#include <QuickPID.h>
#include <driver/gptimer.h>
#include <driver/gpio.h>

// --------------------------------------------------
// Configuration
// --------------------------------------------------

constexpr uint32_t FIRING_DELAY_MIN = 500;
constexpr uint32_t FIRING_DELAY_MAX = 7500;
constexpr uint32_t GATE_PULSE_US = 100;
constexpr uint32_t PID_INTERVAL_MS = 15;
constexpr uint64_t IDLE_ALARM_COUNT_US = 1000000ULL;
constexpr uint32_t LOG_INTERVAL_MS = 100;

// --------------------------------------------------
// PID
// --------------------------------------------------

inline float setpoint = 0.0f;
inline float input = 0.0f;
inline float output = 5000.0f;

inline float Kp = 2.0f;
inline float Ki = 0.0f;
inline float Kd = 0.0f;

inline QuickPID pid(&input, &output, &setpoint, Kp, Ki, Kd, QuickPID::Action::reverse);

// --------------------------------------------------
// TRIAC state
// --------------------------------------------------

enum class GatePhase : uint8_t
{
    IDLE,
    WAIT_FIRE,
    PULSE_ACTIVE
};

inline gptimer_handle_t triac_timer = nullptr;
inline portMUX_TYPE motor_mux = portMUX_INITIALIZER_UNLOCKED;
inline uint32_t current_firing_delay = FIRING_DELAY_MAX;

inline volatile uint32_t active_firing_delay = FIRING_DELAY_MAX;
inline volatile GatePhase gate_phase = GatePhase::IDLE;
inline volatile bool triac_enabled = false;

static IRAM_ATTR void arm_gptimer_alarm_isr(gptimer_handle_t timer, uint64_t alarm_count_us)
{
    gptimer_alarm_config_t alarm = {};
    alarm.alarm_count = alarm_count_us;
    alarm.flags.auto_reload_on_alarm = false;
    gptimer_set_alarm_action(timer, &alarm);
}

inline void motor_set_firing_delay(uint32_t delay_us)
{
    if (delay_us < FIRING_DELAY_MIN)
    {
        delay_us = FIRING_DELAY_MIN;
    }

    if (delay_us > FIRING_DELAY_MAX)
    {
        delay_us = FIRING_DELAY_MAX;
    }

    portENTER_CRITICAL(&motor_mux);
    current_firing_delay = delay_us;
    portEXIT_CRITICAL(&motor_mux);
}

inline uint32_t motor_get_firing_delay()
{
    uint32_t delay;
    portENTER_CRITICAL(&motor_mux);
    delay = current_firing_delay;
    portEXIT_CRITICAL(&motor_mux);
    return delay;
}

static IRAM_ATTR uint32_t motor_get_firing_delay_isr()
{
    uint32_t delay;
    portENTER_CRITICAL_ISR(&motor_mux);
    delay = current_firing_delay;
    portEXIT_CRITICAL_ISR(&motor_mux);
    return delay;
}

inline bool IRAM_ATTR triac_timer_isr(gptimer_handle_t timer, const gptimer_alarm_event_data_t* event_data, void* user_ctx)
{
    if (!triac_enabled)
    {
        gpio_set_level((gpio_num_t)MOTOR_PULSE_PIN, 0);
        gate_phase = GatePhase::IDLE;
        arm_gptimer_alarm_isr(timer, IDLE_ALARM_COUNT_US);
        return false;
    }

    if (gate_phase == GatePhase::WAIT_FIRE)
    {
        gpio_set_level((gpio_num_t)MOTOR_PULSE_PIN, 1);
        gate_phase = GatePhase::PULSE_ACTIVE;
        arm_gptimer_alarm_isr(timer, (uint64_t)active_firing_delay + GATE_PULSE_US);
    }
    else if (gate_phase == GatePhase::PULSE_ACTIVE)
    {
        gpio_set_level((gpio_num_t)MOTOR_PULSE_PIN, 0);
        gate_phase = GatePhase::IDLE;
        arm_gptimer_alarm_isr(timer, IDLE_ALARM_COUNT_US);
    }

    return false;
}

inline void IRAM_ATTR zero_cross_isr()
{
    gpio_set_level((gpio_num_t)MOTOR_PULSE_PIN, 0);

    if (!triac_enabled)
    {
        gate_phase = GatePhase::IDLE;
        return;
    }

    uint32_t delay_us = motor_get_firing_delay_isr();
    active_firing_delay = delay_us;
    gate_phase = GatePhase::WAIT_FIRE;

    gptimer_set_raw_count(triac_timer, 0);
    arm_gptimer_alarm_isr(triac_timer, (uint64_t)delay_us);
}

inline void triac_timer_setup()
{
    gptimer_config_t config = {};
    config.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    config.direction = GPTIMER_COUNT_UP;
    config.resolution_hz = 1000000; // 1 MHz -> 1 tick = 1 us

    ESP_ERROR_CHECK(gptimer_new_timer(&config, &triac_timer));

    gptimer_event_callbacks_t callbacks = {};
    callbacks.on_alarm = triac_timer_isr;

    ESP_ERROR_CHECK(gptimer_register_event_callbacks(triac_timer, &callbacks, nullptr));
    ESP_ERROR_CHECK(gptimer_enable(triac_timer));
    ESP_ERROR_CHECK(gptimer_start(triac_timer));
}


static void motor_controller_task(void* parameter)
{
    TickType_t last_wake = xTaskGetTickCount();
    uint32_t last_log = 0;

    while (true)
    {
        if (triac_enabled && setpoint > 0)
        {
            input = (float)rpm_get();
            pid.Compute();
            motor_set_firing_delay((uint32_t)output);
        }
        else
        {
            input = 0;
            output = FIRING_DELAY_MAX;
            motor_set_firing_delay(FIRING_DELAY_MAX);
        }

        if (millis() - last_log >= LOG_INTERVAL_MS)
        {
            last_log = millis();

            Serial.printf(
                "EN:%d | SP:%.1f | RPM:%.1f | PID:%.1f | DELAY:%lu | ACCEPTED:%lu | REJECTED:%lu\n",
                triac_enabled,
                setpoint,
                input,
                output,
                (unsigned long)motor_get_firing_delay(),
                (unsigned long)rpm_get_accepted_pulses(),
                (unsigned long)rpm_get_rejected_pulses()
            );
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(PID_INTERVAL_MS));
    }
}

inline void motor_setup()
{
    pid.SetOutputLimits(FIRING_DELAY_MIN, FIRING_DELAY_MAX);
    pid.SetSampleTimeUs(PID_INTERVAL_MS * 1000);
    pid.SetMode(QuickPID::Control::automatic);

    pinMode(MOTOR_PULSE_PIN, OUTPUT);
    digitalWrite(MOTOR_PULSE_PIN, LOW);
    pinMode(ZERO_CROSS_PIN, INPUT);

    triac_timer_setup();
    triac_enabled = false;
    gate_phase = GatePhase::IDLE;

    attachInterrupt(digitalPinToInterrupt(ZERO_CROSS_PIN), zero_cross_isr, FALLING);
    xTaskCreate(motor_controller_task, "MOTOR CONTROL TASK", 3072, nullptr, 10, nullptr);
}

inline void motor_enable()
{
    portENTER_CRITICAL(&motor_mux);
    triac_enabled = true;
    gate_phase = GatePhase::IDLE;
    portEXIT_CRITICAL(&motor_mux);
}

inline void motor_disable()
{
    portENTER_CRITICAL(&motor_mux);
    triac_enabled = false;
    gate_phase = GatePhase::IDLE;
    current_firing_delay = FIRING_DELAY_MAX;
    portEXIT_CRITICAL(&motor_mux);

    gpio_set_level((gpio_num_t)MOTOR_PULSE_PIN, 0);
}

inline void motor_set_setpoint(float rpm)
{
    setpoint = rpm;
}

inline float motor_get_setpoint()
{
    return setpoint;
}

#endif // STAND_MIXER_CONTROLLER_MOTOR_H