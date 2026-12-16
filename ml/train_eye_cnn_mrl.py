"""
Train TinyML INT8 Eye-State Classifier (24x24 Grayscale: OPEN vs CLOSED)
using MRL Eye Dataset and export both:
  1. eye_cnn_int8.tflite (full INT8 TFLite FlatBuffer)
  2. firmware/include/ai/eye_cnn_weights.h (C++ header with EYE_CNN_USE_TRAINED_WEIGHTS=1)

Chạy nhanh trên Google Colab (GPU miễn phí ~2-3 phút):
  !pip install -q kagglehub tensorflow pillow numpy
  import kagglehub
  path = kagglehub.dataset_download("prasadvashisht/mrl-eye-dataset") # hoặc dataset MRL Eye
  !python train_eye_cnn_mrl.py --data_dir "$path" --epochs 18
"""

import argparse
import os
from pathlib import Path
import numpy as np


def _require_ml_deps():
    try:
        import tensorflow as tf  # noqa: F401
        from PIL import Image, ImageFilter  # noqa: F401
    except ImportError as exc:
        raise SystemExit(
            f"Missing ML dependency ({exc}). Run inside Google Colab or install:\n"
            "  pip install tensorflow pillow numpy"
        )


def preprocess_patch_24x24(img_pil):
    """Resize ảnh mắt về 24x24 ảnh xám và chuẩn hóa min-max về [-1, 1] giống hệt ESP32."""
    from PIL import Image

    gray = img_pil.convert("L").resize((24, 24), Image.BILINEAR)
    arr = np.asarray(gray, dtype=np.float32)
    min_v = float(arr.min())
    max_v = float(arr.max())
    rng = max_v - min_v
    if rng < 4.0:
        return np.zeros((24, 24, 1), dtype=np.float32)
    norm = (arr - min_v) * (2.0 / rng) - 1.0
    return norm[..., np.newaxis]


def collect_eye_samples(data_dir: str, max_per_class: int = 18000):
    """Tự động đọc cấu trúc thư mục open/closed hoặc tên file chuẩn MRL Eye Dataset."""
    from PIL import Image

    root = Path(data_dir)
    if not root.exists():
        raise FileNotFoundError(f"Dataset directory not found: {data_dir}")

    closed_hints = {"closed", "closed_eyes", "sleepy", "drowsy", "0"}
    open_hints = {"open", "open_eyes", "awake", "alert", "1"}

    xs_open, xs_closed = [], []
    valid_ext = {".png", ".jpg", ".jpeg", ".bmp"}

    for path in root.rglob("*"):
        if not path.is_file() or path.suffix.lower() not in valid_ext:
            continue

        parts_lower = {p.lower() for p in path.parts}
        label = None

        if parts_lower & closed_hints:
            label = 0
        elif parts_lower & open_hints:
            label = 1
        else:
            # Quy ước tên file MRL Eye: s0001_00001_0_0_1_0_0_01.png (trường thứ 5: 0=closed, 1=open)
            tokens = path.stem.split("_")
            if len(tokens) >= 5 and tokens[4] in ("0", "1"):
                label = int(tokens[4])

        if label is None:
            continue

        if label == 0 and len(xs_closed) >= max_per_class:
            continue
        if label == 1 and len(xs_open) >= max_per_class:
            continue

        try:
            with Image.open(path) as im:
                patch = preprocess_patch_24x24(im)
        except Exception:
            continue

        if label == 0:
            xs_closed.append(patch)
        else:
            xs_open.append(patch)

    if not xs_open or not xs_closed:
        raise RuntimeError(
            "Could not find both OPEN and CLOSED samples. Ensure folders are named "
            "'open'/'closed' (or 'Open_Eyes'/'Closed_Eyes') or use standard MRL filenames."
        )

    n = min(len(xs_open), len(xs_closed))
    xs_open = xs_open[:n]
    xs_closed = xs_closed[:n]

    x = np.array(xs_closed + xs_open, dtype=np.float32)
    y = np.array([0] * n + [1] * n, dtype=np.int32)

    rng = np.random.default_rng(42)
    perm = rng.permutation(len(y))
    return x[perm], y[perm]


def augment_batch(x_batch, rng):
    """Thêm nhiễu nhẹ mô phỏng camera OV3660 ban ngày & hồng ngoại ban đêm."""
    out = x_batch.copy()
    for i in range(len(out)):
        if rng.random() < 0.5:
            out[i] = out[i, :, ::-1, :]
        if rng.random() < 0.6:
            scale = rng.uniform(0.82, 1.18)
            shift = rng.uniform(-0.12, 0.12)
            out[i] = np.clip(out[i] * scale + shift, -1.0, 1.0)
        if rng.random() < 0.4:
            noise = rng.normal(0.0, 0.06, size=out[i].shape).astype(np.float32)
            out[i] = np.clip(out[i] + noise, -1.0, 1.0)
    return out


def build_eye_cnn():
    import tensorflow as tf

    inputs = tf.keras.Input(shape=(24, 24, 1), name="eye_patch")
    x = tf.keras.layers.Conv2D(8, (3, 3), padding="same", activation="relu", name="conv1")(inputs)
    x = tf.keras.layers.MaxPooling2D((2, 2), name="pool1")(x)
    x = tf.keras.layers.Conv2D(16, (3, 3), padding="same", activation="relu", name="conv2")(x)
    x = tf.keras.layers.MaxPooling2D((2, 2), name="pool2")(x)
    x = tf.keras.layers.Conv2D(24, (3, 3), padding="same", activation="relu", name="conv3")(x)
    x = tf.keras.layers.GlobalAveragePooling2D(name="gap3")(x)
    outputs = tf.keras.layers.Dense(2, name="head")(x)
    return tf.keras.Model(inputs=inputs, outputs=outputs, name="smartfleet_eye_cnn")


def quantize_sym_int8(arr: np.ndarray):
    max_abs = float(np.max(np.abs(arr)))
    scale = max_abs / 127.0 if max_abs > 1e-8 else 1e-8
    q = np.clip(np.round(arr / scale), -127, 127).astype(np.int8)
    return q, scale


def format_c_int8(name: str, vals: np.ndarray, cols: int = 16) -> str:
    flat = [str(int(v)) for v in vals.reshape(-1)]
    lines = [f"static const int8_t {name}[{len(flat)}] = {{"]
    for i in range(0, len(flat), cols):
        lines.append("    " + ", ".join(flat[i:i + cols]) + ("," if i + cols < len(flat) else ""))
    lines.append("};")
    return "\n".join(lines)


def format_c_float(name: str, vals: np.ndarray) -> str:
    flat = [f"{float(v):.8f}f" for v in vals.reshape(-1)]
    return f"static const float {name}[{len(flat)}] = {{ " + ", ".join(flat) + " };"


def export_c_header(model, out_header_path: str):
    w1, b1 = model.get_layer("conv1").get_weights()
    w2, b2 = model.get_layer("conv2").get_weights()
    w3, b3 = model.get_layer("conv3").get_weights()
    wd, bd = model.get_layer("head").get_weights()

    # Keras Conv2D: (kh, kw, in_c, out_c) -> C++ loop order: (out_c, kh, kw, in_c)
    w1_q, s1 = quantize_sym_int8(np.transpose(w1, (3, 0, 1, 2)))
    w2_q, s2 = quantize_sym_int8(np.transpose(w2, (3, 0, 1, 2)))
    w3_q, s3 = quantize_sym_int8(np.transpose(w3, (3, 0, 1, 2)))
    # Keras Dense: (in_c, out_c) -> C++ loop order: (out_c, in_c)
    wd_q, sd = quantize_sym_int8(np.transpose(wd, (1, 0)))

    header = f"""#ifndef EYE_CNN_WEIGHTS_H
#define EYE_CNN_WEIGHTS_H

#include <stdint.h>

// Auto-generated by ml/train_eye_cnn_mrl.py (MRL Eye Dataset INT8 CNN)
#define EYE_CNN_USE_TRAINED_WEIGHTS 1

#define EYE_CNN_INPUT_SIZE 24
#define EYE_CNN_C1 8
#define EYE_CNN_C2 16
#define EYE_CNN_C3 24
#define EYE_CNN_NUM_CLASSES 2

static const float EYE_CNN_S1 = {s1:.10f}f;
{format_c_int8("EYE_CNN_W1", w1_q)}
{format_c_float("EYE_CNN_B1", b1)}

static const float EYE_CNN_S2 = {s2:.10f}f;
{format_c_int8("EYE_CNN_W2", w2_q)}
{format_c_float("EYE_CNN_B2", b2)}

static const float EYE_CNN_S3 = {s3:.10f}f;
{format_c_int8("EYE_CNN_W3", w3_q)}
{format_c_float("EYE_CNN_B3", b3)}

static const float EYE_CNN_SD = {sd:.10f}f;
{format_c_int8("EYE_CNN_WD", wd_q)}
{format_c_float("EYE_CNN_BD", bd)}

#endif
"""
    os.makedirs(os.path.dirname(os.path.abspath(out_header_path)), exist_ok=True)
    with open(out_header_path, "w", encoding="utf-8") as f:
        f.write(header)


def export_tflite_int8(model, x_calib: np.ndarray, out_tflite_path: str):
    import tensorflow as tf

    def rep_ds():
        for i in range(min(300, len(x_calib))):
            yield [x_calib[i:i + 1]]

    converter = tf.lite.TFLiteConverter.from_keras_model(model)
    converter.optimizations = [tf.lite.Optimize.DEFAULT]
    converter.representative_dataset = rep_ds
    converter.target_spec.supported_ops = [tf.lite.OpsSet.TFLITE_BUILTINS_INT8]
    converter.inference_input_type = tf.int8
    converter.inference_output_type = tf.int8
    tflite_bytes = converter.convert()
    with open(out_tflite_path, "wb") as f:
        f.write(tflite_bytes)


def main():
    parser = argparse.ArgumentParser(
        description="Train TinyML INT8 CNN for SmartFleet ESP32-S3 eye state detection"
    )
    parser.add_argument(
        "--data_dir",
        required=True,
        help="Path to MRL Eye Dataset root directory (open/closed folders or MRL png tree)",
    )
    parser.add_argument("--epochs", type=int, default=18)
    parser.add_argument("--batch_size", type=int, default=128)
    parser.add_argument(
        "--out_header",
        default="firmware/include/ai/eye_cnn_weights.h",
        help="Output C++ header path for ESP32-S3 firmware",
    )
    parser.add_argument(
        "--out_tflite",
        default="ml/eye_cnn_int8.tflite",
        help="Output INT8 .tflite file path",
    )
    args = parser.parse_args()

    _require_ml_deps()
    import tensorflow as tf

    print(f"[DATA] Loading eye patches from: {args.data_dir}")
    x, y = collect_eye_samples(args.data_dir)
    split = int(len(x) * 0.85)
    x_train, y_train = x[:split], y[:split]
    x_val, y_val = x[split:], y[split:]
    print(f"[DATA] Train={len(x_train)} Val={len(x_val)} (balanced 50/50 OPEN vs CLOSED)")

    model = build_eye_cnn()
    model.compile(
        optimizer=tf.keras.optimizers.Adam(learning_rate=1.5e-3),
        loss=tf.keras.losses.SparseCategoricalCrossentropy(from_logits=True),
        metrics=["accuracy"],
    )

    rng = np.random.default_rng(123)
    best_acc = 0.0
    best_weights = model.get_weights()

    for epoch in range(1, args.epochs + 1):
        x_aug = augment_batch(x_train, rng)
        hist = model.fit(
            x_aug,
            y_train,
            batch_size=args.batch_size,
            epochs=1,
            validation_data=(x_val, y_val),
            verbose=1,
        )
        val_acc = float(hist.history["val_accuracy"][0])
        if val_acc > best_acc:
            best_acc = val_acc
            best_weights = model.get_weights()

    model.set_weights(best_weights)
    print(f"[MODEL] Best validation accuracy: {best_acc * 100.0:.2f}%")

    export_c_header(model, args.out_header)
    print(f"[EXPORT] Wrote C++ TinyML weights header -> {args.out_header}")

    export_tflite_int8(model, x_val, args.out_tflite)
    print(f"[EXPORT] Wrote INT8 TFLite FlatBuffer -> {args.out_tflite}")


if __name__ == "__main__":
    main()
