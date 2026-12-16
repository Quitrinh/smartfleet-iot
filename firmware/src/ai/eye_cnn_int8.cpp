#include <math.h>
#include <string.h>

#include "ai/eye_cnn_int8.h"
#include "ai/eye_cnn_weights.h"

namespace
{
static inline int clampInt(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline float sampleLuma(const uint8_t *rgb, int imgW, int x, int y)
{
    const size_t idx = ((size_t)y * (size_t)imgW + (size_t)x) * 3U;
    return (0.299f * (float)rgb[idx]) +
           (0.587f * (float)rgb[idx + 1]) +
           (0.114f * (float)rgb[idx + 2]);
}

// Chạy Conv2D(3x3, pad=1) + ReLU và gộp MaxPool2D(2x2) trực tiếp vào buffer đầu ra (tiết kiệm RAM)
template <int H, int W, int IN_C, int OUT_C>
static void conv3x3ReluMaxPool2x2(
    const float *input,
    const int8_t *weights,
    float weightScale,
    const float *bias,
    float *output
)
{
    const int outH = H / 2;
    const int outW = W / 2;

    for (int oy = 0; oy < outH; ++oy)
    {
        for (int ox = 0; ox < outW; ++ox)
        {
            for (int oc = 0; oc < OUT_C; ++oc)
            {
                const int8_t *wFilter = weights + (oc * 9 * IN_C);
                float maxVal = 0.0f;

                for (int py = 0; py < 2; ++py)
                {
                    const int iyCenter = oy * 2 + py;
                    for (int px = 0; px < 2; ++px)
                    {
                        const int ixCenter = ox * 2 + px;
                        float acc = 0.0f;

                        for (int ky = -1; ky <= 1; ++ky)
                        {
                            const int iy = iyCenter + ky;
                            if (iy < 0 || iy >= H)
                            {
                                continue;
                            }
                            for (int kx = -1; kx <= 1; ++kx)
                            {
                                const int ix = ixCenter + kx;
                                if (ix < 0 || ix >= W)
                                {
                                    continue;
                                }
                                const float *inPx = input + ((iy * W + ix) * IN_C);
                                const int8_t *wK = wFilter + (((ky + 1) * 3 + (kx + 1)) * IN_C);
                                for (int ic = 0; ic < IN_C; ++ic)
                                {
                                    acc += inPx[ic] * (float)wK[ic];
                                }
                            }
                        }

                        float val = acc * weightScale + bias[oc];
                        if (val > maxVal)
                        {
                            maxVal = val;
                        }
                    }
                }

                output[(oy * outW + ox) * OUT_C + oc] = maxVal;
            }
        }
    }
}

// Buffer tĩnh dùng riêng cho taskDrowsiness trên Core 1 (~9.3 KB tổng cộng, không malloc/frame)
static float s_patch[EYE_CNN_INPUT_SIZE * EYE_CNN_INPUT_SIZE];
static float s_pool1[12 * 12 * EYE_CNN_C1];
static float s_pool2[6 * 6 * EYE_CNN_C2];
static float s_gap3[EYE_CNN_C3];
} // namespace

bool eyeCnnIsTrained()
{
    return (EYE_CNN_USE_TRAINED_WEIGHTS == 1);
}

void eyeCnnCropEye24x24(
    const uint8_t *rgb888,
    int imgW,
    int imgH,
    int cx,
    int cy,
    int halfW,
    int halfH,
    float outPatch[24 * 24]
)
{
    const int x0 = clampInt(cx - halfW, 0, imgW - 1);
    const int x1 = clampInt(cx + halfW, 0, imgW - 1);
    const int y0 = clampInt(cy - halfH, 0, imgH - 1);
    const int y1 = clampInt(cy + halfH, 0, imgH - 1);

    const float spanX = (float)clampInt(x1 - x0, 1, imgW - 1);
    const float spanY = (float)clampInt(y1 - y0, 1, imgH - 1);

    float minV = 255.0f;
    float maxV = 0.0f;

    for (int dy = 0; dy < EYE_CNN_INPUT_SIZE; ++dy)
    {
        const float srcY = (float)y0 + ((float)dy / (float)(EYE_CNN_INPUT_SIZE - 1)) * spanY;
        const int iy0 = clampInt((int)floorf(srcY), 0, imgH - 1);
        const int iy1 = clampInt(iy0 + 1, 0, imgH - 1);
        const float fy = srcY - (float)iy0;

        for (int dx = 0; dx < EYE_CNN_INPUT_SIZE; ++dx)
        {
            const float srcX = (float)x0 + ((float)dx / (float)(EYE_CNN_INPUT_SIZE - 1)) * spanX;
            const int ix0 = clampInt((int)floorf(srcX), 0, imgW - 1);
            const int ix1 = clampInt(ix0 + 1, 0, imgW - 1);
            const float fx = srcX - (float)ix0;

            const float p00 = sampleLuma(rgb888, imgW, ix0, iy0);
            const float p10 = sampleLuma(rgb888, imgW, ix1, iy0);
            const float p01 = sampleLuma(rgb888, imgW, ix0, iy1);
            const float p11 = sampleLuma(rgb888, imgW, ix1, iy1);

            const float top = p00 + fx * (p10 - p00);
            const float bot = p01 + fx * (p11 - p01);
            const float v = top + fy * (bot - top);

            outPatch[dy * EYE_CNN_INPUT_SIZE + dx] = v;
            if (v < minV) minV = v;
            if (v > maxV) maxV = v;
        }
    }

    // Chuẩn hóa min-max từng patch về [-1.0f, 1.0f] để ổn định dưới đèn ngày & IR đêm
    const float range = maxV - minV;
    if (range < 4.0f)
    {
        memset(outPatch, 0, sizeof(float) * EYE_CNN_INPUT_SIZE * EYE_CNN_INPUT_SIZE);
        return;
    }

    const float invHalfRange = 2.0f / range;
    for (int i = 0; i < EYE_CNN_INPUT_SIZE * EYE_CNN_INPUT_SIZE; ++i)
    {
        outPatch[i] = (outPatch[i] - minV) * invHalfRange - 1.0f;
    }
}

float eyeCnnPredictOpenProb(
    const uint8_t *rgb888,
    int imgW,
    int imgH,
    int cx,
    int cy,
    int halfW,
    int halfH
)
{
    if (!eyeCnnIsTrained() || rgb888 == nullptr || imgW <= 0 || imgH <= 0)
    {
        return 0.5f;
    }

    eyeCnnCropEye24x24(rgb888, imgW, imgH, cx, cy, halfW, halfH, s_patch);

    // Layer 1: 24x24x1 -> 12x12x8
    conv3x3ReluMaxPool2x2<24, 24, 1, EYE_CNN_C1>(
        s_patch,
        EYE_CNN_W1,
        EYE_CNN_S1,
        EYE_CNN_B1,
        s_pool1
    );

    // Layer 2: 12x12x8 -> 6x6x16
    conv3x3ReluMaxPool2x2<12, 12, EYE_CNN_C1, EYE_CNN_C2>(
        s_pool1,
        EYE_CNN_W2,
        EYE_CNN_S2,
        EYE_CNN_B2,
        s_pool2
    );

    // Layer 3: Conv2D(16 -> 24, 3x3) + ReLU + GlobalAvgPool trên lưới 6x6
    for (int oc = 0; oc < EYE_CNN_C3; ++oc)
    {
        const int8_t *wFilter = EYE_CNN_W3 + (oc * 9 * EYE_CNN_C2);
        float spatialSum = 0.0f;

        for (int iy = 0; iy < 6; ++iy)
        {
            for (int ix = 0; ix < 6; ++ix)
            {
                float acc = 0.0f;
                for (int ky = -1; ky <= 1; ++ky)
                {
                    const int ny = iy + ky;
                    if (ny < 0 || ny >= 6)
                    {
                        continue;
                    }
                    for (int kx = -1; kx <= 1; ++kx)
                    {
                        const int nx = ix + kx;
                        if (nx < 0 || nx >= 6)
                        {
                            continue;
                        }
                        const float *inPx = s_pool2 + ((ny * 6 + nx) * EYE_CNN_C2);
                        const int8_t *wK = wFilter + (((ky + 1) * 3 + (kx + 1)) * EYE_CNN_C2);
                        for (int ic = 0; ic < EYE_CNN_C2; ++ic)
                        {
                            acc += inPx[ic] * (float)wK[ic];
                        }
                    }
                }
                const float val = acc * EYE_CNN_S3 + EYE_CNN_B3[oc];
                if (val > 0.0f)
                {
                    spatialSum += val;
                }
            }
        }
        s_gap3[oc] = spatialSum / 36.0f;
    }

    // Layer 4: Dense(24 -> 2) -> [0]=CLOSED, [1]=OPEN
    float logits[2] = {0.0f, 0.0f};
    for (int c = 0; c < EYE_CNN_NUM_CLASSES; ++c)
    {
        const int8_t *wRow = EYE_CNN_WD + (c * EYE_CNN_C3);
        float acc = 0.0f;
        for (int ic = 0; ic < EYE_CNN_C3; ++ic)
        {
            acc += s_gap3[ic] * (float)wRow[ic];
        }
        logits[c] = acc * EYE_CNN_SD + EYE_CNN_BD[c];
    }

    const float maxLogit = (logits[0] > logits[1]) ? logits[0] : logits[1];
    const float expClosed = expf(logits[0] - maxLogit);
    const float expOpen = expf(logits[1] - maxLogit);
    const float denom = expClosed + expOpen;
    if (denom <= 0.0f)
    {
        return 0.5f;
    }
    return expOpen / denom;
}
