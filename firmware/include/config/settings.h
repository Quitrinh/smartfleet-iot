#ifndef SETTINGS_H
#define SETTINGS_H

// ============================================================
// DEVICE IDENTITY
// ============================================================

#define DEVICE_ID_DEFAULT               "TRUCK_001"

// ============================================================
// WIFI (OPTIONAL / FALLBACK)
// ============================================================

#define WIFI_SSID                       "XXXXXXXXXX"
#define WIFI_PASSWORD                   "XXXXXXXXXX"

// ============================================================
// GPS & SMART TRACKING RULES (CORE 0)
// ============================================================

// Baud mặc định của NEO-7M
#define GPS_BAUD                        9600

// Thời gian tối đa chờ GPS lấy vị trí (legacy helper)
#define GPS_FIX_TIMEOUT_MS              8000

// Chu kỳ lấy điểm chuẩn khi xe đang di chuyển và khi xe đứng yên
#define GPS_TRACKING_INTERVAL_MS        12000
#define GPS_STATIONARY_INTERVAL_MS      30000

// Luật ghi điểm thông minh: 15s HOẶC >= 50m HOẶC đổi hướng >= 25 độ
#define GPS_DISTANCE_THRESHOLD_M        50.0
#define GPS_HEADING_DELTA_DEG           25.0
#define GPS_MIN_SPEED_FOR_HEADING_KMH   5.0

// Lọc chất lượng tín hiệu GPS
#define GPS_MAX_HDOP                    5.0
#define GPS_MIN_SATELLITES              3

// Giám sát thời gian lái xe liên tục
#define GPS_MOVING_SPEED_KMH            3.0
#define MAX_CONTINUOUS_DRIVE_SEC        (4UL * 3600UL)   // 4 giờ liên tục
#define REST_RESET_DRIVE_SEC            (15UL * 60UL)    // Nghỉ 15 phút -> reset

// ============================================================
// LITTLEFS OFFLINE GPS QUEUE
// ============================================================

#define GPS_QUEUE_FILE_PATH             "/gps_queue.jsonl"
#define GPS_QUEUE_TMP_PATH              "/gps_queue.tmp"
#define GPS_QUEUE_MAX_RECORDS           2000
#define GPS_DRAIN_BATCH_SIZE            4

// ============================================================
// AUTHENTICATION & SECURITY (CORE 0)
// ============================================================

#define AUTH_PIN_MAX_LEN                8
#define AUTH_OTP_LENGTH                 6                      // OTP động luôn gồm đúng 6 số
#define AUTH_RFID_RECOVERY_INTERVAL_MS  5000UL                 // Chu kỳ kiểm tra/khôi phục đầu đọc RC522
#define AUTH_MAX_FAILED_ATTEMPTS        3
#define AUTH_LOCKOUT_DURATION_MS        (15UL * 60UL * 1000UL) // Khóa 15 phút khi sai 3 lần
#define AUTH_USE_DYNAMIC_OTP            1                      // 1: Quẹt thẻ -> cấp OTP 6 số (FCM/SMS); 0: PIN tĩnh
#define AUTH_OTP_ENTRY_TIMEOUT_MS       180000UL               // Hạn nhập OTP: 3 phút (180s)

// ============================================================
// DROWSINESS DETECTION & CAMERA CLOUD (CORE 1)
// ============================================================

// Ngưỡng thời gian nhắm mắt & ngáp
#define DROWSY_EYE_WARN_MS              1200    // Mức 1: nhắc nhở sớm (>= 1.2s)
#define DROWSY_EYE_ALARM_MS             1800    // Mức 2: báo động còi + gửi ảnh (>= 1.8s)
#define DROWSY_YAWN_WARN_MS             2200    // Ngáp kéo dài (>= 2.2s)

// Cửa sổ trượt tính PERCLOS
#define DROWSY_PERCLOS_WINDOW_FRAMES    60
#define DROWSY_PERCLOS_WARN_PCT         28.0f
#define DROWSY_PERCLOS_ALARM_PCT        42.0f

// Khoảng cách tối thiểu giữa 2 lần đẩy sự kiện buồn ngủ lên Cloud
#define DROWSY_CLOUD_COOLDOWN_MS        15000

// Chu kỳ ESP32 kiểm tra xem Admin có bấm nút "Yêu cầu chụp ảnh ngay" trên Web không
#define CAMERA_CMD_POLL_INTERVAL_MS     8000

// Chiều lắp đặt cảm biến OV3660 (đổi thành 1 nếu ảnh trên Web bị ngược đầu/ngược trái phải)
#define CAMERA_VFLIP                    0
#define CAMERA_HMIRROR                  0

// ============================================================
// LCD
// ============================================================

#define LCD_I2C_ADDRESS                 0x27
#define LCD_COLUMNS                     16
#define LCD_ROWS                        2

#endif
