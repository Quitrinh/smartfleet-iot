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
#include "ai/eye_cnn_int8.h"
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

static float computeRegionMeanLuma(
    const uint8_t *rgb,
    int imgW,
    int imgH,
    int x0,
    int y0,
    int x1,
    int y1
)
{
    const int cx0 = clampInt(x0, 0, imgW - 1);
    const int cy0 = clampInt(y0, 0, imgH - 1);
    const int cx1 = clampInt(x1, cx0, imgW - 1);
    const int cy1 = clampInt(y1, cy0, imgH - 1);

    uint32_t sum = 0;
    uint32_t cnt = 0;
    for (int y = cy0; y <= cy1; y += 2)
    {
        for (int x = cx0; x <= cx1; x += 2)
        {
            sum += pixelLuma(rgb, imgW, x, y);
            cnt++;
        }
    }
    return (cnt > 0) ? ((float)sum / (float)cnt) : 80.0f;
}

static inline void setPixelBGR(
    uint8_t *rgb,
    int imgW,
    int imgH,
    int x,
    int y,
    uint8_t r,
    uint8_t g,
    uint8_t b
)
{
    if (x < 0 || x >= imgW || y < 0 || y >= imgH)
    {
        return;
    }
    const size_t idx = ((size_t)y * (size_t)imgW + (size_t)x) * 3U;
    rgb[idx + 0] = b;
    rgb[idx + 1] = g;
    rgb[idx + 2] = r;
}

static void drawRectRGB888(
    uint8_t *rgb,
    int imgW,
    int imgH,
    int x0,
    int y0,
    int x1,
    int y1,
    uint8_t r,
    uint8_t g,
    uint8_t b,
    int thickness = 2
)
{
    const int rx0 = clampInt(x0, 0, imgW - 1);
    const int ry0 = clampInt(y0, 0, imgH - 1);
    const int rx1 = clampInt(x1, rx0, imgW - 1);
    const int ry1 = clampInt(y1, ry0, imgH - 1);

    for (int t = 0; t < thickness; ++t)
    {
        for (int x = rx0; x <= rx1; ++x)
        {
            setPixelBGR(rgb, imgW, imgH, x, ry0 + t, r, g, b);
            setPixelBGR(rgb, imgW, imgH, x, ry1 - t, r, g, b);
        }
        for (int y = ry0; y <= ry1; ++y)
        {
            setPixelBGR(rgb, imgW, imgH, rx0 + t, y, r, g, b);
            setPixelBGR(rgb, imgW, imgH, rx1 - t, y, r, g, b);
        }
    }
}

static void drawCrossRGB888(
    uint8_t *rgb,
    int imgW,
    int imgH,
    int cx,
    int cy,
    uint8_t r,
    uint8_t g,
    uint8_t b
)
{
    for (int d = -2; d <= 2; ++d)
    {
        setPixelBGR(rgb, imgW, imgH, cx + d, cy, r, g, b);
        setPixelBGR(rgb, imgW, imgH, cx, cy + d, r, g, b);
    }
}

static bool publishAnnotatedOrRawFrame(
    uint8_t *rgb888Buf,
    bool rgbDecoded,
    const camera_fb_t *fb,
    long tripId,
    bool isDrowsyEvent,
    bool faceFound,
    DrowsinessLevel level,
    bool eyesClosed,
    int faceX0,
    int faceY0,
    int faceX1,
    int faceY1,
    int lex,
    int ley,
    int rex,
    int rey,
    int eyeHalfW,
    int eyeHalfH,
    int nx,
    int ny,
    int lmx,
    int lmy,
    int rmx,
    int rmy,
    double lat,
    double lng,
    float perclosPct,
    uint32_t eyeClosedMs
)
{
    if (rgbDecoded && faceFound && rgb888Buf != nullptr)
    {
        // Khung khuôn mặt: Xanh lá = tỉnh táo, Cam = nhắc nhở, Đỏ = báo động
        uint8_t fr = 34, fg = 197, fbCol = 94;
        if (level == DROWSY_LEVEL_ALARM)
        {
            fr = 239; fg = 68; fbCol = 68;
        }
        else if (level == DROWSY_LEVEL_WARN)
        {
            fr = 245; fg = 158; fbCol = 11;
        }
        drawRectRGB888(rgb888Buf, fb->width, fb->height, faceX0, faceY0, faceX1, faceY1, fr, fg, fbCol, 2);

        // Khung 2 mắt: Đỏ nếu AI nhận diện nhắm, Xanh ngọc nếu mở
        const uint8_t er = eyesClosed ? 239 : 6;
        const uint8_t eg = eyesClosed ? 68 : 182;
        const uint8_t eb = eyesClosed ? 68 : 212;
        drawRectRGB888(
            rgb888Buf, fb->width, fb->height,
            lex - eyeHalfW, ley - eyeHalfH, lex + eyeHalfW, ley + eyeHalfH,
            er, eg, eb, 1
        );
        drawRectRGB888(
            rgb888Buf, fb->width, fb->height,
            rex - eyeHalfW, rey - eyeHalfH, rex + eyeHalfW, rey + eyeHalfH,
            er, eg, eb, 1
        );

        // Chấm mốc mũi & 2 khóe miệng
        drawCrossRGB888(rgb888Buf, fb->width, fb->height, nx, ny, 250, 204, 21);
        drawCrossRGB888(rgb888Buf, fb->width, fb->height, lmx, lmy, 250, 204, 21);
        drawCrossRGB888(rgb888Buf, fb->width, fb->height, rmx, rmy, 250, 204, 21);

        uint8_t *jpgBuf = nullptr;
        size_t jpgLen = 0;
        if (fmt2jpg(rgb888Buf, RGB888_BUF_BYTES, fb->width, fb->height, PIXFORMAT_RGB888, 82, &jpgBuf, &jpgLen))
        {
            const bool ok = publishCameraFrameForUpload(
                jpgBuf, jpgLen, tripId, isDrowsyEvent, faceFound,
                lat, lng, perclosPct, eyeClosedMs
            );
            free(jpgBuf);
            return ok;
        }
    }

    return publishCameraFrameForUpload(
        fb->buf, fb->len, tripId, isDrowsyEvent, faceFound,
        lat, lng, perclosPct, eyeClosedMs
    );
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
    Serial.println(
        eyeCnnIsTrained()
            ? "[DROWSY AI] Eye classifier: TinyML INT8 CNN (trained weights active)"
            : "[DROWSY AI] Eye classifier: Iris-Sclera fallback (awaiting MRL weights)"
    );

    // Trạng thái theo dõi mắt, ngáp và PERCLOS
    float openEyeBaseline = 0.42f;
    bool baselineInitialized = false;
    bool prevEyesClosed = false;

    // Trạng thái DMS mở rộng (gục đầu Pitch & quay mặt mất tập trung Yaw)
    float baselinePitchRatio = 1.35f;
    bool pitchBaselineInit = false;

    uint8_t perclosRing[DROWSY_PERCLOS_WINDOW_FRAMES] = {0};
    size_t perclosIdx = 0;
    size_t perclosFilled = 0;

    uint32_t eyeClosedAccumMs = 0;
    uint32_t eyeOpenAccumMs = 0;
    uint8_t consecutiveOpenFrames = 0;
    uint32_t droopAccumMs = 0;
    uint8_t consecutiveUprightFrames = 0;
    uint32_t distractAccumMs = 0;
    uint32_t forwardLookAccumMs = 0;
    uint32_t yawnAccumMs = 0;
    uint32_t noFaceAccumMs = 0;

    uint32_t lastFrameTickMs = millis();
    uint32_t lastCloudEventMs = 0;
    uint32_t lastWarnBeepMs = 0;
    uint32_t lastAlarmBeepMs = 0;
    uint32_t lastDiagPrintMs = 0;
    uint32_t lastAutoLightMs = 0;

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
            droopAccumMs = 0;
            consecutiveUprightFrames = 0;
            distractAccumMs = 0;
            forwardLookAccumMs = 0;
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
        bool rgbDecoded = false;
        bool eyesClosedThisFrame = false;
        bool yawningThisFrame = false;
        bool headDroopThisFrame = false;
        bool distractedThisFrame = false;
        bool lowLightEyeGuard = false;
        float currentEyeScore = 0.0f;
        float yawRatioDiag = 0.0f;
        float pitchRatioDiag = 0.0f;
        float sceneLuma = 100.0f;
        int faceBoxX0 = 0, faceBoxY0 = 0, faceBoxX1 = 0, faceBoxY1 = 0;
        int dLex = 0, dLey = 0, dRex = 0, dRey = 0;
        int dEyeHalfW = 10, dEyeHalfH = 6;
        int dNx = 0, dNy = 0, dLmx = 0, dLmy = 0, dRmx = 0, dRmy = 0;

        // Giải mã JPEG -> RGB888 để chạy AI phát hiện mặt & mắt
        if (
            fb->width == AI_FRAME_W &&
            fb->height == AI_FRAME_H &&
            fmt2rgb888(fb->buf, fb->len, fb->format, rgb888Buf)
        )
        {
            rgbDecoded = true;
            sceneLuma = computeRegionMeanLuma(
                rgb888Buf,
                fb->width,
                fb->height,
                fb->width / 4,
                fb->height / 4,
                (3 * fb->width) / 4,
                (3 * fb->height) / 4
            );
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
                faceBoxX0 = driverFace->box[0];
                faceBoxY0 = driverFace->box[1];
                faceBoxX1 = driverFace->box[2];
                faceBoxY1 = driverFace->box[3];
                sceneLuma = computeRegionMeanLuma(
                    rgb888Buf, fb->width, fb->height,
                    faceBoxX0, faceBoxY0, faceBoxX1, faceBoxY1
                );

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
                const bool useTinyMlCnn = eyeCnnIsTrained();
                const int eyeHalfW = useTinyMlCnn
                    ? clampInt((int)(eyeDist * 0.24f), 6, 24)
                    : clampInt((int)(eyeDist * 0.22f), 5, 22);
                const int eyeHalfH = useTinyMlCnn
                    ? clampInt((int)(eyeDist * 0.16f), 4, 16)
                    : clampInt((int)(eyeDist * 0.11f), 3, 12);

                dLex = lex; dLey = ley; dRex = rex; dRey = rey;
                dEyeHalfW = eyeHalfW; dEyeHalfH = eyeHalfH;
                dNx = nx; dNy = ny; dLmx = lmx; dLmy = lmy; dRmx = rmx; dRmy = rmy;

                const float leftScore = useTinyMlCnn
                    ? eyeCnnPredictOpenProb(
                          rgb888Buf, fb->width, fb->height, lex, ley, eyeHalfW, eyeHalfH)
                    : computeSingleEyeOpenScore(
                          rgb888Buf, fb->width, fb->height, lex, ley, eyeHalfW, eyeHalfH);
                const float rightScore = useTinyMlCnn
                    ? eyeCnnPredictOpenProb(
                          rgb888Buf, fb->width, fb->height, rex, rey, eyeHalfW, eyeHalfH)
                    : computeSingleEyeOpenScore(
                          rgb888Buf, fb->width, fb->height, rex, rey, eyeHalfW, eyeHalfH);
                currentEyeScore = 0.5f * (leftScore + rightScore);

                // Hình học đầu DMS (5 điểm mốc):
                // 1) Yaw (quay mặt trái/phải nhìn điện thoại hoặc cửa sổ)
                const float eyeMidX = 0.5f * (float)(lex + rex);
                const float yawRatio = (eyeDist > 12.0f)
                    ? (fabsf((float)nx - eyeMidX) / eyeDist)
                    : 0.0f;
                yawRatioDiag = yawRatio;
                distractedThisFrame = (yawRatio > 0.30f);

                // 2) Pitch (cúi gục đầu ngủ gật) tự hiệu chuẩn theo góc đặt camera
                const float eyeMidY = 0.5f * (float)(ley + rey);
                const float mouthMidY = 0.5f * (float)(lmy + rmy);
                const float upperFace = (float)ny - eyeMidY;
                const float lowerFace = mouthMidY - (float)ny;
                const float pitchRatio = (lowerFace > 4.0f)
                    ? (upperFace / lowerFace)
                    : baselinePitchRatio;
                pitchRatioDiag = pitchRatio;

                if (!distractedThisFrame && lowerFace > 4.0f && pitchRatio < 2.2f)
                {
                    if (!pitchBaselineInit)
                    {
                        baselinePitchRatio = pitchRatio;
                        pitchBaselineInit = true;
                    }
                    else if (!prevEyesClosed && pitchRatio < baselinePitchRatio * 1.25f)
                    {
                        baselinePitchRatio = 0.985f * baselinePitchRatio + 0.015f * pitchRatio;
                    }
                    if (baselinePitchRatio < 0.90f) baselinePitchRatio = 0.90f;
                    if (baselinePitchRatio > 1.90f) baselinePitchRatio = 1.90f;
                }

                const bool headDrooping =
                    (lowerFace > 4.0f) &&
                    ((pitchRatio > baselinePitchRatio * 1.40f) || (pitchRatio > 2.45f));
                headDroopThisFrame = headDrooping;

                if (useTinyMlCnn)
                {
                    // TinyML INT8 CNN trả xác suất mắt MỞ P(OPEN) trực tiếp trong [0, 1]
                    const float cnnCloseTh = 0.42f;
                    const float cnnOpenTh = 0.55f;
                    const bool cnnBelowClose =
                        (currentEyeScore < cnnCloseTh) &&
                        (leftScore < 0.52f) &&
                        (rightScore < 0.52f);
                    const bool cnnBelowOpen = (currentEyeScore < cnnOpenTh);
                    eyesClosedThisFrame =
                        (prevEyesClosed ? cnnBelowOpen : cnnBelowClose);
                }
                else
                {
                    if (sceneLuma < 48.0f)
                    {
                        // Thiếu sáng nặng & chưa có đèn IR: khóa báo nhắm mắt để tránh báo nhầm do nhiễu hạt
                        lowLightEyeGuard = true;
                        eyesClosedThisFrame = false;
                        prevEyesClosed = false;
                    }
                    else
                    {
                        if (!baselineInitialized && currentEyeScore > 0.15f && !headDrooping && !distractedThisFrame)
                        {
                            openEyeBaseline = currentEyeScore;
                            baselineInitialized = true;
                        }

                        // Cập nhật đường cơ sở êm dịu và đối xứng chỉ khi mắt đang mở bình thường & nhìn thẳng
                        if (!headDrooping && !distractedThisFrame && !prevEyesClosed && currentEyeScore > openEyeBaseline * 0.78f)
                        {
                            openEyeBaseline = 0.96f * openEyeBaseline + 0.04f * currentEyeScore;
                        }
                        if (openEyeBaseline < 0.18f) openEyeBaseline = 0.18f;
                        if (openEyeBaseline > 0.80f) openEyeBaseline = 0.80f;

                        const float closeThreshold = openEyeBaseline * 0.68f;
                        const float openThreshold = openEyeBaseline * 0.76f;
                        const bool eyeBelowClose =
                            (currentEyeScore < closeThreshold) &&
                            (leftScore < closeThreshold * 1.12f) &&
                            (rightScore < closeThreshold * 1.12f);
                        const bool eyeBelowOpen = (currentEyeScore < openThreshold);
                        eyesClosedThisFrame =
                            (prevEyesClosed ? eyeBelowOpen : eyeBelowClose);
                    }
                }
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

            if (headDroopThisFrame)
            {
                droopAccumMs += dtMs;
                consecutiveUprightFrames = 0;
            }
            else
            {
                consecutiveUprightFrames++;
                if (consecutiveUprightFrames >= 2)
                {
                    droopAccumMs = 0;
                }
            }

            if (distractedThisFrame)
            {
                distractAccumMs += dtMs;
                forwardLookAccumMs = 0;
            }
            else
            {
                forwardLookAccumMs += dtMs;
                if (forwardLookAccumMs >= 300)
                {
                    distractAccumMs = 0;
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
            forwardLookAccumMs = 0;
            consecutiveUprightFrames = 0;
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
            if (droopAccumMs > dtMs)
            {
                droopAccumMs -= dtMs;
            }
            else
            {
                droopAccumMs = 0;
            }
            if (distractAccumMs > dtMs)
            {
                distractAccumMs -= dtMs;
            }
            else
            {
                distractAccumMs = 0;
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

        // Phân mức cảnh báo DMS (nhắm mắt, gục đầu ngủ gật, quay mặt mất tập trung, ngáp)
        DrowsinessLevel level = DROWSY_NONE;
        const char *dmsReason = "NONE";
        const bool isYawnAlert = (yawnAccumMs >= DROWSY_YAWN_WARN_MS);
        const bool canAlert = faceFound || (noFaceAccumMs < 500);
        const bool driverAlertAndFocused =
            faceFound &&
            !eyesClosedThisFrame &&
            !headDroopThisFrame &&
            !distractedThisFrame &&
            (eyeOpenAccumMs >= 400);

        if (canAlert)
        {
            if (
                !driverAlertAndFocused &&
                (
                    eyeClosedAccumMs >= DROWSY_EYE_ALARM_MS ||
                    (perclosFilled >= 25 && perclosPct >= DROWSY_PERCLOS_ALARM_PCT && eyesClosedThisFrame)
                )
            )
            {
                level = DROWSY_LEVEL_ALARM;
                dmsReason = "DROWSY_EYE";
            }
            else if (droopAccumMs >= 1800)
            {
                level = DROWSY_LEVEL_ALARM;
                dmsReason = "HEAD_DROOP";
            }
            else if (distractAccumMs >= 2800)
            {
                level = DROWSY_LEVEL_ALARM;
                dmsReason = "DISTRACTION";
            }
            else if (droopAccumMs >= 1200)
            {
                level = DROWSY_LEVEL_WARN;
                dmsReason = "HEAD_DROOP";
            }
            else if (distractAccumMs >= 1800)
            {
                level = DROWSY_LEVEL_WARN;
                dmsReason = "DISTRACTION";
            }
            else if (isYawnAlert)
            {
                level = DROWSY_LEVEL_WARN;
                dmsReason = "YAWN";
            }
            else if (
                !driverAlertAndFocused &&
                (
                    eyeClosedAccumMs >= DROWSY_EYE_WARN_MS ||
                    (perclosFilled >= 20 && perclosPct >= DROWSY_PERCLOS_WARN_PCT)
                )
            )
            {
                level = DROWSY_LEVEL_WARN;
                dmsReason = "DROWSY_EYE";
            }
        }

        const uint32_t now = millis();
        if (rgbDecoded && (uint32_t)(now - lastAutoLightMs) >= 2000)
        {
            lastAutoLightMs = now;
            adjustCameraLightingForLuma(sceneLuma);
        }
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
                if (publishAnnotatedOrRawFrame(
                        rgb888Buf, rgbDecoded, fb,
                        snap.tripId, true, faceFound, level, eyesClosedThisFrame,
                        faceBoxX0, faceBoxY0, faceBoxX1, faceBoxY1,
                        dLex, dLey, dRex, dRey, dEyeHalfW, dEyeHalfH,
                        dNx, dNy, dLmx, dLmy, dRmx, dRmy,
                        snap.latitude, snap.longitude, perclosPct, eyeClosedAccumMs))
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
            if (publishAnnotatedOrRawFrame(
                    rgb888Buf, rgbDecoded, fb,
                    snap.tripId, false, faceFound, level, eyesClosedThisFrame,
                    faceBoxX0, faceBoxY0, faceBoxX1, faceBoxY1,
                    dLex, dLey, dRex, dRey, dEyeHalfW, dEyeHalfH,
                    dNx, dNy, dLmx, dLmy, dRmx, dRmy,
                    snap.latitude, snap.longitude, perclosPct, eyeClosedAccumMs))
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
                const char *lcdWarn =
                    (strcmp(dmsReason, "DISTRACTION") == 0)
                        ? "LOOK AT ROAD!"
                        : "WAKE UP! DROWSY";
                setCabinDisplayOverride("DMS ALERT!", lcdWarn, 1500);
                Serial.printf(
                    "[DMS ALARM] LEVEL 2 (%s)! eyeMs=%lu droopMs=%lu distractMs=%lu PERCLOS=%.1f%% FPS=%.1f\n",
                    dmsReason,
                    (unsigned long)eyeClosedAccumMs,
                    (unsigned long)droopAccumMs,
                    (unsigned long)distractAccumMs,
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
                    "[DMS WARN] LEVEL 1 (%s)! eyeMs=%lu droopMs=%lu distractMs=%lu yawnMs=%lu PERCLOS=%.1f%%\n",
                    dmsReason,
                    (unsigned long)eyeClosedAccumMs,
                    (unsigned long)droopAccumMs,
                    (unsigned long)distractAccumMs,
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
            const bool useTinyMlCnn = eyeCnnIsTrained();
            Serial.printf(
                "[CORE1 AI] mode=%s face=%s eye=%s luma=%.0f lowLight=%d yaw=%.2f(dis=%lums) pitch=%.2f/%.2f(drp=%lums) eyeMs=%lu PERCLOS=%.1f%% fps=%.1f\n",
                useTinyMlCnn ? "CNN" : "HEUR",
                faceFound ? "YES" : "NO",
                eyesClosedThisFrame ? "CLOSED" : "OPEN",
                sceneLuma,
                lowLightEyeGuard ? 1 : 0,
                yawRatioDiag,
                (unsigned long)distractAccumMs,
                pitchRatioDiag,
                baselinePitchRatio,
                (unsigned long)droopAccumMs,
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
