// ============================================================
// task_gps.cpp (CORE 0)
//
// Nhiệm vụ:
// 1. Đọc liên tục luồng NMEA từ NEO-7M không gây nghẽn (20 Hz).
// 2. Lọc điểm theo HDOP & số vệ tinh.
// 3. Ghi điểm hành trình thông minh theo 3 luật:
//    - Đủ chu kỳ thời gian (15 giây), HOẶC
//    - Di chuyển >= 50 mét, HOẶC
//    - Đổi hướng >= 25 độ khi đang chạy (>= 5 km/h).
// 4. Đẩy vào hàng đợi bền trên LittleFS để không mất lộ trình khi mất 4G.
// 5. Tính thời gian lái xe liên tục và cảnh báo khi lái quá 4 giờ.
// ============================================================

#include <Arduino.h>
#include <esp_task_wdt.h>

#include "tasks/task_gps.h"
#include "drivers/gps.h"
#include "storage/gps_store.h"
#include "core/app_state.h"
#include "core/system_bits.h"
#include "config/settings.h"

void taskGPS(void *pv)
{
    Serial.print("[TASK GPS] Started on Core ");
    Serial.println(xPortGetCoreID());

    esp_task_wdt_add(NULL);

    uint32_t lastSecondTickMs = millis();
    uint32_t lastRecordSavedMs = 0;

    uint32_t continuousDriveSec = 0;
    uint32_t parkedSec = 0;

    bool hasPrevRecorded = false;
    long prevTripId = 0;
    double prevLat = 0.0;
    double prevLng = 0.0;
    double prevCourse = 0.0;

    while (1)
    {
        esp_task_wdt_reset();

        // 1. Nuôi parser TinyGPS++ liên tục
        pollGPSUart();

        const uint32_t now = millis();
        const bool readyFix = isGPSReadyForUpload();
        const double lat = getGPSLatitude();
        const double lng = getGPSLongitude();
        const double speedKmh = getGPSSpeedKmh();
        const double hdop = getGPSHdop();
        const double courseDeg = getGPSCourseDeg();
        const uint32_t sats = getGPSSatellites();

        // Cập nhật bit trạng thái GPS
        if (systemEvents)
        {
            if (readyFix)
            {
                xEventGroupSetBits(systemEvents, BIT_GPS_READY);
            }
            else
            {
                xEventGroupClearBits(systemEvents, BIT_GPS_READY);
            }
        }

        SharedAppState snap = getAppStateSnapshot();

        // Reset mốc chuyến khi đổi chuyến mới
        if (!snap.tripActive || snap.tripId != prevTripId)
        {
            hasPrevRecorded = false;
            prevTripId = snap.tripId;
            if (!snap.tripActive)
            {
                continuousDriveSec = 0;
                parkedSec = 0;
            }
        }

        // 2. Cập nhật thời gian lái liên tục mỗi 1 giây
        if ((uint32_t)(now - lastSecondTickMs) >= 1000)
        {
            lastSecondTickMs = now;

            if (snap.tripActive)
            {
                if (readyFix && speedKmh >= GPS_MOVING_SPEED_KMH)
                {
                    continuousDriveSec++;
                    parkedSec = 0;
                }
                else
                {
                    parkedSec++;
                    if (parkedSec >= REST_RESET_DRIVE_SEC)
                    {
                        continuousDriveSec = 0;
                    }
                }
            }

            bool overtime = (continuousDriveSec >= MAX_CONTINUOUS_DRIVE_SEC);
            updateSharedGpsState(
                readyFix,
                lat,
                lng,
                speedKmh,
                hdop,
                sats,
                continuousDriveSec,
                overtime
            );
        }

        // 3. Kiểm tra luật ghi điểm lộ trình khi chuyến đang chạy (GPS luôn detect 20Hz)
        if (snap.tripActive && snap.tripId > 0 && readyFix)
        {
            double distFromPrevM = hasPrevRecorded
                                       ? gpsDistanceMeters(prevLat, prevLng, lat, lng)
                                       : 0.0;

            // Khi xe đang chạy: lưu mỗi 12s; khi xe đỗ yên 1 chỗ (< 2.5 km/h & < 15m): giãn 30s
            // để nhường tối đa băng thông 4G cho luồng Live Camera liên tục.
            const bool isMoving = (speedKmh >= 2.5) || (distFromPrevM >= 15.0);
            const uint32_t targetIntervalMs =
                isMoving ? GPS_TRACKING_INTERVAL_MS : GPS_STATIONARY_INTERVAL_MS;

            bool triggerByTime =
                (lastRecordSavedMs == 0) ||
                ((uint32_t)(now - lastRecordSavedMs) >= targetIntervalMs);

            bool triggerByDist = hasPrevRecorded && (distFromPrevM >= GPS_DISTANCE_THRESHOLD_M);
            bool triggerByTurn = false;

            if (hasPrevRecorded)
            {
                // Bắt góc cua ngay lập tức khi xe đang chạy thực tế (tối thiểu cách điểm trước 3s)
                if (
                    speedKmh >= GPS_MIN_SPEED_FOR_HEADING_KMH &&
                    (uint32_t)(now - lastRecordSavedMs) >= 3000 &&
                    gpsCourseDeltaDeg(prevCourse, courseDeg) >= GPS_HEADING_DELTA_DEG
                )
                {
                    triggerByTurn = true;
                }
            }

            if (triggerByTime || triggerByDist || triggerByTurn)
            {
                GpsPointRecord rec = {};
                rec.tripId = snap.tripId;
                rec.latitude = lat;
                rec.longitude = lng;
                rec.speedKmh = speedKmh;
                rec.hdop = hdop;
                rec.courseDeg = courseDeg;
                rec.satellites = sats;
                rec.uptimeSec = now / 1000UL;

                if (enqueueOfflineGps(rec))
                {
                    lastRecordSavedMs = now;
                    hasPrevRecorded = true;
                    prevLat = lat;
                    prevLng = lng;
                    prevCourse = courseDeg;

                    Serial.printf(
                        "[GPS QUEUE] Buffered trip=%ld lat=%.6f lng=%.6f spd=%.1f hdop=%.1f (%s) pending=%lu\n",
                        rec.tripId,
                        rec.latitude,
                        rec.longitude,
                        rec.speedKmh,
                        rec.hdop,
                        triggerByDist ? "DIST>=50m" : (triggerByTurn ? "TURN>=25deg" : "TIME"),
                        (unsigned long)getPendingOfflineGpsCount()
                    );

                    if (systemEvents)
                    {
                        xEventGroupSetBits(systemEvents, BIT_NEED_SIM);
                    }
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

bool createTaskGPS()
{
    BaseType_t result = xTaskCreatePinnedToCore(
        taskGPS,
        "taskGPS",
        6144,
        NULL,
        2,
        NULL,
        0   // Pin cứng vào Core 0
    );

    if (result != pdPASS)
    {
        Serial.println("[ERROR] Cannot create taskGPS on Core 0");
        return false;
    }

    Serial.println("[OK] taskGPS pinned to Core 0");
    return true;
}
