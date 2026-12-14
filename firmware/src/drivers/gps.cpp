#include <Arduino.h>
#include <TinyGPSPlus.h>
#include <math.h>

#include "drivers/gps.h"
#include "config/pins.h"
#include "config/settings.h"
#include "core/globals.h"

static TinyGPSPlus gps;
static HardwareSerial gpsSerial(1);
static portMUX_TYPE gpsMux = portMUX_INITIALIZER_UNLOCKED;

static double currentLatitude = 0.0;
static double currentLongitude = 0.0;
static double currentSpeedKmh = 0.0;
static double currentHdop = 99.9;
static double currentCourseDeg = 0.0;
static uint32_t currentSatellites = 0;
static bool currentGPSValid = false;

static const uint32_t GPS_MAX_LOCATION_AGE_MS = 5000;

static void refreshParsedState()
{
    uint32_t sats = currentSatellites;
    if (gps.satellites.isValid())
    {
        sats = (uint32_t)gps.satellites.value();
    }

    double speed = 0.0;
    if (gps.speed.isValid())
    {
        speed = gps.speed.kmph();
        if (speed < 0.0)
        {
            speed = 0.0;
        }
    }

    double hdop = 99.9;
    if (gps.hdop.isValid())
    {
        hdop = gps.hdop.hdop();
        if (hdop <= 0.0)
        {
            hdop = 99.9;
        }
    }

    double course = currentCourseDeg;
    if (gps.course.isValid())
    {
        course = gps.course.deg();
    }

    bool valid = false;
    double lat = currentLatitude;
    double lng = currentLongitude;

    if (
        gps.location.isValid() &&
        gps.location.age() <= GPS_MAX_LOCATION_AGE_MS
    )
    {
        double candLat = gps.location.lat();
        double candLng = gps.location.lng();
        if (
            candLat >= -90.0 && candLat <= 90.0 &&
            candLng >= -180.0 && candLng <= 180.0
        )
        {
            lat = candLat;
            lng = candLng;
            valid = true;
        }
    }

    portENTER_CRITICAL(&gpsMux);
    currentSatellites = sats;
    currentSpeedKmh = speed;
    currentHdop = hdop;
    currentCourseDeg = course;
    currentLatitude = lat;
    currentLongitude = lng;
    currentGPSValid = valid;

    // Đồng bộ biến toàn cục cũ cho hàm SMS legacy trong gsm.cpp
    gpsSatellites = (int)sats;
    gpsLat = lat;
    gpsLng = lng;
    gpsValid = valid;
    portEXIT_CRITICAL(&gpsMux);
}

bool initGPS()
{
    Serial.println();
    Serial.println("================================");
    Serial.println(" GPS NEO-7M");
    Serial.println("================================");

    Serial.print("RX GPIO : ");
    Serial.println(GPS_RX_PIN);
    Serial.print("TX GPIO : ");
    Serial.println(GPS_TX_PIN);
    Serial.print("Baud    : ");
    Serial.println(GPS_BAUD);

    gpsSerial.setRxBufferSize(1024);
    gpsSerial.begin(
        GPS_BAUD,
        SERIAL_8N1,
        GPS_RX_PIN,
        GPS_TX_PIN
    );

    portENTER_CRITICAL(&gpsMux);
    currentLatitude = 0.0;
    currentLongitude = 0.0;
    currentSpeedKmh = 0.0;
    currentHdop = 99.9;
    currentCourseDeg = 0.0;
    currentSatellites = 0;
    currentGPSValid = false;

    gpsValid = false;
    gpsLat = 0.0;
    gpsLng = 0.0;
    gpsSatellites = 0;
    portEXIT_CRITICAL(&gpsMux);

    Serial.println("[OK] GPS UART initialized");
    return true;
}

void pollGPSUart()
{
    int maxBytes = 256;
    while (gpsSerial.available() > 0 && maxBytes-- > 0)
    {
        const char c = (char)gpsSerial.read();
        gps.encode(c);
    }
    refreshParsedState();
}

bool readGPS(uint32_t timeoutMs)
{
    const uint32_t start = millis();

    while ((uint32_t)(millis() - start) < timeoutMs)
    {
        pollGPSUart();
        if (isGPSReadyForUpload())
        {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    return isGPSReadyForUpload();
}

bool isGPSValid()
{
    bool v;
    portENTER_CRITICAL(&gpsMux);
    v = currentGPSValid;
    portEXIT_CRITICAL(&gpsMux);
    return v;
}

double getGPSLatitude()
{
    double v;
    portENTER_CRITICAL(&gpsMux);
    v = currentLatitude;
    portEXIT_CRITICAL(&gpsMux);
    return v;
}

double getGPSLongitude()
{
    double v;
    portENTER_CRITICAL(&gpsMux);
    v = currentLongitude;
    portEXIT_CRITICAL(&gpsMux);
    return v;
}

double getGPSSpeedKmh()
{
    double v;
    portENTER_CRITICAL(&gpsMux);
    v = currentSpeedKmh;
    portEXIT_CRITICAL(&gpsMux);
    return (v < 0.0) ? 0.0 : v;
}

double getGPSHdop()
{
    double v;
    portENTER_CRITICAL(&gpsMux);
    v = currentHdop;
    portEXIT_CRITICAL(&gpsMux);
    return v;
}

double getGPSCourseDeg()
{
    double v;
    portENTER_CRITICAL(&gpsMux);
    v = currentCourseDeg;
    portEXIT_CRITICAL(&gpsMux);
    return v;
}

uint32_t getGPSSatellites()
{
    uint32_t v;
    portENTER_CRITICAL(&gpsMux);
    v = currentSatellites;
    portEXIT_CRITICAL(&gpsMux);
    return v;
}

uint32_t getGPSCharactersProcessed()
{
    return (uint32_t)gps.charsProcessed();
}

uint32_t getGPSLocationAge()
{
    if (!gps.location.isValid())
    {
        return UINT32_MAX;
    }
    return (uint32_t)gps.location.age();
}

bool isGPSReadyForUpload()
{
    if (!isGPSValid())
    {
        return false;
    }
    if (!gps.location.isValid() || gps.location.age() > GPS_MAX_LOCATION_AGE_MS)
    {
        return false;
    }

    double hdop = getGPSHdop();
    uint32_t sats = getGPSSatellites();

    // Lọc bỏ điểm chất lượng quá kém (nếu NEO-7M có báo HDOP/Satellites)
    if (sats > 0 && sats < GPS_MIN_SATELLITES)
    {
        return false;
    }
    if (hdop > 0.0 && hdop < 99.0 && hdop > GPS_MAX_HDOP)
    {
        return false;
    }

    return true;
}

double gpsDistanceMeters(
    double lat1,
    double lng1,
    double lat2,
    double lng2
)
{
    return TinyGPSPlus::distanceBetween(lat1, lng1, lat2, lng2);
}

double gpsCourseDeltaDeg(
    double course1,
    double course2
)
{
    double diff = fabs(course1 - course2);
    if (diff > 180.0)
    {
        diff = 360.0 - diff;
    }
    return diff;
}
