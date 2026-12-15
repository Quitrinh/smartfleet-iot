#ifndef SYSTEM_BITS_H
#define SYSTEM_BITS_H

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

// ============================================================
// SYSTEM EVENT BITS (DÙNG CHUNG GIỮA CÁC TASK CORE 0 & CORE 1)
// ============================================================

// Yêu cầu GPS lấy tọa độ ngay
#define BIT_NEED_GPS            (1 << 0)

// GPS đang có fix hợp lệ
#define BIT_GPS_READY           (1 << 1)

// Yêu cầu task mạng xử lý ngay
#define BIT_NEED_SIM            (1 << 2)

// Chuyến đi đang hoạt động (Trip IN_PROGRESS)
#define BIT_TRIP_ACTIVE         (1 << 3)

// Giữ tương thích tên cũ
#define BIT_TRACKING_MODE       BIT_TRIP_ACTIVE

// Mạng 4G đã sẵn sàng
#define BIT_NET_READY           (1 << 4)
#define BIT_WIFI_READY          BIT_NET_READY

// Camera OV3660 đã sẵn sàng
#define BIT_CAMERA_READY        (1 << 5)

// Có ảnh sự kiện buồn ngủ mức 2 cần gửi gấp lên Azure
#define BIT_DROWSY_UPLOAD_REQ   (1 << 6)

// Có ảnh live định kỳ cần gửi lên Azure
#define BIT_LIVE_CAM_UPLOAD_REQ (1 << 7)

// Đang có báo động buồn ngủ tại cabin
#define BIT_DROWSY_ALARM_ACTIVE (1 << 8)

// Admin trên Web vừa bấm nút "Yêu cầu chụp ảnh tài xế ngay" (Core 0 -> Core 1)
#define BIT_ADMIN_CAPTURE_REQ   (1 << 9)

// ============================================================
// GLOBAL EVENT GROUP
// ============================================================

extern EventGroupHandle_t systemEvents;

bool initSystemEvents();

#endif
