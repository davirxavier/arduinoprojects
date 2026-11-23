
#ifndef STAND_MIXER_CONTROLLER_RPM_H
#define STAND_MIXER_CONTROLLER_RPM_H

#include <Arduino.h>
#include <esp_timer.h>

constexpr uint32_t PULSES_PER_REVOLUTION = 1;
constexpr uint32_t TIMEOUT_US = 1500000;
constexpr uint32_t MAX_VALID_RPM = 5000;

constexpr uint32_t MIN_PULSE_INTERVAL_US =
    60000000UL / (MAX_VALID_RPM * PULSES_PER_REVOLUTION);

inline portMUX_TYPE rpm_mux = portMUX_INITIALIZER_UNLOCKED;

inline uint32_t current_rpm = 0;
inline uint32_t last_pulse_us = 0;
inline uint32_t accepted_pulses = 0;
inline uint32_t rejected_pulses = 0;

static void IRAM_ATTR rpm_interrupt()
{
    uint32_t now = (uint32_t)esp_timer_get_time();

    portENTER_CRITICAL_ISR(&rpm_mux);

    uint32_t last = last_pulse_us;

    if (last == 0)
    {
        last_pulse_us = now;
        portEXIT_CRITICAL_ISR(&rpm_mux);
        return;
    }

    uint32_t elapsed = now - last;

    if (elapsed < MIN_PULSE_INTERVAL_US)
    {
        rejected_pulses++;
        portEXIT_CRITICAL_ISR(&rpm_mux);
        return;
    }

    last_pulse_us = now;
    accepted_pulses++;

    current_rpm = 60000000UL / elapsed / PULSES_PER_REVOLUTION;

    portEXIT_CRITICAL_ISR(&rpm_mux);
}

static void rpm_timeout_task(void* parameter)
{
    while (true)
    {
        uint32_t now = (uint32_t)esp_timer_get_time();

        portENTER_CRITICAL(&rpm_mux);

        if (last_pulse_us == 0 ||
            (uint32_t)(now - last_pulse_us) > TIMEOUT_US)
        {
            current_rpm = 0;
        }

        portEXIT_CRITICAL(&rpm_mux);

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

inline void rpm_setup(int pin)
{
    pinMode(pin, INPUT);

    attachInterrupt(
        digitalPinToInterrupt(pin),
        rpm_interrupt,
        FALLING
    );

    xTaskCreate(
        rpm_timeout_task,
        "RPM Timeout",
        2048,
        nullptr,
        10,
        nullptr
    );
}

inline uint32_t rpm_get()
{
    uint32_t rpm;

    portENTER_CRITICAL(&rpm_mux);
    rpm = current_rpm;
    portEXIT_CRITICAL(&rpm_mux);

    return rpm;
}

inline uint32_t rpm_get_accepted_pulses()
{
    uint32_t count;

    portENTER_CRITICAL(&rpm_mux);
    count = accepted_pulses;
    portEXIT_CRITICAL(&rpm_mux);

    return count;
}

inline uint32_t rpm_get_rejected_pulses()
{
    uint32_t count;

    portENTER_CRITICAL(&rpm_mux);
    count = rejected_pulses;
    portEXIT_CRITICAL(&rpm_mux);

    return count;
}

inline void rpm_reset()
{
    portENTER_CRITICAL(&rpm_mux);

    last_pulse_us = 0;
    current_rpm = 0;
    accepted_pulses = 0;
    rejected_pulses = 0;

    portEXIT_CRITICAL(&rpm_mux);
}

#endif
