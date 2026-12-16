#ifndef EYE_CNN_INT8_H
#define EYE_CNN_INT8_H

#include <stdint.h>

// Trả về true nếu header eye_cnn_weights.h đã chứa trọng số INT8 được train từ MRL Eye Dataset.
bool eyeCnnIsTrained();

// Cắt vùng mắt quanh (cx, cy) với bán kính (halfW, halfH), nội suy song tuyến về 24x24 ảnh xám
// và chuẩn hóa tương phản min-max về miền [-1.0f, 1.0f].
void eyeCnnCropEye24x24(
    const uint8_t *rgb888,
    int imgW,
    int imgH,
    int cx,
    int cy,
    int halfW,
    int halfH,
    float outPatch[24 * 24]
);

// Chạy mô hình TinyML INT8 CNN trên patch 24x24 và trả về xác suất mắt MỞ P(OPEN) trong [0.0f, 1.0f].
float eyeCnnPredictOpenProb(
    const uint8_t *rgb888,
    int imgW,
    int imgH,
    int cx,
    int cy,
    int halfW,
    int halfH
);

#endif
