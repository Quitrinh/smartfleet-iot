#include <Arduino.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <string.h>

#include "drivers/lcd.h"
#include "core/app_state.h"
#include "config/pins.h"
#include "config/settings.h"

static LiquidCrystal_I2C lcd(
    LCD_I2C_ADDRESS,
    LCD_COLUMNS,
    LCD_ROWS
);

static bool lcdReady = false;
static char lastLine1[LCD_COLUMNS + 1] = "";
static char lastLine2[LCD_COLUMNS + 1] = "";

static void formatLcdRow(char *dst, const char *src)
{
    size_t len = (src != nullptr) ? strlen(src) : 0;
    for (size_t i = 0; i < LCD_COLUMNS; i++)
    {
        dst[i] = (i < len) ? src[i] : ' ';
    }
    dst[LCD_COLUMNS] = '\0';
}

bool initLCD()
{
    Serial.println();
    Serial.println("================================");
    Serial.println(" LCD");
    Serial.println("================================");

    if (i2cMutex)
    {
        xSemaphoreTake(i2cMutex, portMAX_DELAY);
    }

    Wire.begin(
        I2C_SDA_PIN,
        I2C_SCL_PIN
    );

    lcd.init();
    lcd.backlight();
    lcd.clear();

    lcd.setCursor(0, 0);
    lcd.print("ESP32 LOGICTIC  ");

    lcd.setCursor(0, 1);
    lcd.print("Starting...     ");

    strncpy(lastLine1, "ESP32 LOGICTIC  ", LCD_COLUMNS);
    lastLine1[LCD_COLUMNS] = '\0';
    strncpy(lastLine2, "Starting...     ", LCD_COLUMNS);
    lastLine2[LCD_COLUMNS] = '\0';

    if (i2cMutex)
    {
        xSemaphoreGive(i2cMutex);
    }

    lcdReady = true;
    Serial.println("[OK] LCD initialized");

    return true;
}

void lcdShowMessage(
    const char *line1,
    const char *line2
)
{
    if (!lcdReady)
    {
        return;
    }

    char row1[LCD_COLUMNS + 1];
    char row2[LCD_COLUMNS + 1];
    formatLcdRow(row1, line1);
    formatLcdRow(row2, line2);

    if (i2cMutex && xSemaphoreTake(i2cMutex, pdMS_TO_TICKS(100)) != pdTRUE)
    {
        return;
    }

    // Tránh gọi lcd.clear() lặp lại gây nhấp nháy màn hình
    if (strcmp(row1, lastLine1) != 0)
    {
        lcd.setCursor(0, 0);
        lcd.print(row1);
        memcpy(lastLine1, row1, sizeof(row1));
    }

    if (strcmp(row2, lastLine2) != 0)
    {
        lcd.setCursor(0, 1);
        lcd.print(row2);
        memcpy(lastLine2, row2, sizeof(row2));
    }

    if (i2cMutex)
    {
        xSemaphoreGive(i2cMutex);
    }
}
