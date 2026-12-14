#ifndef GPS_H
#define GPS_H

#include <Arduino.h>

// ============================================================
// INITIALIZE GPS
// ============================================================

bool initGPS();

// ============================================================
// NON-BLOCKING CONTINUOUS NMEA POLLING (DÙNG CHO TASK GPS CORE 0)
// ============================================================

void pollGPSUart();

// ============================================================
// LEGACY BLOCKING READ
// ============================================================

bool readGPS(uint32_t timeoutMs);

// ============================================================
// TELEMETRY GETTERS
// ============================================================

bool isGPSValid();
double getGPSLatitude();
double getGPSLongitude();
double getGPSSpeedKmh();
double getGPSHdop();
double getGPSCourseDeg();
uint32_t getGPSSatellites();
uint32_t getGPSCharactersProcessed();
uint32_t getGPSLocationAge();
bool isGPSReadyForUpload();

// ============================================================
// GEOMETRY HELPERS (HAVERSINE DISTANCE & HEADING DELTA)
// ============================================================

double gpsDistanceMeters(
    double lat1,
    double lng1,
    double lat2,
    double lng2
);

double gpsCourseDeltaDeg(
    double course1,
    double course2
);

#endif // GPS_H
