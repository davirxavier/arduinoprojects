#include <Arduino.h>

#define MOTOR_EN_PIN 0
#define MOTOR_PULSE_PIN 5
#define RPM_PIN 10
#define ZERO_CROSS_PIN 6
#define POT_PIN 1

#define POT_MAX_READS 20
#define POT_READ_DELAY 5

#include "rpm.h"
#include "motor.h"

unsigned long last_pot_reading = 0;
bool motor_is_on = false;

uint16_t pot_readings[POT_MAX_READS]{};
size_t current_pot_reading = 0;

void motor(bool on)
{
    if (motor_is_on == on)
    {
        return;
    }

    if (on)
    {
        digitalWrite(MOTOR_EN_PIN, HIGH);
        delay(20);
        motor_enable();
    }
    else
    {
        motor_disable();
        delay(20);
        digitalWrite(MOTOR_EN_PIN, LOW);
    }

    motor_is_on = on;
}

int speed_to_rpm(int speed)
{
    constexpr int speed_table[13] = {
        [0]  = 0,     // OFF
        [1]  = 120,   // Gentle fold / stir
        [2]  = 180,   // Slow mixing / dry ingredients
        [3]  = 240,   // Dough kneading
        [4]  = 310,   // Creaming butter & sugar
        [5]  = 390,   // Medium-low
        [6]  = 480,   // Medium / batters
        [7]  = 580,   // Medium-high
        [8]  = 690,   // Beating
        [9]  = 810,   // Whipping cream / egg whites
        [10] = 920,   // Fast whipping
        [11] = 1010,  // Near-max whipping
        [12] = 1100   // Max output RPM
    };

    if (speed <= 0) {
        return 0;
    }
    if (speed >= 12) {
        return speed_table[12];
    }
    return speed_table[speed];
}

int read_knob_speed(int rawAdc)
{
    static int currentSpeed = 0;
    const int hys = 10;

    // Thresholds halfway between measured centers:
    // 0: 4095, 1: 3570, 2: 3502, 3: 3428, 4: 3343, 5: 3253,
    // 6: 3066, 7: 2827, 8: 2494, 9: 2231, 10: 1944, 11: 1579, 12: 294
    const int bounds[12] = {
        3832, // >= 3832 -> Speed 0 (OFF)
        3536, // >= 3536 -> Speed 1
        3466, // >= 3466 -> Speed 2
        3386, // >= 3386 -> Speed 3
        3298, // >= 3298 -> Speed 4
        3159, // >= 3159 -> Speed 5
        2946, // >= 2946 -> Speed 6
        2661, // >= 2661 -> Speed 7
        2363, // >= 2363 -> Speed 8
        2088, // >= 2088 -> Speed 9
        1762, // >= 1762 -> Speed 10
        937 // >= 937  -> Speed 11, else Speed 12
    };

    int candidate = 12;
    for (int s = 0; s < 12; s++)
    {
        int thresh = bounds[s];
        if (s < currentSpeed)
        {
            thresh += hys; // Slightly harder to drop to a lower speed number (higher ADC)
        }
        else if (s > currentSpeed)
        {
            thresh -= hys; // Slightly harder to jump to a higher speed number (lower ADC)
        }
        if (rawAdc >= thresh)
        {
            candidate = s;
            break;
        }
    }

    currentSpeed = candidate;
    return currentSpeed;
}

void heartbeat_task(void* parameter)
{
    while (true) {
        Serial.println("HEARTBEAT");
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void setup()
{
    Serial.begin(115200);
    pinMode(MOTOR_EN_PIN, OUTPUT);
    pinMode(MOTOR_PULSE_PIN, OUTPUT);
    digitalWrite(MOTOR_PULSE_PIN, LOW);

    pinMode(POT_PIN, INPUT);
    rpm_setup(RPM_PIN);
    motor_setup();
    motor(false);

    // Call once in setup():
    xTaskCreate(heartbeat_task, "Heartbeat", 2048, nullptr, 1, nullptr);
}

void loop()
{
    if (millis() - last_pot_reading > POT_READ_DELAY)
    {
        pot_readings[current_pot_reading] = analogRead(POT_PIN);
        current_pot_reading++;

        if (current_pot_reading >= POT_MAX_READS)
        {
            current_pot_reading = 0;
            uint32_t avg = 0;
            for (unsigned short pot_reading : pot_readings)
            {
                avg += pot_reading;
            }
            avg /= POT_MAX_READS;

            int speed = read_knob_speed(avg);
            motor_set_setpoint(speed_to_rpm(speed));
            motor(speed > 0);
        }

        last_pot_reading = millis();
    }
}
