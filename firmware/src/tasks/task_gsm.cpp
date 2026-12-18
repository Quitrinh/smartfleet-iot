// ============================================================
// task_gsm.cpp (CORE 0 - PRIORITY 2)
//
// Quản lý độc quyền modem 4G A7680C (tránh xung đột UART AT):
// 1. Khởi tạo modem & tự động kết nối lại 4G khi mất sóng.
// 2. Ưu tiên 1: Xử lý xác thực cabin (postVehicleAuth + postStartTrip).
// 3. Ưu tiên 2: Đẩy sự kiện cảnh báo buồn ngủ & ảnh chụp lên Azure.
// 4. Ưu tiên 3: Xả hàng đợi GPS bền từ LittleFS (chỉ xóa khi Server ACK).
// 5. Ưu tiên 4: Cập nhật ảnh Live Camera định kỳ khi băng thông rảnh.
// ============================================================

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <string.h>

#include "tasks/task_gsm.h"
#include "drivers/gsm.h"
#include "drivers/output.h"
#include "storage/gps_store.h"
#include "core/app_state.h"
#include "core/system_bits.h"
#include "config/settings.h"

static void copyStrSafe(char *dst, size_t dstSize, const String &src)
{
    if (!dst || dstSize == 0)
    {
        return;
    }
    strncpy(dst, src.c_str(), dstSize - 1);
    dst[dstSize - 1] = '\0';
}

static bool isPermanentGpsReject(const String &reason)
{
    return (
        reason == "TRIP_NOT_IN_PROGRESS" ||
        reason == "TRIP_NOT_FOUND" ||
        reason == "TRIP_VEHICLE_MISMATCH" ||
        reason == "VEHICLE_NOT_IN_TRIP" ||
        reason == "INVALID_TRIP_ID" ||
        reason == "INVALID_LATITUDE" ||
        reason == "INVALID_LONGITUDE"
    );
}

static void processAuthRequest(
    const AuthRequestMsg &req,
    bool &modemReady,
    bool &net4GReady,
    uint8_t &consecutiveNetErrors
)
{
    AuthResponseMsg resp = {};
    resp.seq = req.seq;
    SharedAppState snap = getAppStateSnapshot();

    if (!modemReady)
    {
        modemReady = initGSM();
    }
    if (modemReady && !net4GReady)
    {
        net4GReady = connect4G();
    }

    if (!net4GReady)
    {
        resp.isCardPrecheck = req.isCardPrecheck;
        resp.networkOK = false;
        resp.granted = false;
        copyStrSafe(resp.reason, sizeof(resp.reason), "NO_4G_SIGNAL");
        xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
        return;
    }

    if (req.isCardPrecheck)
    {
        CardOtpRequestResult cardRes = postCardRequestOtp(
            String(snap.deviceId),
            String(req.rfidUid)
        );
        resp.isCardPrecheck = true;
        if (!cardRes.requestOK)
        {
            consecutiveNetErrors++;
            resp.networkOK = false;
            resp.granted = false;
            copyStrSafe(
                resp.reason,
                sizeof(resp.reason),
                cardRes.reason.length() > 0 ? cardRes.reason : String("NET_FAIL")
            );
            xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
            return;
        }

        consecutiveNetErrors = 0;
        resp.networkOK = true;
        resp.granted = cardRes.ok;
        copyStrSafe(resp.reason, sizeof(resp.reason), cardRes.reason);
        copyStrSafe(resp.deliveryChannel, sizeof(resp.deliveryChannel), cardRes.deliveryChannel);
        copyStrSafe(resp.driverCode, sizeof(resp.driverCode), cardRes.driverCode);
        copyStrSafe(resp.driverName, sizeof(resp.driverName), cardRes.driverName);

        if (cardRes.ok && cardRes.smsFallback && cardRes.smsPhone.length() > 0 && cardRes.smsMessage.length() > 0)
        {
            Serial.printf("[OTP SMS] Sending fallback OTP SMS to %s...\n", cardRes.smsPhone.c_str());
            if (!sendSMS(cardRes.smsPhone.c_str(), cardRes.smsMessage))
            {
                Serial.println("[OTP SMS] Fallback SMS send failed (OTP still active in App/DB)");
            }
        }

        xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
        return;
    }

    VehicleAuthResult auth =
#if AUTH_USE_DYNAMIC_OTP
        postVehicleOtpAuth(
            String(snap.deviceId),
            String(req.rfidUid),
            String(req.pin)
        );
#else
        postVehicleAuth(
            String(snap.deviceId),
            String(req.rfidUid),
            String(req.pin)
        );
#endif

    if (!auth.requestOK)
    {
        consecutiveNetErrors++;
        resp.networkOK = false;
        resp.granted = false;
        copyStrSafe(
            resp.reason,
            sizeof(resp.reason),
            auth.reason.length() > 0 ? auth.reason : String("NET_FAIL")
        );
        xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
        return;
    }

    consecutiveNetErrors = 0;
    resp.networkOK = true;
    resp.granted = auth.granted;
    copyStrSafe(resp.reason, sizeof(resp.reason), auth.reason);
    copyStrSafe(resp.driverCode, sizeof(resp.driverCode), auth.driverCode);
    copyStrSafe(resp.driverName, sizeof(resp.driverName), auth.fullName);
    copyStrSafe(resp.vehicleCode, sizeof(resp.vehicleCode), auth.vehicleCode);

    if (!auth.granted)
    {
        xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
        return;
    }

    if (!auth.hasTrip || auth.tripId <= 0)
    {
        resp.tripActivated = false;
        copyStrSafe(resp.reason, sizeof(resp.reason), "No trip");
        xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
        return;
    }

    resp.tripId = auth.tripId;
    copyStrSafe(resp.tripCode, sizeof(resp.tripCode), auth.tripCode);
    copyStrSafe(resp.tripStatus, sizeof(resp.tripStatus), auth.tripStatus);
    copyStrSafe(resp.destination, sizeof(resp.destination), auth.destinationName);

    if (auth.tripStatus == "IN_PROGRESS")
    {
        resp.tripActivated = true;
        xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
        return;
    }

    if (auth.tripStatus == "ASSIGNED" || auth.tripStatus == "READY")
    {
        setCabinDisplayOverride("Starting Trip", resp.tripCode, 8000);

        TripStartResult startRes = postStartTrip(
            String(snap.deviceId),
            auth.tripId
        );

        if (!startRes.requestOK)
        {
            consecutiveNetErrors++;
            resp.networkOK = false;
            resp.tripActivated = false;
            copyStrSafe(resp.reason, sizeof(resp.reason), startRes.reason);
            xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
            return;
        }

        if (!startRes.started && !startRes.alreadyStarted)
        {
            resp.tripActivated = false;
            copyStrSafe(resp.reason, sizeof(resp.reason), startRes.reason);
            xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
            return;
        }

        resp.tripActivated = true;
        resp.tripId = startRes.tripId > 0 ? startRes.tripId : auth.tripId;
        if (startRes.tripCode.length() > 0)
        {
            copyStrSafe(resp.tripCode, sizeof(resp.tripCode), startRes.tripCode);
        }
        if (startRes.tripStatus.length() > 0)
        {
            copyStrSafe(resp.tripStatus, sizeof(resp.tripStatus), startRes.tripStatus);
        }
        if (startRes.destinationName.length() > 0)
        {
            copyStrSafe(resp.destination, sizeof(resp.destination), startRes.destinationName);
        }
        if (startRes.driverCode.length() > 0)
        {
            copyStrSafe(resp.driverCode, sizeof(resp.driverCode), startRes.driverCode);
        }
        if (startRes.fullName.length() > 0)
        {
            copyStrSafe(resp.driverName, sizeof(resp.driverName), startRes.fullName);
        }
        if (startRes.vehicleCode.length() > 0)
        {
            copyStrSafe(resp.vehicleCode, sizeof(resp.vehicleCode), startRes.vehicleCode);
        }

        xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
        return;
    }

    resp.tripActivated = false;
    copyStrSafe(resp.reason, sizeof(resp.reason), auth.tripStatus);
    xQueueSend(authResponseQueue, &resp, pdMS_TO_TICKS(200));
}

void taskGSM(void *pv)
{
    Serial.print("[TASK GSM] Started on Core ");
    Serial.println(xPortGetCoreID());

    // Cấp phát bộ đệm trung gian trên PSRAM để upload ảnh mà không khóa camera Core 1
    size_t uploadCap = getSharedCameraBufferCapacity();
    if (uploadCap == 0)
    {
        uploadCap = 32 * 1024;
    }

    uint8_t *localJpegBuf = nullptr;
    if (psramFound())
    {
        localJpegBuf = (uint8_t *)heap_caps_malloc(
            uploadCap,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
        );
    }
    if (localJpegBuf == nullptr)
    {
        uploadCap = 24 * 1024;
        localJpegBuf = (uint8_t *)malloc(uploadCap);
    }

    bool modemReady = initGSM();
    bool net4GReady = false;
    if (modemReady)
    {
        net4GReady = connect4G();
    }

    if (systemEvents)
    {
        if (net4GReady)
        {
            xEventGroupSetBits(systemEvents, BIT_NET_READY);
        }
        else
        {
            xEventGroupClearBits(systemEvents, BIT_NET_READY);
        }
    }

    updateSharedNetworkState(modemReady, net4GReady, getPendingOfflineGpsCount());

    uint32_t lastReconnectAttemptMs = millis();
    uint32_t lastCmdPollMs = millis();
    uint8_t consecutiveNetErrors = 0;

    while (1)
    {
        const uint32_t now = millis();

        // --------------------------------------------------------
        // 1. ƯU TIÊN CAO NHẤT: XỬ LÝ YÊU CẦU XÁC THỰC CABIN NGAY
        // --------------------------------------------------------
        AuthRequestMsg authReq = {};
        if (xQueueReceive(authRequestQueue, &authReq, 0) == pdTRUE)
        {
            processAuthRequest(
                authReq,
                modemReady,
                net4GReady,
                consecutiveNetErrors
            );
            memset(&authReq, 0, sizeof(authReq));
            updateSharedNetworkState(
                modemReady,
                net4GReady,
                getPendingOfflineGpsCount()
            );
            continue;
        }

        // --------------------------------------------------------
        // 2. TỰ ĐỘNG KẾT NỐI LẠI 4G NẾU ĐANG MẤT SÓNG
        // --------------------------------------------------------
        if (consecutiveNetErrors >= 3)
        {
            Serial.println("[4G WATCH] Too many HTTP errors -> re-establishing 4G");
            net4GReady = false;
            consecutiveNetErrors = 0;
            if (systemEvents)
            {
                xEventGroupClearBits(systemEvents, BIT_NET_READY);
            }
        }

        if (!net4GReady && (uint32_t)(now - lastReconnectAttemptMs) >= 15000)
        {
            lastReconnectAttemptMs = now;
            Serial.println("[4G WATCH] Attempting automatic 4G reconnect...");

            if (!modemReady)
            {
                modemReady = initGSM();
            }
            if (modemReady)
            {
                net4GReady = connect4G();
            }

            if (systemEvents)
            {
                if (net4GReady)
                {
                    xEventGroupSetBits(systemEvents, BIT_NET_READY);
                }
                else
                {
                    xEventGroupClearBits(systemEvents, BIT_NET_READY);
                }
            }
        }

        updateSharedNetworkState(
            modemReady,
            net4GReady,
            getPendingOfflineGpsCount()
        );

        if (!net4GReady)
        {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

        // --------------------------------------------------------
        // 3. ƯU TIÊN 2: ĐẨY SỰ KIỆN & ẢNH CẢNH BÁO BUỒN NGỦ MỨC 2
        // --------------------------------------------------------
        bool pendingIsDrowsy = false;
        bool pendingHasFrame = hasPublishedCameraFrame(pendingIsDrowsy);

        if (pendingHasFrame && pendingIsDrowsy && localJpegBuf != nullptr)
        {
            if (systemEvents)
            {
                xEventGroupClearBits(
                    systemEvents,
                    BIT_DROWSY_UPLOAD_REQ | BIT_LIVE_CAM_UPLOAD_REQ
                );
            }

            size_t jpegLen = 0;
            long evTripId = 0;
            bool isDrowsy = false;
            bool faceDetected = false;
            double evLat = 0.0;
            double evLng = 0.0;
            float perclos = 0.0f;
            uint32_t eyeMs = 0;

            if (copyPublishedCameraFrame(
                    localJpegBuf,
                    uploadCap,
                    jpegLen,
                    evTripId,
                    isDrowsy,
                    faceDetected,
                    evLat,
                    evLng,
                    perclos,
                    eyeMs))
            {
                SharedAppState snap = getAppStateSnapshot();
                Serial.printf(
                    "[CLOUD ALERT] Uploading drowsiness event! trip=%ld eyeMs=%lu perclos=%.1f%% size=%uB\n",
                    evTripId,
                    (unsigned long)eyeMs,
                    perclos,
                    (unsigned)jpegLen
                );

                // Đẩy ảnh sự kiện buồn ngủ lên trước để Web hiện ngay tức thì
                if (evTripId > 0)
                {
                    CameraUploadResult camRes = postCameraImage(
                        String(snap.deviceId),
                        evTripId,
                        localJpegBuf,
                        jpegLen,
                        true,
                        faceDetected,
                        perclos,
                        eyeMs
                    );
                    if (!camRes.requestOK)
                    {
                        consecutiveNetErrors++;
                    }
                    else
                    {
                        consecutiveNetErrors = 0;
                    }
                }

                // Ghi nhận sự kiện cảnh báo buồn ngủ kèm tọa độ lên bảng access_logs
                postAccessEvent(
                    String(snap.deviceId),
                    "DROWSINESS_ALERT",
                    String(snap.driverCode),
                    "",
                    evLat,
                    evLng
                );
            }
        }

        // Nếu có người vừa quẹt thẻ trong lúc gửi ảnh thì quay lên xử lý ngay
        if (uxQueueMessagesWaiting(authRequestQueue) > 0)
        {
            continue;
        }

        // --------------------------------------------------------
        // 4. ƯU TIÊN 3: XẢ HÀNG ĐỢI GPS BỀN TRÊN LITTLEFS
        // --------------------------------------------------------
        for (int i = 0; i < GPS_DRAIN_BATCH_SIZE; i++)
        {
            if (uxQueueMessagesWaiting(authRequestQueue) > 0)
            {
                break;
            }
            bool urgentDrowsy = false;
            if (hasPublishedCameraFrame(urgentDrowsy) && urgentDrowsy)
            {
                break;
            }

            GpsPointRecord rec = {};
            size_t nextOffset = 0;
            if (!peekOfflineGps(rec, nextOffset))
            {
                break;
            }

            SharedAppState snap = getAppStateSnapshot();
            GPSUploadResult gpsRes = postGPSLocation(
                String(snap.deviceId),
                rec.tripId,
                rec.latitude,
                rec.longitude,
                rec.speedKmh,
                rec.satellites
            );

            if (gpsRes.requestOK && gpsRes.saved)
            {
                ackOfflineGps(nextOffset);
                consecutiveNetErrors = 0;
                Serial.printf(
                    "[GPS SYNC] ACK logId=%ld remaining=%lu\n",
                    gpsRes.gpsLogId,
                    (unsigned long)getPendingOfflineGpsCount()
                );

                if (gpsRes.captureRequested && systemEvents)
                {
                    Serial.println("[ADMIN CMD] Capture requested (via GPS response)");
                    xEventGroupSetBits(systemEvents, BIT_ADMIN_CAPTURE_REQ);
                }
            }
            else if (gpsRes.requestOK && isPermanentGpsReject(gpsRes.reason))
            {
                Serial.printf(
                    "[GPS SYNC] Server closed/rejected trip=%ld (%s) -> dropping stale point\n",
                    rec.tripId,
                    gpsRes.reason.c_str()
                );
                ackOfflineGps(nextOffset);

                // Nếu chuyến hiện tại đã được Admin bấm hoàn thành trên Web -> tự đóng phiên trên xe
                if (snap.tripActive && snap.tripId == rec.tripId)
                {
                    Serial.println("[TRIP] Completed remotely by Admin -> resetting cabin session");
                    buzzerSuccess();
                    resetSharedTrip();
                    setCabinDisplayOverride("Trip Completed", "Thank you!", 3000);
                }
            }
            else
            {
                consecutiveNetErrors++;
                Serial.printf(
                    "[GPS SYNC] Upload failed (%s) -> kept safely in LittleFS\n",
                    gpsRes.reason.c_str()
                );
                break;
            }
        }

        updateSharedNetworkState(
            modemReady,
            net4GReady,
            getPendingOfflineGpsCount()
        );

        // --------------------------------------------------------
        // 5. ƯU TIÊN 4: ẢNH CHỤP THEO YÊU CẦU ADMIN (ON-DEMAND)
        // --------------------------------------------------------
        pendingIsDrowsy = false;
        pendingHasFrame = hasPublishedCameraFrame(pendingIsDrowsy);
        if (
            pendingHasFrame &&
            !pendingIsDrowsy &&
            localJpegBuf != nullptr &&
            uxQueueMessagesWaiting(authRequestQueue) == 0 &&
            getPendingOfflineGpsCount() <= 2
        )
        {
            if (systemEvents)
            {
                xEventGroupClearBits(systemEvents, BIT_LIVE_CAM_UPLOAD_REQ);
            }

            size_t jpegLen = 0;
            long tripId = 0;
            bool isDrowsy = false;
            bool faceDetected = false;
            double lat = 0.0;
            double lng = 0.0;
            float perclos = 0.0f;
            uint32_t eyeMs = 0;

            if (copyPublishedCameraFrame(
                    localJpegBuf,
                    uploadCap,
                    jpegLen,
                    tripId,
                    isDrowsy,
                    faceDetected,
                    lat,
                    lng,
                    perclos,
                    eyeMs) &&
                tripId > 0)
            {
                SharedAppState snap = getAppStateSnapshot();
                CameraUploadResult camRes = postCameraImage(
                    String(snap.deviceId),
                    tripId,
                    localJpegBuf,
                    jpegLen,
                    false,
                    faceDetected,
                    perclos,
                    eyeMs,
                    true
                );
                if (!camRes.requestOK)
                {
                    consecutiveNetErrors++;
                }
                else
                {
                    consecutiveNetErrors = 0;
                }
            }
        }

        // --------------------------------------------------------
        // 6. ƯU TIÊN 5: KIỂM TRA LỆNH CHỤP TỪ ADMIN (MỖI 8 GIÂY)
        // --------------------------------------------------------
        {
            SharedAppState snap = getAppStateSnapshot();
            if (
                snap.tripActive &&
                net4GReady &&
                uxQueueMessagesWaiting(authRequestQueue) == 0 &&
                (uint32_t)(now - lastCmdPollMs) >= CAMERA_CMD_POLL_INTERVAL_MS
            )
            {
                lastCmdPollMs = now;
                if (checkCameraCaptureCommand(String(snap.deviceId)))
                {
                    Serial.println("[ADMIN CMD] Capture requested -> notifying Core 1");
                    if (systemEvents)
                    {
                        xEventGroupSetBits(systemEvents, BIT_ADMIN_CAPTURE_REQ);
                    }
                }
            }
        }

        // QUAN TRỌNG: xClearOnExit = pdFALSE để KHÔNG tự xóa mất cờ sự kiện trước vòng lặp mới!
        if (systemEvents)
        {
            xEventGroupWaitBits(
                systemEvents,
                BIT_NEED_SIM | BIT_DROWSY_UPLOAD_REQ | BIT_LIVE_CAM_UPLOAD_REQ,
                pdFALSE,
                pdFALSE,
                pdMS_TO_TICKS(100)
            );
            xEventGroupClearBits(systemEvents, BIT_NEED_SIM);
        }
        else
        {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

bool createTaskGSM()
{
    BaseType_t result = xTaskCreatePinnedToCore(
        taskGSM,
        "taskGSM",
        10240,  // Stack rộng cho xử lý chuỗi AT HTTPS & JSON
        NULL,
        2,
        NULL,
        0       // Pin vào Core 0 để Core 1 hoàn toàn rảnh chạy Camera + AI
    );

    if (result != pdPASS)
    {
        Serial.println("[ERROR] Cannot create taskGSM on Core 0");
        return false;
    }

    Serial.println("[OK] taskGSM pinned to Core 0");
    return true;
}
