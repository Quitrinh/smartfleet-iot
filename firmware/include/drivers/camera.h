#ifndef CAMERA_H
#define CAMERA_H

#include <Arduino.h>
#include "esp_camera.h"

// Khởi tạo OV3660
bool initCamera();

// Kiểm tra camera đã sẵn sàng
bool isCameraReady();

// Chụp một frame JPEG.
// Sau khi dùng xong phải gọi releaseCameraFrame().
camera_fb_t *captureCameraFrame();

// Chụp/trả frame ở chế độ im lặng (dùng cho luồng AI tốc độ cao trên Core 1, không spam Serial)
camera_fb_t *captureCameraFrameQuiet();
void releaseCameraFrameQuiet(camera_fb_t *frame);

// Trả framebuffer về camera driver
void releaseCameraFrame(camera_fb_t *frame);

// Tự động cân chỉnh phơi sáng & khuếch đại OV3660 theo độ sáng thực tế [0..255]
void adjustCameraLightingForLuma(float meanLuma);
int getCameraLightingTier();

#endif