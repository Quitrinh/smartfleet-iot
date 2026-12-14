// ============================================================
// task_display.cpp (CORE 0 - PRIORITY 1)
//
// Nhiệm vụ:
// Điều khiển màn hình LCD I2C không nhấp nháy theo thứ tự ưu tiên:
// 1. Báo động buồn ngủ khẩn cấp (Mức 2 / Mức 1) từ Core 1
// 2. Thông báo phản hồi thao tác ngắn (Override)
// 3. Màn hình xác thực RFID / PIN / Lockout
// 4. Màn hình hành trình luân phiên (Tốc độ, Giờ lái, Hàng đợi Offline, AI)
// ============================================================

#include <Arduino.h>
#include <esp_task_wdt.h>
#include <stdio.h>

#include "tasks/task_display.h"
#include "drivers/lcd.h"
#include "core/app_state.h"
#include "storage/gps_store.h"

void taskDisplay(void *pv)
{
    Serial.print("[TASK DISPLAY] Started on Core ");
    Serial.println(xPortGetCoreID());

    esp_task_wdt_add(NULL);

    uint32_t lastPageSwitchMs = millis();
    uint8_t tripPage = 0;

    while (1)
    {
        esp_task_wdt_reset();

        const uint32_t now = millis();
        SharedAppState snap = getAppStateSnapshot();
        uint32_t pendingQ = getPendingOfflineGpsCount();

        char line1[20] = "";
        char line2[20] = "";

        // 1. Ưu tiên cao nhất: Cảnh báo buồn ngủ trong chuyến đi
        if (snap.tripActive && snap.drowsyLevel == DROWSY_LEVEL_ALARM)
        {
            snprintf(line1, sizeof(line1), "!! BUON NGU !!");
            snprintf(line2, sizeof(line2), "Tinh tao ngay!");
        }
        else if (snap.tripActive && snap.drowsyLevel == DROWSY_LEVEL_WARN)
        {
            snprintf(line1, sizeof(line1), "Canh bao mat!");
            snprintf(
                line2,
                sizeof(line2),
                snap.yawning ? "Ngai ngu/Ngap!" : "Tap trung lai!"
            );
        }
        // 2. Thông báo ngắn có thời hạn (Override)
        else if ((int32_t)(snap.lcdOverrideUntilMs - now) > 0)
        {
            snprintf(line1, sizeof(line1), "%s", snap.lcdTitle);
            snprintf(line2, sizeof(line2), "%s", snap.lcdSubtitle);
        }
        // 3. Chế độ chờ RFID / Nhập PIN / Đang kiểm tra Cloud / Bị khóa
        else if (!snap.tripActive)
        {
            if (snap.cabinState == CABIN_WAIT_RFID)
            {
                snprintf(line1, sizeof(line1), "Scan RFID");
                if (pendingQ > 0)
                {
                    snprintf(
                        line2,
                        sizeof(line2),
                        "%s Q:%lu",
                        snap.net4GReady ? "4G:OK" : "4G:..",
                        (unsigned long)pendingQ
                    );
                }
                else
                {
                    snprintf(
                        line2,
                        sizeof(line2),
                        "%s",
                        snap.net4GReady ? "4G Ready" : "Waiting 4G..."
                    );
                }
            }
            else
            {
                snprintf(line1, sizeof(line1), "%s", snap.lcdTitle);
                snprintf(line2, sizeof(line2), "%s", snap.lcdSubtitle);
            }
        }
        // 4. Đang trong chuyến đi -> Luân phiên 3 trang thông tin mỗi 3.5 giây
        else
        {
            if ((uint32_t)(now - lastPageSwitchMs) >= 3500)
            {
                lastPageSwitchMs = now;
                tripPage = (tripPage + 1) % 3;
            }

            if (snap.drivingOvertimeWarn && tripPage == 1)
            {
                snprintf(line1, sizeof(line1), "LAI QUA 4 GIO!");
                snprintf(line2, sizeof(line2), "Hay nghi ngoi!");
            }
            else if (tripPage == 0)
            {
                snprintf(
                    line1,
                    sizeof(line1),
                    "%s",
                    snap.tripCode[0] ? snap.tripCode : "Trip Active"
                );
                if (snap.gpsFix)
                {
                    snprintf(
                        line2,
                        sizeof(line2),
                        "%3.0fkm/h Sat:%lu",
                        snap.speedKmh,
                        (unsigned long)snap.satellites
                    );
                }
                else
                {
                    snprintf(line2, sizeof(line2), "GPS searching..");
                }
            }
            else if (tripPage == 1)
            {
                uint32_t hrs = snap.continuousDrivingSec / 3600UL;
                uint32_t mins = (snap.continuousDrivingSec % 3600UL) / 60UL;
                snprintf(
                    line1,
                    sizeof(line1),
                    "Lai:%02luh%02lum %s",
                    (unsigned long)hrs,
                    (unsigned long)mins,
                    snap.net4GReady ? "4G" : "OFF"
                );
                snprintf(
                    line2,
                    sizeof(line2),
                    "Buf:%lu %s",
                    (unsigned long)pendingQ,
                    snap.vehicleCode
                );
            }
            else
            {
                snprintf(
                    line1,
                    sizeof(line1),
                    "AI:%s P:%2.0f%%",
                    snap.faceDetected ? "Face" : "Scan",
                    snap.perclosPct
                );
                snprintf(
                    line2,
                    sizeof(line2),
                    "Drv:%s",
                    snap.driverCode[0] ? snap.driverCode : "OK"
                );
            }
        }

        lcdShowMessage(line1, line2);
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

bool createTaskDisplay()
{
    BaseType_t result = xTaskCreatePinnedToCore(
        taskDisplay,
        "taskDisplay",
        4096,
        NULL,
        1,
        NULL,
        0
    );

    if (result != pdPASS)
    {
        Serial.println("[ERROR] Cannot create taskDisplay on Core 0");
        return false;
    }

    Serial.println("[OK] taskDisplay pinned to Core 0");
    return true;
}
