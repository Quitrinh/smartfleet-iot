#include <Arduino.h>
#include <Wire.h>

#include "drivers/keypad.h"
#include "core/app_state.h"
#include "config/pins.h"

// ============================================================
// PCF8574 KEYPAD ADDRESS
// ============================================================

#define KEYPAD_PCF8574_ADDR 0x20

// ============================================================
// KEY MAP (GIỮ NGUYÊN MAPPING ĐÃ TEST PHẦN CỨNG)
// ============================================================

static const char keys[4][4] =
{
    {'D', 'C', 'B', 'A'},
    {'#', '9', '6', '3'},
    {'0', '8', '5', '2'},
    {'*', '7', '4', '1'}
};

// ============================================================
// THREAD-SAFE PCF8574 I2C ACCESS
// ============================================================

static void pcfWrite(uint8_t data)
{
    if (i2cMutex && xSemaphoreTake(i2cMutex, pdMS_TO_TICKS(50)) != pdTRUE)
    {
        return;
    }

    Wire.beginTransmission(KEYPAD_PCF8574_ADDR);
    Wire.write(data);
    Wire.endTransmission();

    if (i2cMutex)
    {
        xSemaphoreGive(i2cMutex);
    }
}

static uint8_t pcfRead()
{
    uint8_t val = 0xFF;

    if (i2cMutex && xSemaphoreTake(i2cMutex, pdMS_TO_TICKS(50)) != pdTRUE)
    {
        return 0xFF;
    }

    Wire.requestFrom(KEYPAD_PCF8574_ADDR, 1);
    if (Wire.available())
    {
        val = Wire.read();
    }

    if (i2cMutex)
    {
        xSemaphoreGive(i2cMutex);
    }

    return val;
}

bool isKeypadConnected()
{
    if (i2cMutex && xSemaphoreTake(i2cMutex, pdMS_TO_TICKS(50)) != pdTRUE)
    {
        return false;
    }

    Wire.beginTransmission(KEYPAD_PCF8574_ADDR);
    bool ok = (Wire.endTransmission() == 0);

    if (i2cMutex)
    {
        xSemaphoreGive(i2cMutex);
    }

    return ok;
}

bool initKeypad()
{
    Serial.println();
    Serial.println("================================");
    Serial.println(" KEYPAD PCF8574");
    Serial.println("================================");

    if (i2cMutex)
    {
        xSemaphoreTake(i2cMutex, portMAX_DELAY);
    }

    Wire.begin(
        I2C_SDA_PIN,
        I2C_SCL_PIN
    );

    if (i2cMutex)
    {
        xSemaphoreGive(i2cMutex);
    }

    vTaskDelay(pdMS_TO_TICKS(50));

    if (!isKeypadConnected())
    {
        Serial.println("[ERROR] PCF8574 KEYPAD NOT FOUND");
        return false;
    }

    pcfWrite(0xFF);

    Serial.print("[OK] PCF8574 FOUND : 0x");
    Serial.println(KEYPAD_PCF8574_ADDR, HEX);
    Serial.println("[OK] KEYPAD READY");

    return true;
}

char readKeypad()
{
    for (int row = 0; row < 4; row++)
    {
        uint8_t output = 0xFF;
        output &= ~(1 << row);

        pcfWrite(output);
        delayMicroseconds(200);

        uint8_t input = pcfRead();

        for (int col = 0; col < 4; col++)
        {
            int columnPin = col + 4;

            if ((input & (1 << columnPin)) == 0)
            {
                vTaskDelay(pdMS_TO_TICKS(20));
                input = pcfRead();

                if ((input & (1 << columnPin)) == 0)
                {
                    char key = keys[row][col];

                    // Chờ nhả phím không chiếm CPU của các task khác
                    uint32_t waitStart = millis();
                    while (
                        ((pcfRead() & (1 << columnPin)) == 0) &&
                        (millis() - waitStart < 1500)
                    )
                    {
                        vTaskDelay(pdMS_TO_TICKS(10));
                    }

                    pcfWrite(0xFF);
                    return key;
                }
            }
        }
    }

    pcfWrite(0xFF);
    return '\0';
}
