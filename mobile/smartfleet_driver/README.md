# SmartFleet Driver App (Flutter)

Ứng dụng di động dành cho tài xế trong hệ thống **SmartFleet IoT**:
- Đăng nhập bằng Email / Mã tài xế (`DRV_001`) / SĐT và quên mật khẩu.
- Nhận mã **OTP 6 số** (đồng bộ qua **Firebase FCM** & API live `/api/me/otp/active`) kèm đồng hồ đếm ngược 3 phút.
- Xem danh sách chuyến đi hôm nay & các điểm giao hàng (`Đã đến` / `Đã giao`).
- Xem bản đồ lộ trình OpenStreetMap (`flutter_map`) và nút mở chỉ đường bằng **Google Maps**.
- Xem lịch sử chuyến đi và đồng bộ FCM Token lên Azure.

## Cách cài Firebase & chạy App Android

1. Vào **Firebase Console → Project `smartfleet-iot` → Project settings → `+ Add app` → Android**.
2. Nhập Android package name: `com.smartfleet.driver` → tải file **`google-services.json`**.
3. Chép file đó vào:
   ```
   mobile/smartfleet_driver/android/app/google-services.json
   ```
4. Cài thư viện & chạy trên máy thật / máy ảo Android:
   ```bash
   cd mobile/smartfleet_driver
   flutter pub get
   flutter run
   ```
5. Xuất file APK để cài lên điện thoại tài xế:
   ```bash
   flutter build apk --release
   ```
