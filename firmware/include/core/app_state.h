#ifndef APP_STATE_H
#define APP_STATE_H

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/queue.h>

// ============================================================
// DROWSINESS LEVEL
// ============================================================

enum DrowsinessLevel : uint8_t
{
    DROWSY_NONE = 0,
    DROWSY_LEVEL_WARN = 1,   // Nhắc nhở sớm (nhắm mắt > 1.2s / ngáp / PERCLOS trung bình)
    DROWSY_LEVEL_ALARM = 2   // Báo động nguy hiểm (nhắm mắt > 1.8s / PERCLOS cao)
};

// ============================================================
// CABIN UI STATE
// ============================================================

enum CabinAuthState : uint8_t
{
    CABIN_WAIT_RFID = 0,
    CABIN_WAIT_PIN,
    CABIN_CHECKING_CLOUD,
    CABIN_LOCKED_OUT,
    CABIN_TRIP_ACTIVE
};

// ============================================================
// AUTH REQUEST / RESPONSE MESSAGES (TASK AUTH <-> TASK NETWORK)
// ============================================================

struct AuthRequestMsg
{
    bool isCardPrecheck;
    uint16_t seq;
    char rfidUid[32];
    char pin[12];
};

struct AuthResponseMsg
{
    bool isCardPrecheck;
    uint16_t seq;
    bool networkOK;
    bool granted;
    bool tripActivated;

    long tripId;

    char reason[40];
    char deliveryChannel[16];
    char driverCode[24];
    char driverName[48];
    char vehicleCode[24];
    char tripCode[32];
    char tripStatus[24];
    char destination[48];
};

// ============================================================
// GPS RECORD (DÙNG CHO QUEUE & LITTLEFS STORE-AND-FORWARD)
// ============================================================

struct GpsPointRecord
{
    long tripId;
    double latitude;
    double longitude;
    double speedKmh;
    double hdop;
    double courseDeg;
    uint32_t satellites;
    uint32_t uptimeSec;
};

// ============================================================
// SHARED APPLICATION SNAPSHOT
// ============================================================

struct SharedAppState
{
    // Trạng thái cabin & chuyến đi
    CabinAuthState cabinState;
    bool tripActive;
    long tripId;

    char deviceId[24];
    char driverCode[24];
    char driverName[48];
    char vehicleCode[24];
    char tripCode[32];
    char tripStatus[24];
    char destination[48];

    // Dòng hiển thị phụ khi nhập PIN hoặc thông báo ngắn
    char lcdTitle[20];
    char lcdSubtitle[20];
    uint32_t lcdOverrideUntilMs;

    // Bảo mật khóa tạm khi nhập sai liên tiếp
    uint8_t failedAuthCount;
    uint32_t lockoutUntilMs;

    // Mạng & đệm offline
    bool modemReady;
    bool net4GReady;
    uint32_t pendingOfflineGps;

    // GPS & thời gian lái liên tục
    bool gpsFix;
    double latitude;
    double longitude;
    double speedKmh;
    double hdop;
    uint32_t satellites;
    uint32_t continuousDrivingSec;
    bool drivingOvertimeWarn;

    // Trạng thái AI chống buồn ngủ (Core 1 cập nhật)
    bool faceDetected;
    DrowsinessLevel drowsyLevel;
    float perclosPct;
    uint32_t eyeClosedMs;
    bool yawning;
    float aiFps;
};

// ============================================================
// SHARED CAMERA JPEG BUFFER IN PSRAM (CORE 1 -> CORE 0 UPLOAD)
// ============================================================

struct SharedCameraFrame
{
    uint8_t *buf;
    size_t capacity;
    size_t len;
    long tripId;
    bool isDrowsyEvent;
    bool faceDetected;
    double eventLat;
    double eventLng;
    float perclosPct;
    uint32_t eyeClosedMs;
};

// ============================================================
// GLOBAL HANDLES
// ============================================================

extern SemaphoreHandle_t i2cMutex;
extern SemaphoreHandle_t outputMutex;
extern SemaphoreHandle_t stateMutex;
extern SemaphoreHandle_t cameraBufMutex;

extern QueueHandle_t authRequestQueue;
extern QueueHandle_t authResponseQueue;
extern QueueHandle_t gpsLiveQueue;

// ============================================================
// INITIALIZATION & SAFE ACCESSORS
// ============================================================

bool initAppSyncObjects();

SharedAppState getAppStateSnapshot();

void setCabinDisplayOverride(
    const char *line1,
    const char *line2,
    uint32_t durationMs
);

void updateCabinAuthState(
    CabinAuthState state,
    const char *line1 = nullptr,
    const char *line2 = nullptr
);

void activateSharedTrip(
    long tripId,
    const char *driverCode,
    const char *driverName,
    const char *vehicleCode,
    const char *tripCode,
    const char *tripStatus,
    const char *destination
);

void resetSharedTrip();

void updateSharedGpsState(
    bool fix,
    double lat,
    double lng,
    double speedKmh,
    double hdop,
    uint32_t satellites,
    uint32_t continuousDrivingSec,
    bool overtimeWarn
);

void updateSharedNetworkState(
    bool modemReady,
    bool net4GReady,
    uint32_t pendingOfflineGps
);

void updateSharedDrowsyState(
    bool faceDetected,
    DrowsinessLevel level,
    float perclosPct,
    uint32_t eyeClosedMs,
    bool yawning,
    float aiFps
);

// Sao chép frame JPEG từ Core 1 sang vùng đệm PSRAM dùng chung để Core 0 upload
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
);

// Core 0 đọc bản sao frame JPEG để gửi qua A7680C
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
);

// Kiểm tra nhanh xem có frame JPEG nào đang chờ upload trong PSRAM không
bool hasPublishedCameraFrame(bool &outIsDrowsyEvent);

size_t getSharedCameraBufferCapacity();

#endif
