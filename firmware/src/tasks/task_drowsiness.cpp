// ============================================================
// task_drowsiness.cpp (ĐỘC QUYỀN TRÊN CORE 1)
//
// Pipeline phát hiện tài xế buồn ngủ thời gian thực trên ESP32-S3:
// 1. Lấy frame QVGA JPEG từ OV3660 (PSRAM double-buffer).
// 2. Giải mã sang RGB888 trên PSRAM bằng img_converters.
// 3. Phát hiện khuôn mặt & 5 điểm mốc (2 mắt, mũi, 2 khóe miệng)
//    bằng mô hình esp-dl (HumanFaceDetectMSR01 + MNP01 SIMD PIE).
// 4. Đo độ mở mắt chuẩn hóa độ sáng (hoạt động cả ngày & hồng ngoại đêm)
//    với đường cơ sở tự thích nghi (Adaptive Baseline) + phát hiện ngáp.
// 5. Tính thời gian nhắm mắt liên tục & chỉ số PERCLOS:
//    - Mức 1 (Nhắc nhở): nhắm mắt >= 1.2s / ngáp >= 2.2s / PERCLOS >= 28%
//    - Mức 2 (Báo động): nhắm mắt >= 1.8s / PERCLOS >= 42% -> kích còi/LED
//      ngay tại cabin và đẩy ảnh JPEG sự kiện sang Core 0 gửi lên Azure.
// ============================================================

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_task_wdt.h>
#include <math.h>
#include <string.h>

#include "img_converters.h"

#if __has_include("human_face_detect_msr01.hpp") && __has_include("human_face_detect_mnp01.hpp")
#define HAS_ESP_DL_DETECTOR 1
#include <list>
#include <vector>
#include "human_face_detect_msr01.hpp"
#include "human_face_detect_mnp01.hpp"
#else
#define HAS_ESP_DL_DETECTOR 0
#endif

#include "tasks/task_drowsiness.h"
#include "drivers/camera.h"
#include "drivers/output.h"
#include "core/app_state.h"
#include "core/system_bits.h"
#include "config/settings.h"

static const int AI_FRAME_W = 320;
static const int AI_FRAME_H = 240;
static const size_t RGB888_BUF_BYTES = (size_t)AI_FRAME_W * AI_FRAME_H * 3;

static inline int clampInt(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline uint8_t pixelLuma(const uint8_t *rgb, int width, int x, int y)
{
    const size_t idx = ((size_t)y * (size_t)width + (size_t)x) * 3;
    const uint32_t r = rgb[idx];
    const uint32_t g = rgb[idx + 1];
    const uint32_t b = rgb[idx + 2];
    return (uint8_t)((77U * r + 150U * g + 29U * b) >> 8);
}

static inline float clamp01(float v)
{
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

// ============================================================
// ĐO ĐỘ MỞ MẮT BẰNG PHÂN TÍCH MỐNG MẮT - LÒNG TRẮNG (IRIS-SCLERA APERTURE)
//
// Khi mắt mở: vùng giữa (mống mắt/đồng tử) tối sâu hơn rõ rệt so với
// hai bên lòng trắng (flanks) và bờ mí trên/dưới, đồng thời độ cao
// vùng tối ở 1/3 giữa chiếm tỷ lệ lớn trên chiều cao ROI.
// Khi mắt nhắm: bề mặt da mí mắt đồng nhất, tương phản mống mắt biến mất.
// ============================================================

static float computeSingleEyeOpenScore(
    const uint8_t *rgb,
    int imgW,
    int imgH,
    int cx,
    int cy,
    int halfW,
    int halfH
)
{
    const int x0 = clampInt(cx - halfW, 0, imgW - 1);
    const int x1 = clampInt(cx + halfW, 0, imgW - 1);
    const int y0 = clampInt(cy - halfH, 0, imgH - 1);
    const int y1 = clampInt(cy + halfH, 0, imgH - 1);

    const int w = x1 - x0 + 1;
    const int h = y1 - y0 + 1;
    if (w < 6 || h < 4)
    {
        return 0.5f;
    }

    uint8_t minY = 255;
    uint8_t maxY = 0;

    for (int y = y0; y <= y1; y++)
    {
        for (int x = x0; x <= x1; x++)
        {
            const uint8_t luma = pixelLuma(rgb, imgW, x, y);
            if (luma < minY) minY = luma;
            if (luma > maxY) maxY = luma;
        }
    }

    const int range = (int)maxY - (int)minY;
    if (range < 8)
    {
        return 0.0f;
    }

    const int c0 = x0 + (w / 3);
    const int c1 = x0 + ((2 * w) / 3) - 1;
    const int centerCols = (c1 - c0 + 1);
    if (centerCols <= 0)
    {
        return 0.5f;
    }

    uint32_t centerSum = 0;
    uint32_t centerCnt = 0;
    uint32_t flankSum = 0;
    uint32_t flankCnt = 0;
    uint32_t borderSum = 0;
    uint32_t borderCnt = 0;

    const float darkLimit = (float)minY + 0.42f * (float)range;
    int darkCenterRows = 0;

    for (int y = y0; y <= y1; y++)
    {
        uint32_t rowCenterSum = 0;
        for (int x = x0; x <= x1; x++)
        {
            const uint8_t luma = pixelLuma(rgb, imgW, x, y);
            if (x >= c0 && x <= c1)
            {
                centerSum += luma;
                centerCnt++;
                rowCenterSum += luma;
            }
            else
            {
                flankSum += luma;
                flankCnt++;
            }

            if (y == y0 || y == y1)
            {
                borderSum += luma;
                borderCnt++;
            }
        }

        const float rowCenterMean = (float)rowCenterSum / (float)centerCols;
        if (rowCenterMean < darkLimit)
        {
            darkCenterRows++;
        }
    }

    const float centerMean = (centerCnt > 0) ? ((float)centerSum / (float)centerCnt) : 0.0f;
    const float flankMean = (flankCnt > 0) ? ((float)flankSum / (float)flankCnt) : centerMean;
    const float borderMean = (borderCnt > 0) ? ((float)borderSum / (float)borderCnt) : centerMean;

    const float irisScleraContrast = clamp01(((flankMean - centerMean) / (float)range) * 2.2f);
    const float centerDepth = clamp01(((borderMean - centerMean) / (float)range) * 1.8f);
    const float centerDarkHeight = clamp01((float)darkCenterRows / (float)h);

    return (0.45f * centerDarkHeight) + (0.35f * irisScleraContrast) + (0.20f * centerDepth);
}

// ============================================================
// ĐO MỨC ĐỘ HÁ MIỆNG (NGÁP KÉO DÀI)
// ============================================================

static float computeMouthYawnRatio(
    const uint8_t *rgb,
    int imgW,
    int imgH,
    int lmx,
    int lmy,
    int rmx,
    int rmy
)
{
    const float mouthW = hypotf((float)(rmx - lmx), (float)(rmy - lmy));
    if (mouthW < 10.0f)
    {
        return 0.0f;
    }

    const int cx = (lmx + rmx) / 2;
    const int cy = (lmy + rmy) / 2;
    const int halfW = clampInt((int)(mouthW * 0.25f), 4, 30);
    const int halfH = clampInt((int)(mouthW * 0.42f), 5, 36);

    const int x0 = clampInt(cx - halfW, 0, imgW - 1);
    const int x1 = clampInt(cx + halfW, 0, imgW - 1);
    const int y0 = clampInt(cy - halfH, 0, imgH - 1);
    const int y1 = clampInt(cy + halfH, 0, imgH - 1);

    const int w = x1 - x0 + 1;
    const int h = y1 - y0 + 1;
    if (w < 4 || h < 6)
    {
        return 0.0f;
    }

    uint32_t sumY = 0;
    uint32_t cnt = 0;
    for (int y = y0; y <= y1; y++)
    {
        for (int x = x0; x <= x1; x++)
        {
            sumY += pixelLuma(rgb, imgW, x, y);
            cnt++;
        }
    }

    const float meanY = (cnt > 0) ? ((float)sumY / (float)cnt) : 64.0f;
    const float cavityThresh = meanY * 0.62f;

    int darkCavityRows = 0;
    for (int y = y0; y <= y1; y++)
    {
        int darkCols = 0;
        for (int x = x0; x <= x1; x++)
        {
            if ((float)pixelLuma(rgb, imgW, x, y) < cavityThresh)
            {
                darkCols++;
            }
        }
        if (darkCols * 100 >= w * 35)
        {
            darkCavityRows++;
        }
    }

    return (float)darkCavityRows / mouthW;
}

// ============================================================
// TASK DROWSINESS ON CORE 1
// ============================================================

void taskDrowsiness(void *pv)
{
    Serial.print("[TASK DROWSINESS] Started exclusively on Core ");
    Serial.println(xPortGetCoreID());

    esp_task_wdt_add(NULL);

    if (!isCameraReady())
    {
        Serial.println("[DROWSY] Camera offline -> task entering standby");
        while (1)
        {
            esp_task_wdt_reset();
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    // Cấp phát buffer RGB888 320x240x3 cố định trên PSRAM (không cấp phát lặp lại)
    uint8_t *rgb888Buf = nullptr;
    if (psramFound())
    {
        rgb888Buf = (uint8_t *)heap_caps_malloc(
            RGB888_BUF_BYTES,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
        );
    }

    if (rgb888Buf == nullptr)
    {
        Serial.println("[DROWSY ERROR] Cannot allocate RGB888 buffer in PSRAM!");
        while (1)
        {
            esp_task_wdt_reset();
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

#if HAS_ESP_DL_DETECTOR
    HumanFaceDetectMSR01 stage1Detector(0.1F, 0.5F, 10, 0.2F);
    HumanFaceDetectMNP01 stage2Detector(0.5F, 0.3F, 5);
    Serial.println("[DROWSY AI] esp-dl MSR01 + MNP01 5-landmark model initialized");
#else
    Serial.println("[DROWSY AI] Fallback luminance analyzer initialized");
#endif

    // Trạng thái theo dõi mắt, ngáp và PERCLOS
    float openEyeBaseline = 0.42f;
    bool baselineInitialized = false;
    bool prevEyesClosed = false;

    uint8_t perclosRing[DROWSY_PERCLOS_WINDOW_FRAMES] = {0};
    size_t perclosIdx = 0;
    size_t perclosFilled = 0;

    uint32_t eyeClosedAccumMs = 0;
    uint32_t eyeOpenAccumMs = 0;
    uint8_t consecutiveOpenFrames = 0;
    uint32_t yawnAccumMs = 0;
    uint32_t noFaceAccumMs = 0;

    uint32_t lastFrameTickMs = millis();
    uint32_t lastCloudEventMs = 0;
    uint32_t lastWarnBeepMs = 0;
    uint32_t lastAlarmBeepMs = 0;
    uint32_t lastDiagPrintMs = 0;

    float smoothedFps = 0.0f;

    while (1)
    {
        esp_task_wdt_reset();

        SharedAppState snap = getAppStateSnapshot();

        // Khi chưa bắt đầu chuyến đi -> tiết kiệm CPU, nghỉ 250 ms/lần
        if (!snap.tripActive || snap.tripId <= 0)
        {
            eyeClosedAccumMs = 0;
            eyeOpenAccumMs = 0;
            prevEyesClosed = false;
            yawnAccumMs = 0;
            noFaceAccumMs = 0;
            perclosFilled = 0;
            perclosIdx = 0;
            updateSharedDrowsyState(false, DROWSY_NONE, 0.0f, 0, false, 0.0f);
            lastFrameTickMs = millis();
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }

        const uint32_t frameStartMs = millis();
        uint32_t dtMs = frameStartMs - lastFrameTickMs;
        if (dtMs > 600)
        {
            dtMs = 200;
        }
        lastFrameTickMs = frameStartMs;

        camera_fb_t *fb = captureCameraFrameQuiet();
        if (fb == nullptr)
        {
            vTaskDelay(pdMS_TO_TICKS(80));
            continue;
        }

        bool faceFound = false;
        bool eyesClosedThisFrame = false;
        bool yawningThisFrame = false;
        float currentEyeScore = 0.0f;

        // Giải mã JPEG -> RGB888 để chạy AI phát hiện mặt & mắt
        if (
            fb->width == AI_FRAME_W &&
            fb->height == AI_FRAME_H &&
            fmt2rgb888(fb->buf, fb->len, fb->format, rgb888Buf)
        )
        {
#if HAS_ESP_DL_DETECTOR
            std::list<dl::detect::result_t> &candidates =
                stage1Detector.infer(
                    rgb888Buf,
                    {(int)fb->height, (int)fb->width, 3}
                );

            std::list<dl::detect::result_t> &results =
                stage2Detector.infer(
                    rgb888Buf,
                    {(int)fb->height, (int)fb->width, 3},
                    candidates
                );

            // Chọn khuôn mặt lớn nhất (tài xế ngồi gần camera nhất)
            const dl::detect::result_t *driverFace = nullptr;
            int bestArea = 0;

            for (std::list<dl::detect::result_t>::iterator it = results.begin();
                 it != results.end();
                 ++it)
            {
                if (it->box.size() >= 4 && it->keypoint.size() >= 10)
                {
                    int w = it->box[2] - it->box[0];
                    int h = it->box[3] - it->box[1];
                    int area = w * h;
                    if (area > bestArea)
                    {
                        bestArea = area;
                        driverFace = &(*it);
                    }
                }
            }

            if (driverFace != nullptr)
            {
                faceFound = true;

                // Thứ tự chuẩn 5 điểm mốc của esp-dl MNP01:
                // [0,1]: mắt trái | [2,3]: miệng trái | [4,5]: mũi | [6,7]: mắt phải | [8,9]: miệng phải
                const int lex = driverFace->keypoint[0];
                const int ley = driverFace->keypoint[1];
                const int lmx = driverFace->keypoint[2];
                const int lmy = driverFace->keypoint[3];
                const int nx  = driverFace->keypoint[4];
                const int ny  = driverFace->keypoint[5];
                const int rex = driverFace->keypoint[6];
                const int rey = driverFace->keypoint[7];
                const int rmx = driverFace->keypoint[8];
                const int rmy = driverFace->keypoint[9];

                const float eyeDist = hypotf((float)(rex - lex), (float)(rey - ley));
                const int eyeHalfW = clampInt((int)(eyeDist * 0.22f), 5, 22);
                const int eyeHalfH = clampInt((int)(eyeDist * 0.11f), 3, 12);

                const float leftScore = computeSingleEyeOpenScore(
                    rgb888Buf, fb->width, fb->height, lex, ley, eyeHalfW, eyeHalfH
                );
                const float rightScore = computeSingleEyeOpenScore(
                    rgb888Buf, fb->width, fb->height, rex, rey, eyeHalfW, eyeHalfH
                );
                currentEyeScore = 0.5f * (leftScore + rightScore);

                // Kiểm tra cúi gục đầu bất thường dựa trên tỉ lệ hình học mũi - mắt - miệng
                const float eyeMidY = 0.5f * (float)(ley + rey);
                const float mouthMidY = 0.5f * (float)(lmy + rmy);
                const float upperFace = (float)ny - eyeMidY;
                const float lowerFace = mouthMidY - (float)ny;
                const bool headDrooping =
                    (lowerFace > 2.0f) && ((upperFace / lowerFace) > 1.55f);
                (void)nx;

                if (!baselineInitialized && currentEyeScore > 0.22f && !headDrooping)
                {
                    openEyeBaseline = currentEyeScore;
                    baselineInitialized = true;
                }

                // Đường cơ sở chỉ tăng nhanh khi mở mắt rộng, tránh tụt xuống khi đang nhắm mắt
                if (!headDrooping && currentEyeScore > openEyeBaseline)
                {
                    openEyeBaseline = 0.90f * openEyeBaseline + 0.10f * currentEyeScore;
                }
                else if (!headDrooping && currentEyeScore > openEyeBaseline * 0.88f)
                {
                    openEyeBaseline = 0.99f * openEyeBaseline + 0.01f * currentEyeScore;
                }
                if (openEyeBaseline < 0.24f) openEyeBaseline = 0.24f;
                if (openEyeBaseline > 0.85f) openEyeBaseline = 0.85f;

                const float closeThreshold = openEyeBaseline * 0.76f;
                const float openThreshold = openEyeBaseline * 0.82f;
                eyesClosedThisFrame =
                    headDrooping ||
                    (prevEyesClosed
                         ? (currentEyeScore < openThreshold)
                         : (currentEyeScore < closeThreshold));
                prevEyesClosed = eyesClosedThisFrame;

                // Phát hiện ngáp kéo dài
                const float yawnRatio = computeMouthYawnRatio(
                    rgb888Buf, fb->width, fb->height, lmx, lmy, rmx, rmy
                );
                yawningThisFrame = (yawnRatio > 0.36f);
            }
#endif
        }

        // Cập nhật bộ tích lũy thời gian nhắm mắt, ngáp và cửa sổ PERCLOS
        if (faceFound)
        {
            noFaceAccumMs = 0;
            perclosRing[perclosIdx] = eyesClosedThisFrame ? 1 : 0;
            perclosIdx = (perclosIdx + 1) % DROWSY_PERCLOS_WINDOW_FRAMES;
            if (perclosFilled < DROWSY_PERCLOS_WINDOW_FRAMES)
            {
                perclosFilled++;
            }

            if (eyesClosedThisFrame)
            {
                eyeClosedAccumMs += dtMs;
                eyeOpenAccumMs = 0;
                consecutiveOpenFrames = 0;
            }
            else
            {
                eyeOpenAccumMs += dtMs;
                consecutiveOpenFrames++;
                if (consecutiveOpenFrames >= 2)
                {
                    eyeClosedAccumMs = 0;
                }
                if (eyeOpenAccumMs >= 1200)
                {
                    perclosFilled = 0;
                    perclosIdx = 0;
                    memset(perclosRing, 0, sizeof(perclosRing));
                }
            }

            if (yawningThisFrame)
            {
                yawnAccumMs += dtMs;
            }
            else if (yawnAccumMs > dtMs)
            {
                yawnAccumMs -= dtMs;
            }
            else
            {
                yawnAccumMs = 0;
            }
        }
        else
        {
            noFaceAccumMs += dtMs;
            eyeOpenAccumMs = 0;
            prevEyesClosed = false;
            // Mất mặt tạm thời: giảm từ từ để tránh báo giả khi tài xế liếc gương chiếu hậu
            if (eyeClosedAccumMs > dtMs)
            {
                eyeClosedAccumMs -= dtMs;
            }
            else
            {
                eyeClosedAccumMs = 0;
            }
            yawnAccumMs = 0;

            if (noFaceAccumMs >= 3000)
            {
                perclosFilled = 0;
                perclosIdx = 0;
                memset(perclosRing, 0, sizeof(perclosRing));
            }
            else if (noFaceAccumMs >= 1000)
            {
                perclosRing[perclosIdx] = 0;
                perclosIdx = (perclosIdx + 1) % DROWSY_PERCLOS_WINDOW_FRAMES;
            }
        }

        float perclosPct = 0.0f;
        if (perclosFilled >= 10)
        {
            uint32_t closedSum = 0;
            for (size_t i = 0; i < perclosFilled; i++)
            {
                closedSum += perclosRing[i];
            }
            perclosPct = (100.0f * (float)closedSum) / (float)perclosFilled;
        }

        // Phân mức cảnh báo buồn ngủ
        DrowsinessLevel level = DROWSY_NONE;
        const bool isYawnAlert = (yawnAccumMs >= DROWSY_YAWN_WARN_MS);
        const bool canAlert = faceFound || (noFaceAccumMs < 500);
        const bool driverAwakeNow = faceFound && !eyesClosedThisFrame && (eyeOpenAccumMs >= 400);

        if (canAlert)
        {
            if (
                !driverAwakeNow &&
                (
                    eyeClosedAccumMs >= DROWSY_EYE_ALARM_MS ||
                    (perclosFilled >= 25 && perclosPct >= DROWSY_PERCLOS_ALARM_PCT && eyesClosedThisFrame)
                )
            )
            {
                level = DROWSY_LEVEL_ALARM;
            }
            else if (
                isYawnAlert ||
                (
                    !driverAwakeNow &&
                    (
                        eyeClosedAccumMs >= DROWSY_EYE_WARN_MS ||
                        (perclosFilled >= 20 && perclosPct >= DROWSY_PERCLOS_WARN_PCT)
                    )
                )
            )
            {
                level = DROWSY_LEVEL_WARN;
            }
        }

        const uint32_t now = millis();
        const uint32_t procMs = now - frameStartMs;
        if (procMs > 0)
        {
            float instFps = 1000.0f / (float)procMs;
            smoothedFps = (smoothedFps == 0.0f)
                              ? instFps
                              : (0.85f * smoothedFps + 0.15f * instFps);
        }

        updateSharedDrowsyState(
            faceFound,
            level,
            perclosPct,
            eyeClosedAccumMs,
            isYawnAlert,
            smoothedFps
        );

        // ========================================================
        // PHẢN ỨNG TỨC THÌ TẠI CABIN & ĐẨY ẢNH SỰ KIỆN LÊN CLOUD
        // ========================================================
        if (level == DROWSY_LEVEL_ALARM)
        {
            if (systemEvents)
            {
                xEventGroupSetBits(systemEvents, BIT_DROWSY_ALARM_ACTIVE);
            }

            // Gửi ảnh sự kiện buồn ngủ lên Azure (có cooldown để không nghẽn băng thông 4G)
            if (
                lastCloudEventMs == 0 ||
                (uint32_t)(now - lastCloudEventMs) >= DROWSY_CLOUD_COOLDOWN_MS
            )
            {
                if (publishCameraFrameForUpload(
                        fb->buf,
                        fb->len,
                        snap.tripId,
                        true,
                        faceFound,
                        snap.latitude,
                        snap.longitude,
                        perclosPct,
                        eyeClosedAccumMs))
                {
                    lastCloudEventMs = now;
                }
            }
        }
        else
        {
            if (systemEvents)
            {
                xEventGroupClearBits(systemEvents, BIT_DROWSY_ALARM_ACTIVE);
            }
        }

        // Nếu Admin trên Web vừa bấm "Yêu cầu chụp ảnh tài xế ngay" -> chụp ngay 1 tấm sắc nét gửi lên
        if (
            systemEvents &&
            (xEventGroupGetBits(systemEvents) & BIT_ADMIN_CAPTURE_REQ)
        )
        {
            xEventGroupClearBits(systemEvents, BIT_ADMIN_CAPTURE_REQ);
            if (publishCameraFrameForUpload(
                    fb->buf,
                    fb->len,
                    snap.tripId,
                    false,
                    faceFound,
                    snap.latitude,
                    snap.longitude,
                    perclosPct,
                    eyeClosedAccumMs))
            {
                Serial.println("[CORE1 AI] Captured on-demand snapshot for Admin");
            }
        }

        // Trả framebuffer ngay trước khi phát còi/LED để OV3660 không bị kẹt frame
        releaseCameraFrameQuiet(fb);
        fb = nullptr;

        if (level == DROWSY_LEVEL_ALARM)
        {
            if ((uint32_t)(now - lastAlarmBeepMs) >= 1000)
            {
                lastAlarmBeepMs = now;
                Serial.printf(
                    "[DROWSY ALARM] LEVEL 2! eyeClosed=%lums PERCLOS=%.1f%% FPS=%.1f\n",
                    (unsigned long)eyeClosedAccumMs,
                    perclosPct,
                    smoothedFps
                );
                outputDrowsyAlarmPulse();
            }
        }
        else if (level == DROWSY_LEVEL_WARN)
        {
            if ((uint32_t)(now - lastWarnBeepMs) >= 2000)
            {
                lastWarnBeepMs = now;
                Serial.printf(
                    "[DROWSY WARN] LEVEL 1! eyeClosed=%lums yawn=%lums PERCLOS=%.1f%%\n",
                    (unsigned long)eyeClosedAccumMs,
                    (unsigned long)yawnAccumMs,
                    perclosPct
                );
                outputDrowsyWarnPulse();
            }
        }

        // Log chẩn đoán gọn mỗi 2 giây
        if ((uint32_t)(now - lastDiagPrintMs) >= 2000)
        {
            lastDiagPrintMs = now;
            Serial.printf(
                "[CORE1 AI] face=%s eye=%s score=%.2f/%.2f (th=%.2f) eyeMs=%lu PERCLOS=%.1f%% fps=%.1f\n",
                faceFound ? "YES" : "NO",
                eyesClosedThisFrame ? "CLOSED" : "OPEN",
                currentEyeScore,
                openEyeBaseline,
                openEyeBaseline * 0.76f,
                (unsigned long)eyeClosedAccumMs,
                perclosPct,
                smoothedFps
            );
        }

        // Nhường nhịp ngắn để Task Watchdog trên Core 1 luôn khỏe mạnh
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

bool createTaskDrowsiness()
{
    BaseType_t result = xTaskCreatePinnedToCore(
        taskDrowsiness,
        "taskDrowsy",
        16384,  // Stack 16 KB cho esp-dl inference trên Core 1
        NULL,
        2,
        NULL,
        1       // GHIM ĐỘC QUYỀN LÊN CORE 1
    );

    if (result != pdPASS)
    {
        Serial.println("[ERROR] Cannot create taskDrowsiness on Core 1");
        return false;
    }

    Serial.println("[OK] taskDrowsiness pinned exclusively to Core 1");
    return true;
}
