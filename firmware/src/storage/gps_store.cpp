#include "storage/gps_store.h"
#include "config/settings.h"

#include <FS.h>
#include <LittleFS.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *IDX_FILE_PATH = "/gps_queue.idx";
static const size_t COMPACT_THRESHOLD_BYTES = 8192;

static SemaphoreHandle_t fsMutex = nullptr;
static bool fsReady = false;
static size_t readOffset = 0;
static uint32_t pendingCount = 0;

// Kiểm tra file tồn tại trực tiếp qua POSIX stat để tránh log lỗi giả
// "[E][vfs_api.cpp:105] open(): ... does not exist" của LittleFS.exists()
static bool littlefsFileExists(const char *relPath)
{
    if (!relPath || relPath[0] == '\0')
    {
        return false;
    }
    char fullPath[96];
    snprintf(
        fullPath,
        sizeof(fullPath),
        "/littlefs%s%s",
        (relPath[0] == '/') ? "" : "/",
        relPath
    );
    struct stat st;
    return (stat(fullPath, &st) == 0);
}

// ============================================================
// INTERNAL HELPERS (CALLER HOLDS fsMutex)
// ============================================================

static void safeRemoveLittlefs(const char *path)
{
    if (littlefsFileExists(path))
    {
        LittleFS.remove(path);
    }
}

static void saveReadOffsetLocked()
{
    File idx = LittleFS.open(IDX_FILE_PATH, "w");
    if (idx)
    {
        idx.println((unsigned long)readOffset);
        idx.close();
    }
}

static size_t loadReadOffsetLocked()
{
    if (!littlefsFileExists(IDX_FILE_PATH))
    {
        return 0;
    }

    File idx = LittleFS.open(IDX_FILE_PATH, "r");
    if (!idx)
    {
        return 0;
    }

    String line = idx.readStringUntil('\n');
    idx.close();
    line.trim();
    return (size_t)strtoul(line.c_str(), nullptr, 10);
}

static bool parseRecordLine(const String &line, GpsPointRecord &out)
{
    long tripId = 0;
    double lat = 0.0;
    double lng = 0.0;
    double speed = 0.0;
    double hdop = 0.0;
    double course = 0.0;
    unsigned long sats = 0;
    unsigned long upSec = 0;

    int parsed = sscanf(
        line.c_str(),
        "%ld,%lf,%lf,%lf,%lf,%lf,%lu,%lu",
        &tripId,
        &lat,
        &lng,
        &speed,
        &hdop,
        &course,
        &sats,
        &upSec
    );

    if (parsed < 8 || tripId <= 0)
    {
        return false;
    }

    out.tripId = tripId;
    out.latitude = lat;
    out.longitude = lng;
    out.speedKmh = speed;
    out.hdop = hdop;
    out.courseDeg = course;
    out.satellites = (uint32_t)sats;
    out.uptimeSec = (uint32_t)upSec;
    return true;
}

static uint32_t recountRemainingLocked()
{
    if (!littlefsFileExists(GPS_QUEUE_FILE_PATH))
    {
        readOffset = 0;
        return 0;
    }

    File f = LittleFS.open(GPS_QUEUE_FILE_PATH, "r");
    if (!f)
    {
        readOffset = 0;
        return 0;
    }

    size_t fsize = f.size();
    if (readOffset >= fsize)
    {
        f.close();
        LittleFS.remove(GPS_QUEUE_FILE_PATH);
        LittleFS.remove(IDX_FILE_PATH);
        readOffset = 0;
        return 0;
    }

    f.seek(readOffset, SeekSet);
    uint32_t cnt = 0;
    while (f.available())
    {
        String line = f.readStringUntil('\n');
        line.trim();
        GpsPointRecord dummy;
        if (line.length() > 0 && parseRecordLine(line, dummy))
        {
            cnt++;
        }
    }
    f.close();
    return cnt;
}

static void compactQueueLocked(size_t skipRecords = 0)
{
    if (!littlefsFileExists(GPS_QUEUE_FILE_PATH))
    {
        readOffset = 0;
        pendingCount = 0;
        return;
    }

    File src = LittleFS.open(GPS_QUEUE_FILE_PATH, "r");
    if (!src)
    {
        return;
    }

    if (readOffset < src.size())
    {
        src.seek(readOffset, SeekSet);
    }

    File dst = LittleFS.open(GPS_QUEUE_TMP_PATH, "w");
    if (!dst)
    {
        src.close();
        return;
    }

    uint32_t kept = 0;
    size_t skipped = 0;

    while (src.available())
    {
        String line = src.readStringUntil('\n');
        line.trim();
        GpsPointRecord dummy;
        if (line.length() == 0 || !parseRecordLine(line, dummy))
        {
            continue;
        }
        if (skipped < skipRecords)
        {
            skipped++;
            continue;
        }
        dst.println(line);
        kept++;
    }

    src.close();
    dst.close();

    LittleFS.remove(GPS_QUEUE_FILE_PATH);
    if (kept > 0)
    {
        LittleFS.rename(GPS_QUEUE_TMP_PATH, GPS_QUEUE_FILE_PATH);
    }
    else
    {
        LittleFS.remove(GPS_QUEUE_TMP_PATH);
    }

    readOffset = 0;
    pendingCount = kept;
    if (kept == 0)
    {
        LittleFS.remove(IDX_FILE_PATH);
    }
    else
    {
        saveReadOffsetLocked();
    }
}

// ============================================================
// PUBLIC API
// ============================================================

bool initGpsOfflineStore()
{
    Serial.println();
    Serial.println("================================");
    Serial.println(" LITTLEFS OFFLINE GPS QUEUE");
    Serial.println("================================");

    if (fsMutex == nullptr)
    {
        fsMutex = xSemaphoreCreateMutex();
    }

    if (!fsMutex)
    {
        Serial.println("[LITTLEFS ERROR] Cannot create mutex");
        return false;
    }

    if (!LittleFS.begin(true))
    {
        Serial.println("[LITTLEFS ERROR] Mount failed");
        fsReady = false;
        return false;
    }

    xSemaphoreTake(fsMutex, portMAX_DELAY);
    readOffset = loadReadOffsetLocked();
    pendingCount = recountRemainingLocked();
    fsReady = true;
    xSemaphoreGive(fsMutex);

    Serial.print("[LITTLEFS] Total bytes : ");
    Serial.println((unsigned long)LittleFS.totalBytes());
    Serial.print("[LITTLEFS] Used bytes  : ");
    Serial.println((unsigned long)LittleFS.usedBytes());
    Serial.print("[LITTLEFS] Pending GPS : ");
    Serial.println(pendingCount);

    return true;
}

bool enqueueOfflineGps(const GpsPointRecord &rec)
{
    if (!fsReady || rec.tripId <= 0)
    {
        return false;
    }

    if (xSemaphoreTake(fsMutex, pdMS_TO_TICKS(200)) != pdTRUE)
    {
        return false;
    }

    // Nếu vượt giới hạn an toàn thì bỏ bớt 10% bản ghi cũ nhất để tránh đầy Flash
    if (pendingCount >= GPS_QUEUE_MAX_RECORDS)
    {
        Serial.println("[LITTLEFS] Queue full -> trimming oldest GPS records");
        compactQueueLocked(GPS_QUEUE_MAX_RECORDS / 10);
    }

    File f = LittleFS.open(GPS_QUEUE_FILE_PATH, "a");
    if (!f)
    {
        xSemaphoreGive(fsMutex);
        return false;
    }

    char line[140];
    snprintf(
        line,
        sizeof(line),
        "%ld,%.6f,%.6f,%.2f,%.2f,%.1f,%lu,%lu",
        rec.tripId,
        rec.latitude,
        rec.longitude,
        rec.speedKmh,
        rec.hdop,
        rec.courseDeg,
        (unsigned long)rec.satellites,
        (unsigned long)rec.uptimeSec
    );

    size_t written = f.println(line);
    f.close();

    if (written > 0)
    {
        pendingCount++;
    }

    xSemaphoreGive(fsMutex);
    return (written > 0);
}

bool peekOfflineGps(
    GpsPointRecord &outRec,
    size_t &outNextOffset
)
{
    outNextOffset = 0;
    if (!fsReady)
    {
        return false;
    }

    if (xSemaphoreTake(fsMutex, pdMS_TO_TICKS(200)) != pdTRUE)
    {
        return false;
    }

    if (pendingCount == 0 || !littlefsFileExists(GPS_QUEUE_FILE_PATH))
    {
        pendingCount = 0;
        xSemaphoreGive(fsMutex);
        return false;
    }

    File f = LittleFS.open(GPS_QUEUE_FILE_PATH, "r");
    if (!f)
    {
        xSemaphoreGive(fsMutex);
        return false;
    }

    if (readOffset >= f.size())
    {
        f.close();
        LittleFS.remove(GPS_QUEUE_FILE_PATH);
        LittleFS.remove(IDX_FILE_PATH);
        readOffset = 0;
        pendingCount = 0;
        xSemaphoreGive(fsMutex);
        return false;
    }

    f.seek(readOffset, SeekSet);

    bool found = false;
    while (f.available())
    {
        String line = f.readStringUntil('\n');
        size_t posAfterLine = f.position();
        line.trim();

        if (line.length() == 0)
        {
            readOffset = posAfterLine;
            continue;
        }

        if (parseRecordLine(line, outRec))
        {
            outNextOffset = posAfterLine;
            found = true;
            break;
        }
        else
        {
            // Dòng hỏng hiếm gặp -> bỏ qua an toàn
            readOffset = posAfterLine;
        }
    }

    f.close();

    if (!found)
    {
        LittleFS.remove(GPS_QUEUE_FILE_PATH);
        LittleFS.remove(IDX_FILE_PATH);
        readOffset = 0;
        pendingCount = 0;
    }

    xSemaphoreGive(fsMutex);
    return found;
}

bool ackOfflineGps(size_t nextOffset)
{
    if (!fsReady)
    {
        return false;
    }

    if (xSemaphoreTake(fsMutex, pdMS_TO_TICKS(200)) != pdTRUE)
    {
        return false;
    }

    if (nextOffset > readOffset)
    {
        readOffset = nextOffset;
    }

    if (pendingCount > 0)
    {
        pendingCount--;
    }

    File f = LittleFS.open(GPS_QUEUE_FILE_PATH, "r");
    size_t fsize = f ? f.size() : 0;
    if (f)
    {
        f.close();
    }

    if (pendingCount == 0 || readOffset >= fsize)
    {
        safeRemoveLittlefs(GPS_QUEUE_FILE_PATH);
        safeRemoveLittlefs(IDX_FILE_PATH);
        readOffset = 0;
        pendingCount = 0;
    }
    else if (readOffset >= COMPACT_THRESHOLD_BYTES)
    {
        compactQueueLocked(0);
    }
    else
    {
        saveReadOffsetLocked();
    }

    xSemaphoreGive(fsMutex);
    return true;
}

uint32_t getPendingOfflineGpsCount()
{
    if (!fsReady || !fsMutex)
    {
        return 0;
    }
    uint32_t cnt = 0;
    if (xSemaphoreTake(fsMutex, pdMS_TO_TICKS(50)) == pdTRUE)
    {
        cnt = pendingCount;
        xSemaphoreGive(fsMutex);
    }
    return cnt;
}
