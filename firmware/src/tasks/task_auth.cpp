// ============================================================
// task_auth.cpp (CORE 0 - PRIORITY 3)
//
// Nhiệm vụ:
// 1. Máy trạng thái xác thực 2 lớp tại cabin: RFID -> PIN/OTP -> Cloud.
// 2. Xử lý phím bấm mượt mà (không bị treo khi mạng 4G chậm).
// 3. Đếm số lần sai liên tiếp: sai đủ 3 lần khóa quẹt thẻ 15 phút.
// 4. Khi đang chạy chuyến: cho phép bấm phím D xem thông tin nhanh,
//    hoặc bấm C hai lần khi xe đang đỗ để kết thúc phiên cục bộ.
// ============================================================

#include <Arduino.h>
#include <esp_task_wdt.h>
#include <string.h>

#include "tasks/task_auth.h"
#include "drivers/rfid.h"
#include "drivers/keypad.h"
#include "drivers/output.h"
#include "core/app_state.h"
#include "core/system_bits.h"
#include "config/settings.h"

static const uint32_t PIN_ENTRY_TIMEOUT_MS =
    AUTH_USE_DYNAMIC_OTP ? AUTH_OTP_ENTRY_TIMEOUT_MS : 45000UL;
static const uint32_t CLOUD_AUTH_TIMEOUT_MS = 50000;

static void buildMaskedPin(size_t len, char *outBuf, size_t bufSize)
{
    if (bufSize == 0)
    {
        return;
    }
    size_t n = (len < bufSize - 1) ? len : (bufSize - 1);
    for (size_t i = 0; i < n; i++)
    {
        outBuf[i] = '*';
    }
    outBuf[n] = '\0';
}

void taskAuth(void *pv)
{
    Serial.print("[TASK AUTH] Started on Core ");
    Serial.println(xPortGetCoreID());

    esp_task_wdt_add(NULL);

    String currentRfid = "";
    String currentPin = "";
    uint32_t stateEnteredMs = millis();

    uint8_t failedCount = 0;
    uint32_t lockoutEndMs = 0;
    bool confirmLocalLogout = false;
    uint32_t confirmLogoutDeadlineMs = 0;
    uint16_t authSeq = 0;
    bool readerOk = true;
    uint32_t lastReaderCheckMs = 0;

    updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");

    while (1)
    {
        esp_task_wdt_reset();

        const uint32_t now = millis();
        SharedAppState snap = getAppStateSnapshot();

        // Đồng bộ nếu chuyến đi vừa bị kết thúc từ phía Server (qua taskGSM)
        if (!snap.tripActive && snap.cabinState == CABIN_TRIP_ACTIVE)
        {
            relayOff();
            updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
            snap = getAppStateSnapshot();
        }

        switch (snap.cabinState)
        {
            // ====================================================
            // 1. TẠM KHÓA KHI NHẬP SAI QUÁ 3 LẦN
            // ====================================================
            case CABIN_LOCKED_OUT:
            {
                if ((int32_t)(now - lockoutEndMs) >= 0)
                {
                    failedCount = 0;
                    lockoutEndMs = 0;
                    Serial.println("[AUTH] Lockout expired -> ready for RFID");
                    buzzerRFID();
                    updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                }
                else
                {
                    uint32_t remainSec = (lockoutEndMs - now) / 1000UL;
                    char line2[20];
                    snprintf(
                        line2,
                        sizeof(line2),
                        "Wait %02lu:%02lu",
                        (unsigned long)(remainSec / 60UL),
                        (unsigned long)(remainSec % 60UL)
                    );
                    updateCabinAuthState(CABIN_LOCKED_OUT, "Card Locked!", line2);

                    // Đọc bỏ phím thừa nếu tài xế bấm trong lúc khóa
                    if (readKeypad() != '\0')
                    {
                        buzzerError();
                    }
                }
                break;
            }

            // ====================================================
            // 2. CHỜ QUẸT THẺ RFID
            // ====================================================
            case CABIN_WAIT_RFID:
            {
                // Xả sạch phím cũ
                (void)readKeypad();

                // Kiểm tra định kỳ đầu đọc RC522; mất kết nối thì thử khôi phục
                if ((uint32_t)(now - lastReaderCheckMs) >= AUTH_RFID_RECOVERY_INTERVAL_MS)
                {
                    lastReaderCheckMs = now;
                    const bool wasOk = readerOk;
                    readerOk = rfidReaderOK() || recoverRFID();
                    if (!readerOk)
                    {
                        if (wasOk)
                        {
                            Serial.println("[RFID] Reader lost -> retrying every 5s");
                            outputError();
                        }
                        updateCabinAuthState(CABIN_WAIT_RFID, "RFID Reader Err", "Retrying...");
                    }
                    else if (!wasOk)
                    {
                        Serial.println("[RFID] Reader recovered");
                        buzzerRFID();
                        updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                    }
                }
                if (!readerOk)
                {
                    break;
                }

                String uid = "";
                if (readRFID(uid) && uid.length() > 0)
                {
                    buzzerRFID();
                    currentRfid = uid;
                    currentPin = "";
                    stateEnteredMs = now;

                    Serial.println();
                    Serial.println("================================");
                    Serial.println(" RFID DETECTED");
                    Serial.println("================================");
                    Serial.print("UID: ");
                    Serial.println(currentRfid);

                    // Xóa phản hồi cũ tồn đọng nếu có
                    xQueueReset(authResponseQueue);

#if AUTH_USE_DYNAMIC_OTP
                    AuthRequestMsg preReq = {};
                    preReq.isCardPrecheck = true;
                    preReq.seq = ++authSeq;
                    strncpy(preReq.rfidUid, currentRfid.c_str(), sizeof(preReq.rfidUid) - 1);
                    if (xQueueSend(authRequestQueue, &preReq, pdMS_TO_TICKS(100)) == pdTRUE)
                    {
                        updateCabinAuthState(
                            CABIN_CHECKING_CLOUD,
                            "Sending OTP...",
                            "Please wait"
                        );
                        if (systemEvents)
                        {
                            xEventGroupSetBits(systemEvents, BIT_NEED_SIM);
                        }
                    }
                    else
                    {
                        outputError();
                        setCabinDisplayOverride("System Busy", "Try again", 1800);
                        updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                    }
#else
                    updateCabinAuthState(CABIN_WAIT_PIN, "RFID OK", "Enter PIN/OTP");
#endif
                }
                break;
            }

            // ====================================================
            // 3. NHẬP MÃ PIN / OTP TRÊN KEYPAD 4x4
            // ====================================================
            case CABIN_WAIT_PIN:
            {
                // Quá 45 giây không bấm phím -> tự hủy phiên nhập
                if ((uint32_t)(now - stateEnteredMs) > PIN_ENTRY_TIMEOUT_MS)
                {
                    Serial.println("[AUTH] PIN input timeout -> reset");
                    currentPin = "";
                    currentRfid = "";
                    buzzerCancel();
                    updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                    break;
                }

                char key = readKeypad();
                if (key == '\0')
                {
                    break;
                }

                stateEnteredMs = now;
                buzzerKey();

                if (key == 'C')
                {
                    Serial.println("[AUTH] Cancelled by driver.");
                    currentPin = "";
                    currentRfid = "";
                    buzzerCancel();
                    updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                    break;
                }

                if (key == '*')
                {
                    if (currentPin.length() > 0)
                    {
                        currentPin.remove(currentPin.length() - 1);
                    }
                    char masked[16];
                    buildMaskedPin(currentPin.length(), masked, sizeof(masked));
                    updateCabinAuthState(
                        CABIN_WAIT_PIN,
                        "Enter PIN/OTP",
                        currentPin.length() > 0 ? masked : "_"
                    );
                    break;
                }

                if (key == '#')
                {
                    if (currentPin.length() == 0)
                    {
                        break;
                    }
#if AUTH_USE_DYNAMIC_OTP
                    if (currentPin.length() != AUTH_OTP_LENGTH)
                    {
                        buzzerError();
                        setCabinDisplayOverride("OTP needs", "6 digits", 1200);
                        break;
                    }
#endif

                    AuthRequestMsg req = {};
                    req.isCardPrecheck = false;
                    req.seq = ++authSeq;
                    strncpy(req.rfidUid, currentRfid.c_str(), sizeof(req.rfidUid) - 1);
                    strncpy(req.pin, currentPin.c_str(), sizeof(req.pin) - 1);

                    // Xóa ngay PIN khỏi bộ nhớ của taskAuth
                    currentPin = "";
                    stateEnteredMs = now;

                    xQueueReset(authResponseQueue);
                    if (xQueueSend(authRequestQueue, &req, pdMS_TO_TICKS(100)) == pdTRUE)
                    {
                        memset(&req, 0, sizeof(req));
                        updateCabinAuthState(
                            CABIN_CHECKING_CLOUD,
                            "Checking...",
                            "Please wait"
                        );
                        if (systemEvents)
                        {
                            xEventGroupSetBits(systemEvents, BIT_NEED_SIM);
                        }
                        Serial.println("[AUTH] Queued cloud verification request.");
                    }
                    else
                    {
                        memset(&req, 0, sizeof(req));
                        outputError();
                        setCabinDisplayOverride("System Busy", "Try again", 1800);
                        updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                    }
                    break;
                }

                if (key >= '0' && key <= '9')
                {
                    if (currentPin.length() < (AUTH_USE_DYNAMIC_OTP ? AUTH_OTP_LENGTH : AUTH_PIN_MAX_LEN))
                    {
                        currentPin += key;
                        char masked[16];
                        buildMaskedPin(currentPin.length(), masked, sizeof(masked));
                        updateCabinAuthState(CABIN_WAIT_PIN, "Enter PIN/OTP", masked);
                    }
                }
                break;
            }

            // ====================================================
            // 4. CHỜ KẾT QUẢ XÁC THỰC BẤT ĐỒNG BỘ TỪ TASK MẠNG
            // ====================================================
            case CABIN_CHECKING_CLOUD:
            {
                AuthResponseMsg resp = {};
                bool gotResp = false;
                if (xQueueReceive(authResponseQueue, &resp, 0) == pdTRUE)
                {
                    if (resp.seq == authSeq)
                    {
                        gotResp = true;
                    }
                    else
                    {
                        // Phản hồi muộn của lượt quẹt/yêu cầu trước -> bỏ qua
                        Serial.printf("[AUTH] Dropped stale response (seq %u != %u)\n", resp.seq, authSeq);
                        break;
                    }
                }
                if (gotResp)
                {
                    if (resp.isCardPrecheck)
                    {
                        if (!resp.networkOK)
                        {
                            outputError();
                            setCabinDisplayOverride("Network Error", resp.reason, 2200);
                            updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                            break;
                        }

                        if (!resp.granted)
                        {
                            outputError();
                            if (strcmp(resp.reason, "CARD_LOCKED_15M") == 0)
                            {
                                lockoutEndMs = millis() + AUTH_LOCKOUT_DURATION_MS;
                                setCabinDisplayOverride("Card Locked!", "Wait 15 min", 2500);
                                updateCabinAuthState(CABIN_LOCKED_OUT, "Card Locked!", "Wait 15:00");
                            }
                            else
                            {
                                setCabinDisplayOverride("Card Denied", resp.reason, 2200);
                                updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                            }
                            break;
                        }

                        char line1[20];
                        snprintf(
                            line1,
                            sizeof(line1),
                            "OTP (%s)",
                            resp.deliveryChannel[0] ? resp.deliveryChannel : "APP"
                        );
                        stateEnteredMs = millis();
                        currentPin = "";
                        updateCabinAuthState(CABIN_WAIT_PIN, line1, "Enter 6-dig OTP");
                        break;
                    }

                    if (!resp.networkOK)
                    {
                        Serial.print("[AUTH] Network error: ");
                        Serial.println(resp.reason);

                        outputError();
                        setCabinDisplayOverride("Network Error", resp.reason, 2200);
                        updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                        break;
                    }

                    if (!resp.granted)
                    {
                        failedCount++;
                        Serial.printf(
                            "[AUTH] Access denied (%u/%u): %s\n",
                            failedCount,
                            (unsigned)AUTH_MAX_FAILED_ATTEMPTS,
                            resp.reason
                        );

                        outputError();

                        if (
                            failedCount >= AUTH_MAX_FAILED_ATTEMPTS ||
                            strcmp(resp.reason, "CARD_LOCKED_15M") == 0
                        )
                        {
                            lockoutEndMs = millis() + AUTH_LOCKOUT_DURATION_MS;
                            Serial.println("[AUTH] Max failed attempts reached -> locking 15 min!");
                            setCabinDisplayOverride("Wrong 3 times!", "Locked 15 min", 2500);
                            updateCabinAuthState(CABIN_LOCKED_OUT, "Card Locked!", "Wait 15:00");
                        }
                        else
                        {
                            setCabinDisplayOverride("Access Denied", resp.reason, 2200);
                            updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                        }
                        break;
                    }

                    // Xác thực hợp lệ!
                    failedCount = 0;
                    outputSuccess();

                    if (!resp.tripActivated || resp.tripId <= 0)
                    {
                        Serial.print("[TRIP] Auth OK but trip not active: ");
                        Serial.println(resp.reason);
                        relayOff();
                        setCabinDisplayOverride("Auth Granted", resp.reason, 2200);
                        resetSharedTrip();
                        break;
                    }

                    Serial.println("================================");
                    Serial.println(" TRIP ACTIVE (DUAL-CORE MODE)");
                    Serial.println("================================");
                    Serial.printf("Driver  : %s (%s)\n", resp.driverCode, resp.driverName);
                    Serial.printf("Vehicle : %s\n", resp.vehicleCode);
                    Serial.printf("Trip    : %s (#%ld)\n", resp.tripCode, resp.tripId);
                    Serial.printf("Dest    : %s\n", resp.destination);
                    Serial.println("================================");

                    activateSharedTrip(
                        resp.tripId,
                        resp.driverCode,
                        resp.driverName,
                        resp.vehicleCode,
                        resp.tripCode,
                        resp.tripStatus,
                        resp.destination
                    );
                    relayOn();
                    confirmLocalLogout = false;
                }
                else if ((uint32_t)(now - stateEnteredMs) > CLOUD_AUTH_TIMEOUT_MS)
                {
                    Serial.println("[AUTH] Cloud check timed out");
                    outputError();
                    setCabinDisplayOverride("Auth Timeout", "Check 4G", 2000);
                    updateCabinAuthState(CABIN_WAIT_RFID, "Scan RFID", "Waiting...");
                }
                break;
            }

            // ====================================================
            // 5. ĐANG TRONG CHUYẾN ĐI (CABIN_TRIP_ACTIVE)
            // ====================================================
            case CABIN_TRIP_ACTIVE:
            {
                if (confirmLocalLogout && (int32_t)(now - confirmLogoutDeadlineMs) >= 0)
                {
                    confirmLocalLogout = false;
                }

                char key = readKeypad();
                if (key != '\0')
                {
                    buzzerKey();

                    if (key == 'D')
                    {
                        // Phím D: Xem nhanh tài xế & điểm đến trên LCD
                        setCabinDisplayOverride(
                            snap.driverCode[0] ? snap.driverCode : "Driver Active",
                            snap.destination[0] ? snap.destination : snap.tripCode,
                            3000
                        );
                    }
                    else if (key == 'A')
                    {
                        // Phím A: Xem trạng thái hàng đợi LittleFS
                        char qLine[20];
                        snprintf(
                            qLine,
                            sizeof(qLine),
                            "Pending: %lu",
                            (unsigned long)snap.pendingOfflineGps
                        );
                        setCabinDisplayOverride("Offline Queue", qLine, 2500);
                    }
                    else if (key == 'C')
                    {
                        // Chỉ cho phép đăng xuất phiên cục bộ khi xe đang đứng yên
                        if (snap.speedKmh < 3.0)
                        {
                            confirmLocalLogout = true;
                            confirmLogoutDeadlineMs = now + 5000;
                            setCabinDisplayOverride("Lock Cabin?", "#:Yes  *:No", 5000);
                        }
                        else
                        {
                            setCabinDisplayOverride("Vehicle Moving", "Stop to lock", 2000);
                        }
                    }
                    else if (key == '#' && confirmLocalLogout)
                    {
                        confirmLocalLogout = false;
                        buzzerCancel();
                        Serial.println("[TRIP] Cabin locked locally by driver while parked.");
                        relayOff();
                        resetSharedTrip();
                        setCabinDisplayOverride("Cabin Locked", "Scan RFID", 1800);
                    }
                    else if (key == '*' && confirmLocalLogout)
                    {
                        confirmLocalLogout = false;
                        setCabinDisplayOverride("Trip Active", snap.tripCode, 1500);
                    }
                }
                break;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(35));
    }
}

bool createTaskAuth()
{
    BaseType_t result = xTaskCreatePinnedToCore(
        taskAuth,
        "taskAuth",
        6144,
        NULL,
        3,  // Ưu tiên cao trên Core 0 để quẹt thẻ/bấm phím nhạy tức thì
        NULL,
        0
    );

    if (result != pdPASS)
    {
        Serial.println("[ERROR] Cannot create taskAuth on Core 0");
        return false;
    }

    Serial.println("[OK] taskAuth pinned to Core 0");
    return true;
}
