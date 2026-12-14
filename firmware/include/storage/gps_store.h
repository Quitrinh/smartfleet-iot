#ifndef GPS_STORE_H
#define GPS_STORE_H

#include <Arduino.h>
#include "core/app_state.h"

// ============================================================
// PERSISTENT OFFLINE GPS QUEUE ON LITTLEFS
//
// Nguyên tắc Store-and-Forward:
// 1. Mọi điểm GPS hợp lệ trong chuyến đi được ghi bền vào LittleFS.
// 2. Task mạng đọc điểm đầu hàng đợi (peek) để gửi POST /api/gps.
// 3. Chỉ khi Server xác nhận đã lưu thành công mới gọi ackOfflineGps()
//    để tiến con trỏ đọc / dọn file. Mất sóng hoặc sập nguồn không mất lộ trình.
// ============================================================

bool initGpsOfflineStore();

bool enqueueOfflineGps(const GpsPointRecord &rec);

bool peekOfflineGps(
    GpsPointRecord &outRec,
    size_t &outNextOffset
);

bool ackOfflineGps(size_t nextOffset);

uint32_t getPendingOfflineGpsCount();

#endif
