#include "core/app_state.h"
#include "core/system_bits.h"
#include "config/settings.h"

#include <string.h>
#include <esp_heap_caps.h>

// ============================================================
// SYNCHRONIZATION HANDLES
// ============================================================

SemaphoreHandle_t i2cMutex = nullptr;
SemaphoreHandle_t outputMutex = nullptr;
SemaphoreHandle_t stateMutex = nullptr;
SemaphoreHandle_t cameraBufMutex = nullptr;

QueueHandle_t authRequestQueue = nullptr;
QueueHandle_t authResponseQueue = nullptr;
QueueHandle_t gpsLiveQueue = nullptr;

// ============================================================
// INTERNAL SHARED DATA
// ============================================================

static SharedAppState gState = {};
static SharedCameraFrame gCamFrame = {};

static const size_t SHARED_JPEG_MAX_BYTES = 64 * 1024; // 64 KB dư sức cho QVGA/VGA JPEG

static void safeCopyStr(char *dst, size_t dstSize, const char *src)
{
    if (dst == nullptr || dstSize == 0)
    {
        return;
    }
    if (src == nullptr)
    {
        dst[0] = '\0';
        return;
    }
    strncpy(dst, src, dstSize - 1);
    dst[dstSize - 1] = '\0';
}

// ============================================================
// INIT ALL MUTEXES, QUEUES & PSRAM SHARED BUFFERS
// ============================================================

bool initAppSyncObjects()
{
    i2cMutex = xSemaphoreCreateMutex();
    outputMutex = xSemaphoreCreateMutex();
    stateMutex = xSemaphoreCreateMutex();
    cameraBufMutex = xSemaphoreCreateMutex();

    authRequestQueue = xQueueCreate(2, sizeof(AuthRequestMsg));
    authResponseQueue = xQueueCreate(2, sizeof(AuthResponseMsg));
    gpsLiveQueue = xQueueCreate(16, sizeof(GpsPointRecord));

    if (
        !i2cMutex ||
        !outputMutex ||
        !stateMutex ||
        !cameraBufMutex ||
        !authRequestQueue ||
        !authResponseQueue ||
        !gpsLiveQueue
    )
    {
        Serial.println("[ERROR] Failed to create FreeRTOS sync objects");
        return false;
    }

    memset(&gState, 0, sizeof(gState));
    gState.cabinState = CABIN_WAIT_RFID;
    safeCopyStr(gState.deviceId, sizeof(gState.deviceId), DEVICE_ID_DEFAULT);
    safeCopyStr(gState.lcdTitle, sizeof(gState.lcdTitle), "Scan RFID");
    safeCopyStr(gState.lcdSubtitle, sizeof(gState.lcdSubtitle), "Waiting...");

    // Cấp phát vùng đệm JPEG trung gian ưu tiên trên PSRAM
    memset(&gCamFrame, 0, sizeof(gCamFrame));
    if (psramFound())
    {
        gCamFrame.buf = (uint8_t *)heap_caps_malloc(
            SHARED_JPEG_MAX_BYTES,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
        );
    }
    if (gCamFrame.buf == nullptr)
    {
        gCamFrame.buf = (uint8_t *)malloc(24 * 1024);
        gCamFrame.capacity = (gCamFrame.buf != nullptr) ? (24 * 1024) : 0;
    }
    else
    {
        gCamFrame.capacity = SHARED_JPEG_MAX_BYTES;
    }

    Serial.print("[SYNC] Shared JPEG upload buffer: ");
    Serial.print(gCamFrame.capacity / 1024);
    Serial.println(" KB");

    return true;
}

SharedAppState getAppStateSnapshot()
{
    SharedAppState snap = {};
    if (stateMutex && xSemaphoreTake(stateMutex, pdMS_TO_TICKS(50)) == pdTRUE)
    {
        snap = gState;
        xSemaphoreGive(stateMutex);
    }
    return snap;
}

void setCabinDisplayOverride(
    const char *line1,
    const char *line2,
    uint32_t durationMs
)
{
    if (stateMutex && xSemaphoreTake(stateMutex, pdMS_TO_TICKS(50)) == pdTRUE)
    {
        safeCopyStr(gState.lcdTitle, sizeof(gState.lcdTitle), line1);
        safeCopyStr(gState.lcdSubtitle, sizeof(gState.lcdSubtitle), line2);
        gState.lcdOverrideUntilMs = millis() + durationMs;
        xSemaphoreGive(stateMutex);
    }
}

void updateCabinAuthState(
    CabinAuthState state,
    const char *line1,
    const char *line2
)
{
    if (stateMutex && xSemaphoreTake(stateMutex, pdMS_TO_TICKS(50)) == pdTRUE)
    {
        gState.cabinState = state;
        if (line1 != nullptr)
        {
            safeCopyStr(gState.lcdTitle, sizeof(gState.lcdTitle), line1);
        }
        if (line2 != nullptr)
        {
            safeCopyStr(gState.lcdSubtitle, sizeof(gState.lcdSubtitle), line2);
        }
        xSemaphoreGive(stateMutex);
    }
}

void activateSharedTrip(
    long tripId,
    const char *driverCode,
    const char *driverName,
    const char *vehicleCode,
    const char *tripCode,
    const char *tripStatus,
    const char *destination
)
{
    if (stateMutex && xSemaphoreTake(stateMutex, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        gState.tripActive = true;
        gState.cabinState = CABIN_TRIP_ACTIVE;
        gState.tripId = tripId;
        gState.failedAuthCount = 0;
        gState.lockoutUntilMs = 0;

        safeCopyStr(gState.driverCode, sizeof(gState.driverCode), driverCode);
        safeCopyStr(gState.driverName, sizeof(gState.driverName), driverName);
        safeCopyStr(gState.vehicleCode, sizeof(gState.vehicleCode), vehicleCode);
        safeCopyStr(gState.tripCode, sizeof(gState.tripCode), tripCode);
        safeCopyStr(gState.tripStatus, sizeof(gState.tripStatus), tripStatus);
        safeCopyStr(gState.destination, sizeof(gState.destination), destination);

        safeCopyStr(gState.lcdTitle, sizeof(gState.lcdTitle), "Trip Active");
        safeCopyStr(gState.lcdSubtitle, sizeof(gState.lcdSubtitle), tripCode);
        gState.lcdOverrideUntilMs = millis() + 2500;

        xSemaphoreGive(stateMutex);
    }

    if (systemEvents)
    {
        xEventGroupSetBits(systemEvents, BIT_TRIP_ACTIVE);
    }
}

void resetSharedTrip()
{
    if (stateMutex && xSemaphoreTake(stateMutex, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        gState.tripActive = false;
        gState.cabinState = CABIN_WAIT_RFID;
        gState.tripId = 0;
        gState.tripCode[0] = '\0';
        gState.tripStatus[0] = '\0';
        gState.destination[0] = '\0';
        gState.drowsyLevel = DROWSY_NONE;

        safeCopyStr(gState.lcdTitle, sizeof(gState.lcdTitle), "Scan RFID");
        safeCopyStr(gState.lcdSubtitle, sizeof(gState.lcdSubtitle), "Waiting...");

        xSemaphoreGive(stateMutex);
    }

    if (systemEvents)
    {
        xEventGroupClearBits(
            systemEvents,
            BIT_TRIP_ACTIVE | BIT_DROWSY_ALARM_ACTIVE
        );
    }
}

void updateSharedGpsState(
    bool fix,
    double lat,
    double lng,
    double speedKmh,
    double hdop,
    uint32_t satellites,
    uint32_t continuousDrivingSec,
    bool overtimeWarn
)
{
    if (stateMutex && xSemaphoreTake(stateMutex, pdMS_TO_TICKS(50)) == pdTRUE)
    {
        gState.gpsFix = fix;
        if (fix)
        {
            gState.latitude = lat;
            gState.longitude = lng;
        }
        gState.speedKmh = speedKmh;
        gState.hdop = hdop;
        gState.satellites = satellites;
        gState.continuousDrivingSec = continuousDrivingSec;
        gState.drivingOvertimeWarn = overtimeWarn;
        xSemaphoreGive(stateMutex);
    }
}

void updateSharedNetworkState(
    bool modemReady,
    bool net4GReady,
    uint32_t pendingOfflineGps
)
{
    if (stateMutex && xSemaphoreTake(stateMutex, pdMS_TO_TICKS(50)) == pdTRUE)
    {
        gState.modemReady = modemReady;
        gState.net4GReady = net4GReady;
        gState.pendingOfflineGps = pendingOfflineGps;
        xSemaphoreGive(stateMutex);
    }
}

void updateSharedDrowsyState(
    bool faceDetected,
    DrowsinessLevel level,
    float perclosPct,
    uint32_t eyeClosedMs,
    bool yawning,
    float aiFps
)
{
    if (stateMutex && xSemaphoreTake(stateMutex, pdMS_TO_TICKS(50)) == pdTRUE)
    {
        gState.faceDetected = faceDetected;
        gState.drowsyLevel = level;
        gState.perclosPct = perclosPct;
        gState.eyeClosedMs = eyeClosedMs;
        gState.yawning = yawning;
        gState.aiFps = aiFps;
        xSemaphoreGive(stateMutex);
    }
}

bool hasPublishedCameraFrame(bool &outIsDrowsyEvent)
{
    outIsDrowsyEvent = false;
    if (!cameraBufMutex || xSemaphoreTake(cameraBufMutex, pdMS_TO_TICKS(30)) != pdTRUE)
    {
        return false;
    }

    bool hasFrame = (gCamFrame.len > 0);
    outIsDrowsyEvent = hasFrame && gCamFrame.isDrowsyEvent;

    xSemaphoreGive(cameraBufMutex);
    return hasFrame;
}

size_t getSharedCameraBufferCapacity()
{
    return gCamFrame.capacity;
}

bool publishCameraFrameForUpload(
    const uint8_t *jpegData,
    size_t jpegLen,
    long tripId,
    bool isDrowsyEvent,
    bool faceDetected,
    double lat,
    double lng,
    float perclosPct,
    uint32_t eyeClosedMs
)
{
    if (
        jpegData == nullptr ||
        jpegLen == 0 ||
        gCamFrame.buf == nullptr ||
        jpegLen > gCamFrame.capacity
    )
    {
        return false;
    }

    if (!cameraBufMutex || xSemaphoreTake(cameraBufMutex, pdMS_TO_TICKS(50)) != pdTRUE)
    {
        return false;
    }

    // Bảo vệ tuyệt đối ảnh sự kiện buồn ngủ chưa kịp gửi lên Azure;
    // ngược lại nếu chỉ là ảnh Live thường thì luôn cập nhật frame mới nhất (0ms lag).
    if (gCamFrame.isDrowsyEvent && !isDrowsyEvent && gCamFrame.len > 0)
    {
        xSemaphoreGive(cameraBufMutex);
        return false;
    }

    memcpy(gCamFrame.buf, jpegData, jpegLen);
    gCamFrame.len = jpegLen;
    gCamFrame.tripId = tripId;
    gCamFrame.isDrowsyEvent = isDrowsyEvent;
    gCamFrame.faceDetected = faceDetected;
    gCamFrame.eventLat = lat;
    gCamFrame.eventLng = lng;
    gCamFrame.perclosPct = perclosPct;
    gCamFrame.eyeClosedMs = eyeClosedMs;

    xSemaphoreGive(cameraBufMutex);

    if (systemEvents)
    {
        xEventGroupSetBits(
            systemEvents,
            isDrowsyEvent ? BIT_DROWSY_UPLOAD_REQ : BIT_LIVE_CAM_UPLOAD_REQ
        );
    }

    return true;
}

bool copyPublishedCameraFrame(
    uint8_t *destBuf,
    size_t destCapacity,
    size_t &outLen,
    long &outTripId,
    bool &outIsDrowsyEvent,
    bool &outFaceDetected,
    double &outLat,
    double &outLng,
    float &outPerclosPct,
    uint32_t &outEyeClosedMs
)
{
    outLen = 0;
    if (destBuf == nullptr || gCamFrame.buf == nullptr)
    {
        return false;
    }

    if (!cameraBufMutex || xSemaphoreTake(cameraBufMutex, pdMS_TO_TICKS(100)) != pdTRUE)
    {
        return false;
    }

    if (gCamFrame.len == 0 || gCamFrame.len > destCapacity)
    {
        xSemaphoreGive(cameraBufMutex);
        return false;
    }

    memcpy(destBuf, gCamFrame.buf, gCamFrame.len);
    outLen = gCamFrame.len;
    outTripId = gCamFrame.tripId;
    outIsDrowsyEvent = gCamFrame.isDrowsyEvent;
    outFaceDetected = gCamFrame.faceDetected;
    outLat = gCamFrame.eventLat;
    outLng = gCamFrame.eventLng;
    outPerclosPct = gCamFrame.perclosPct;
    outEyeClosedMs = gCamFrame.eyeClosedMs;

    // Đánh dấu đã lấy ra để sẵn sàng nhận frame mới
    gCamFrame.len = 0;
    gCamFrame.isDrowsyEvent = false;

    xSemaphoreGive(cameraBufMutex);
    return true;
}
