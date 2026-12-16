#ifndef EYE_CNN_WEIGHTS_H
#define EYE_CNN_WEIGHTS_H

#include <stdint.h>

// ============================================================
// TINYML INT8 EYE-STATE CLASSIFIER WEIGHTS (24x24 GRAYSCALE -> OPEN/CLOSED)
//
// Khi bạn train xong bằng script ml/train_eye_cnn_mrl.py trên Google Colab
// (với bộ dữ liệu MRL Eye Dataset), file này sẽ được sinh tự động với
// EYE_CNN_USE_TRAINED_WEIGHTS = 1 và toàn bộ trọng số INT8 đã lượng tử hóa.
//
// Trước khi có trọng số đã train (EYE_CNN_USE_TRAINED_WEIGHTS == 0),
// firmware tự động dùng bộ Iris-Sclera Aperture đã hiệu chuẩn để không
// bao giờ chạy trọng số rỗng/ngẫu nhiên ngoài thực tế.
// ============================================================

#define EYE_CNN_USE_TRAINED_WEIGHTS 0

#define EYE_CNN_INPUT_SIZE 24
#define EYE_CNN_C1 8
#define EYE_CNN_C2 16
#define EYE_CNN_C3 24
#define EYE_CNN_NUM_CLASSES 2

// Layer 1: Conv2D(1 -> 8, 3x3)
static const float EYE_CNN_S1 = 1.0f;
static const int8_t EYE_CNN_W1[EYE_CNN_C1 * 9 * 1] = {0};
static const float EYE_CNN_B1[EYE_CNN_C1] = {0};

// Layer 2: Conv2D(8 -> 16, 3x3)
static const float EYE_CNN_S2 = 1.0f;
static const int8_t EYE_CNN_W2[EYE_CNN_C2 * 9 * EYE_CNN_C1] = {0};
static const float EYE_CNN_B2[EYE_CNN_C2] = {0};

// Layer 3: Conv2D(16 -> 24, 3x3)
static const float EYE_CNN_S3 = 1.0f;
static const int8_t EYE_CNN_W3[EYE_CNN_C3 * 9 * EYE_CNN_C2] = {0};
static const float EYE_CNN_B3[EYE_CNN_C3] = {0};

// Layer 4: Dense(24 -> 2) -> [0]=CLOSED, [1]=OPEN
static const float EYE_CNN_SD = 1.0f;
static const int8_t EYE_CNN_WD[EYE_CNN_NUM_CLASSES * EYE_CNN_C3] = {0};
static const float EYE_CNN_BD[EYE_CNN_NUM_CLASSES] = {0};

#endif
