#include <Arduino.h>
#include <Adafruit_NeoPixel.h>

#include "drivers/output.h"
#include "core/app_state.h"
#include "config/pins.h"

static Adafruit_NeoPixel rgbLed(
    1,
    RGB_LED_PIN,
    NEO_GRB + NEO_KHZ800
);

static bool outputReady = false;
static bool relayState = false;

static inline uint8_t relayLevel(bool on)
{
#if RELAY_ACTIVE_LOW
    return on ? LOW : HIGH;
#else
    return on ? HIGH : LOW;
#endif
}

static void lockOutput()
{
    if (outputMutex)
    {
        xSemaphoreTake(outputMutex, pdMS_TO_TICKS(150));
    }
}

static void unlockOutput()
{
    if (outputMutex)
    {
        xSemaphoreGive(outputMutex);
    }
}

static void setLedRaw(uint8_t r, uint8_t g, uint8_t b)
{
    rgbLed.setPixelColor(0, rgbLed.Color(r, g, b));
    rgbLed.show();
}

bool initOutput()
{
    Serial.println();
    Serial.println("[INIT] RGB LED / Buzzer...");

    pinMode(BUZZER_PIN, OUTPUT);
    digitalWrite(BUZZER_PIN, LOW);

    digitalWrite(RELAY_PIN, relayLevel(false));
    pinMode(RELAY_PIN, OUTPUT);
    digitalWrite(RELAY_PIN, relayLevel(false));
    relayState = false;

    rgbLed.begin();
    rgbLed.clear();
    rgbLed.show();

    outputReady = true;

    Serial.print("[OK] RGB LED GPIO");
    Serial.print(RGB_LED_PIN);
    Serial.println(" ready.");

    Serial.print("[OK] Buzzer GPIO");
    Serial.print(BUZZER_PIN);
    Serial.println(" ready.");

    Serial.print("[OK] Relay GPIO");
    Serial.print(RELAY_PIN);
    Serial.println(" ready (LOCKED).");

    ledBlue();
    delay(200);
    ledOff();
    buzzerBeep(60);

    Serial.println("[OK] Output initialization completed.");
    return true;
}

void ledSetColor(
    uint8_t red,
    uint8_t green,
    uint8_t blue
)
{
    if (!outputReady)
    {
        return;
    }
    lockOutput();
    setLedRaw(red, green, blue);
    unlockOutput();
}

void ledOn()
{
    ledGreen();
}

void ledOff()
{
    ledSetColor(0, 0, 0);
}

void ledRed()
{
    ledSetColor(255, 0, 0);
}

void ledGreen()
{
    ledSetColor(0, 255, 0);
}

void ledBlue()
{
    ledSetColor(0, 0, 255);
}

void ledYellow()
{
    ledSetColor(255, 180, 0);
}

void ledBlink(
    uint8_t times,
    uint16_t onMs,
    uint16_t offMs
)
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    for (uint8_t i = 0; i < times; ++i)
    {
        setLedRaw(0, 255, 0);
        vTaskDelay(pdMS_TO_TICKS(onMs));
        setLedRaw(0, 0, 0);
        if (i + 1 < times)
        {
            vTaskDelay(pdMS_TO_TICKS(offMs));
        }
    }
    setLedRaw(0, 0, 0);
    unlockOutput();
}

void ledBlinkError(
    uint8_t times,
    uint16_t onMs,
    uint16_t offMs
)
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    for (uint8_t i = 0; i < times; ++i)
    {
        setLedRaw(255, 0, 0);
        vTaskDelay(pdMS_TO_TICKS(onMs));
        setLedRaw(0, 0, 0);
        if (i + 1 < times)
        {
            vTaskDelay(pdMS_TO_TICKS(offMs));
        }
    }
    setLedRaw(0, 0, 0);
    unlockOutput();
}

void buzzerOn()
{
    if (!outputReady)
    {
        return;
    }
    digitalWrite(BUZZER_PIN, HIGH);
}

void buzzerOff()
{
    if (!outputReady)
    {
        return;
    }
    digitalWrite(BUZZER_PIN, LOW);
}

void buzzerBeep(uint16_t durationMs)
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    digitalWrite(BUZZER_PIN, HIGH);
    vTaskDelay(pdMS_TO_TICKS(durationMs));
    digitalWrite(BUZZER_PIN, LOW);
    unlockOutput();
}

void buzzerRFID()
{
    buzzerBeep(90);
}

void buzzerKey()
{
    buzzerBeep(35);
}

void buzzerCancel()
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    digitalWrite(BUZZER_PIN, HIGH);
    vTaskDelay(pdMS_TO_TICKS(70));
    digitalWrite(BUZZER_PIN, LOW);
    vTaskDelay(pdMS_TO_TICKS(60));
    digitalWrite(BUZZER_PIN, HIGH);
    vTaskDelay(pdMS_TO_TICKS(70));
    digitalWrite(BUZZER_PIN, LOW);
    unlockOutput();
}

void buzzerSuccess()
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    digitalWrite(BUZZER_PIN, HIGH);
    vTaskDelay(pdMS_TO_TICKS(80));
    digitalWrite(BUZZER_PIN, LOW);
    vTaskDelay(pdMS_TO_TICKS(70));
    digitalWrite(BUZZER_PIN, HIGH);
    vTaskDelay(pdMS_TO_TICKS(160));
    digitalWrite(BUZZER_PIN, LOW);
    unlockOutput();
}

void buzzerError()
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    for (uint8_t i = 0; i < 3; ++i)
    {
        digitalWrite(BUZZER_PIN, HIGH);
        vTaskDelay(pdMS_TO_TICKS(120));
        digitalWrite(BUZZER_PIN, LOW);
        if (i < 2)
        {
            vTaskDelay(pdMS_TO_TICKS(80));
        }
    }
    unlockOutput();
}

void relayOn()
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    digitalWrite(RELAY_PIN, relayLevel(true));
    relayState = true;
    unlockOutput();

    Serial.println("[RELAY] ON");
}

void relayOff()
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    digitalWrite(RELAY_PIN, relayLevel(false));
    relayState = false;
    unlockOutput();

    Serial.println("[RELAY] OFF");
}

bool isRelayOn()
{
    if (!outputReady)
    {
        return false;
    }

    lockOutput();
    bool state = relayState;
    unlockOutput();
    return state;
}

void outputSuccess()
{
    if (!outputReady)
    {
        return;
    }
    Serial.println("[OUTPUT] AUTH SUCCESS");
    buzzerSuccess();
    ledBlink(3, 120, 120);
}

void outputError()
{
    if (!outputReady)
    {
        return;
    }
    Serial.println("[OUTPUT] AUTH ERROR");
    buzzerError();
    ledBlinkError(3, 150, 150);
}

void outputDrowsyWarnPulse()
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    setLedRaw(255, 180, 0);
    digitalWrite(BUZZER_PIN, HIGH);
    vTaskDelay(pdMS_TO_TICKS(70));
    digitalWrite(BUZZER_PIN, LOW);
    setLedRaw(0, 0, 0);
    unlockOutput();
}

void outputDrowsyAlarmPulse()
{
    if (!outputReady)
    {
        return;
    }

    lockOutput();
    for (uint8_t i = 0; i < 2; ++i)
    {
        setLedRaw(255, 0, 0);
        digitalWrite(BUZZER_PIN, HIGH);
        vTaskDelay(pdMS_TO_TICKS(70));
        setLedRaw(0, 0, 0);
        digitalWrite(BUZZER_PIN, LOW);
        if (i == 0)
        {
            vTaskDelay(pdMS_TO_TICKS(40));
        }
    }
    unlockOutput();
}
