// ============================================================
// SMARTFLEET IOT - ESP32-S3 DUAL-CORE FREERTOS FIRMWARE
//
// Phân bổ tài nguyên theo thiết kế:
// - Core 0:
//     + taskAuth    (Prio 3): Máy trạng thái xác thực RFID + Keypad 4x4 + Khóa sai 3 lần
//     + taskGPS     (Prio 2): Đọc NMEA 20Hz, lọc HDOP, luật 15s/50m/25deg, giờ lái liên tục
//     + taskGSM     (Prio 2): Quản lý A7680C 4G, đồng bộ bù GPS từ LittleFS, gửi ảnh cảnh báo
//     + taskDisplay (Prio 1): Hiển thị LCD I2C đa trang & ưu tiên cảnh báo khẩn
// - Core 1 (Độc quyền):
//     + taskDrowsy  (Prio 2): Camera OV3660 QVGA + AI esp-dl 5 landmarks + PERCLOS + Còi tại chỗ
// ============================================================

#include <Arduino.h>
#include <esp_task_wdt.h>

#include "config/pins.h"
#include "config/settings.h"

#include "core/system_bits.h"
#include "core/app_state.h"
#include "storage/gps_store.h"

#include "drivers/output.h"
#include "drivers/lcd.h"
#include "drivers/keypad.h"
#include "drivers/rfid.h"
#include "drivers/gps.h"
#include "drivers/camera.h"

#include "tasks/task_auth.h"
#include "tasks/task_display.h"
#include "tasks/task_gps.h"
#include "tasks/task_gsm.h"
#include "tasks/task_drowsiness.h"

void setup()
{
    Serial.begin(115200);
    delay(1200);

    Serial.println();
    Serial.println("================================================");
    Serial.println(" SMARTFLEET IOT - ESP32-S3 DUAL-CORE FREERTOS");
    Serial.println("================================================");

    // 1. Cấu hình Task Watchdog (timeout 20s)
    esp_task_wdt_init(20, false);

    // 2. Khởi tạo EventGroup, Mutexes, Queues & PSRAM Buffers
    if (!initSystemEvents() || !initAppSyncObjects())
    {
        Serial.println("[FATAL] Sync initialization failed!");
    }

    // 3. Khởi tạo LittleFS cho hàng đợi GPS Offline bền vững
    if (!initGpsOfflineStore())
    {
        Serial.println("[WARNING] LittleFS offline store unavailable.");
    }

    // 4. Khởi tạo các ngoại vi Cabin (giữ nguyên toàn bộ sơ đồ chân pins.h)
    initOutput();

    if (!initLCD())
    {
        Serial.println("[WARNING] LCD init failed.");
    }
    lcdShowMessage("SmartFleet", "Booting RTOS...");

    if (!initKeypad())
    {
        Serial.println("[WARNING] Keypad PCF8574 init failed.");
    }

    if (!initRFID())
    {
        Serial.println("[WARNING] RFID RC522 init failed.");
    }

    if (!initGPS())
    {
        Serial.println("[WARNING] GPS NEO-7M init failed.");
    }

    // 5. Khởi tạo Camera OV3660 ngay trên Core 1 (gắn ISR DMA vào Core 1)
    lcdShowMessage("Camera AI", "Starting...");
    if (initCamera())
    {
        xEventGroupSetBits(systemEvents, BIT_CAMERA_READY);
        Serial.println("[OK] Camera OV3660 ready on Core 1");
    }
    else
    {
        Serial.println("[WARNING] Camera offline -> continuing in degraded mode");
        lcdShowMessage("Camera Offline", "Continue...");
        delay(800);
    }

    // 6. Khởi chạy các FreeRTOS Tasks trên Core 0 & Core 1
    Serial.println();
    Serial.println("================================================");
    Serial.println(" LAUNCHING FREERTOS TASKS (CORE 0 & CORE 1)");
    Serial.println("================================================");

    createTaskDisplay();     // Core 0
    createTaskAuth();        // Core 0
    createTaskGPS();         // Core 0
    createTaskGSM();         // Core 0 (tự kết nối 4G ở nền, không chặn cabin)
    createTaskDrowsiness();  // Core 1 (độc quyền Camera + AI buồn ngủ)

    Serial.println("================================================");
    Serial.println(" SYSTEM READY");
    Serial.println("================================================");
}

void loop()
{
    // Nhường hoàn toàn Core 1 cho taskDrowsiness
    vTaskDelay(pdMS_TO_TICKS(5000));
}
