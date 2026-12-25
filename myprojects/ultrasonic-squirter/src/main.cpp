#include <Arduino.h>
#include <NewPing.h>

#define ENABLE_LOGGING
#define ESP_CONFIG_PAGE_ENABLE_LOGGING
#include <esp-config-page.h>
#include <capacitance.h>
#include <secrets.h>

#define MQTTO_ENABLE_LOGGING
#include <Mosquetteer.h>

#define TRIGGER_PIN 8
#define ECHO_PIN 7
#define PUMP_PIN 1
#define PING_DELAY_MS 50
#define PING_READINGS 30
#define PING_IGNORE_OUTLIERS 7

#define POWER_ID "power"
#define EVENT_ID "events"
#define MIN_DISTANCE_CM 10

const char *events[] = {
    "SCAN_ERROR"
};
constexpr int eventsLen = 1;

enum Status
{
    SQUIRT_SCANNING = 0,
    SQUIRT_WATER_LEVEL_LOW = 1,
    SQUIRT_SCAN_ERROR = 2,
};

Status currentStatus = SQUIRT_SCANNING;

const char *deviceName = "Esguichar";
constexpr char boardName[] = "ESP-SQUIRTER-1";
constexpr char apPass[] = "adminadmin";

NewPing sonar(TRIGGER_PIN, ECHO_PIN, 200);

unsigned long squirtTimeout = 0;
uint8_t successiveSquirtCount = 0;
unsigned long successiveSquirtResetTimer = 0;

ESP_CONFIG_PAGE::WEBSERVER_T server(80);
Mosquetteer mqtt;

bool isOn = true;

constexpr int pumpOnTime = 400;
constexpr int minPower = 90;
constexpr int maxPower = 100;
constexpr int triggerDistanceCm = 42;
unsigned long timesReadingZero = 0;

bool hasValue(const char* str)
{
    return str != nullptr && strlen(str) > 0;
}

int getPumpPower(unsigned long distanceCm)
{
    if (minPower >= maxPower)
    {
        return maxPower;
    }

    // pumpOnTime = constrain(map(distanceCm, MIN_DISTANCE_CM, triggerDistanceCm, MIN_PUMP_ON_TIME, MAX_PUMP_ON_TIME), MIN_PUMP_ON_TIME, MAX_PUMP_ON_TIME);
    return constrain(map(map(distanceCm, MIN_DISTANCE_CM, triggerDistanceCm, minPower, maxPower), 0, 100, 10, 255), 10, 255);
}

int compareULong(const void* a, const void* b) {
    unsigned long valA = *(unsigned long*)a;
    unsigned long valB = *(unsigned long*)b;

    if (valA < valB) return -1;
    if (valA > valB) return 1;
    return 0;
}

void usTask(void *arg)
{
    TickType_t interval = pdMS_TO_TICKS(PING_DELAY_MS);
    TickType_t lastWake = xTaskGetTickCount();

    static unsigned long pingReadings[PING_READINGS] = {};
    static uint8_t currentReading = 0;

    while (true)
    {
        if (!isOn)
        {
            vTaskDelayUntil(&lastWake, interval);
            continue;
        }

        portENTER_CRITICAL(&capacitanceSpinlock);
        unsigned long ping = sonar.ping_cm();
        portEXIT_CRITICAL(&capacitanceSpinlock);

        pingReadings[currentReading] = ping;
        currentReading++;

        if (currentReading >= PING_READINGS)
        {
            qsort(pingReadings, PING_READINGS, sizeof(unsigned long), compareULong);

            unsigned long average = 0;
            for (size_t i = PING_IGNORE_OUTLIERS; i < PING_READINGS-PING_IGNORE_OUTLIERS; i++)
            {
                average = average + pingReadings[i];
            }
            average = average / (PING_READINGS-(PING_IGNORE_OUTLIERS*2));

            LOG("Average: ");
            LOG(average);
            LOGN("cm");

            if (average == 0)
            {
                timesReadingZero++;
            }

            if (average == 0 && timesReadingZero >= 20)
            {
                LOGN("Error reading distance.");
                if (currentStatus != SQUIRT_SCAN_ERROR)
                {
                    currentStatus = SQUIRT_SCAN_ERROR;
                    mqtt.sendState(EVENT_ID, events[0]);
                }
            }
            else if (average < triggerDistanceCm) {
                timesReadingZero = 0;
                LOGN("Squirt set.");

                ledcWrite(PUMP_PIN, getPumpPower(average < MIN_DISTANCE_CM ? MIN_DISTANCE_CM : average));
                vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(pumpOnTime));
                ledcWrite(PUMP_PIN, 0);

                squirtTimeout = millis();

                successiveSquirtCount++;
                successiveSquirtResetTimer = millis();
                currentStatus = SQUIRT_SCANNING;
            }

            currentReading = 0;
        }

        vTaskDelayUntil(&lastWake, interval);
    }
}

void setup()
{
#ifdef ENABLE_LOGGING
    Serial.begin(115200);
#endif

    delay(1500);

    ESP_CONFIG_PAGE::setAPConfig(boardName, apPass);
    ESP_CONFIG_PAGE::tryConnectWifi(false, 5000);

    ESP_CONFIG_PAGE::initModules(&server, ADMIN_USER, ADMIN_PASS, boardName);
    server.begin();

    mqtt.setClientConfig(MQTT_URL, MQTT_USER, MQTT_PASS);
    mqtt.setDeviceInfo("esp_sqrt", "Squirter");
    mqtt.setTlsConfig(cacert);

    mqtt.define(POWER_ID, "Power", MosquetteerShared::SWITCH, nullptr);
    mqtt.onCommand(POWER_ID, [](const MosquetteerProp &prop)
    {
        isOn = prop.isOnState();
        mqtt.sendState(POWER_ID, prop.isOnState());
    });

    MosquetteerShared::EventConfig eventConfig{};
    eventConfig.eventTypes = events;
    eventConfig.eventTypeCount = eventsLen;
    mqtt.define(EVENT_ID, "Events", MosquetteerShared::EVENT, &eventConfig);
    mqtt.begin();

    ledcAttach(PUMP_PIN, 500, 8);
    ledcWrite(PUMP_PIN, 0);

    xTaskCreate(
        usTask,
        "ustask",
        4096,
        nullptr,
        3,
        nullptr);

    LOGN("Started");
}

void loop()
{
    server.handleClient();
    ESP_CONFIG_PAGE::loop();
}
