"""Pack the 4x4 splash sequence as linear runtime water data.

RGB stores a tangent-space normal derived independently inside every frame.
A preserves the authored splash coverage. Re-running the tool is deterministic
because coverage remains in A; no photographed colour, highlight, environment,
or exposure is written to the runtime asset.
"""

from pathlib import Path

import numpy as np
from PIL import Image


ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "EngineAssets" / "Textures" / "Weather" / "RainSplashAtlas.png"
FRAME_COLUMNS = 4
FRAME_ROWS = 4


def clamped_blur(values: np.ndarray) -> np.ndarray:
    result = values.astype(np.float32, copy=True)
    for _ in range(2):
        padded = np.pad(result, ((1, 1), (1, 1)), mode="edge")
        result = (
            result * 4.0
            + padded[1:-1, :-2]
            + padded[1:-1, 2:]
            + padded[:-2, 1:-1]
            + padded[2:, 1:-1]
        ) / 8.0
    return result


def frame_normal(coverage: np.ndarray) -> np.ndarray:
    height = clamped_blur(coverage)
    padded = np.pad(height, ((1, 1), (1, 1)), mode="edge")
    gradient_x = (padded[1:-1, 2:] - padded[1:-1, :-2]) * 0.5
    gradient_image_y = (padded[2:, 1:-1] - padded[:-2, 1:-1]) * 0.5
    # RainSplash.frag 会翻转纹理 V，因此图像向下对应切线空间 -Y。
    normal = np.stack(
        (-gradient_x * 3.0, gradient_image_y * 3.0, np.ones_like(height)), axis=-1
    )
    return normal / np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1.0e-6)


def main() -> None:
    source = np.asarray(Image.open(OUTPUT).convert("RGBA"), dtype=np.uint8)
    height, width, _ = source.shape
    if width % FRAME_COLUMNS != 0 or height % FRAME_ROWS != 0:
        raise ValueError("Rain splash atlas dimensions must be divisible by 4x4 frames")

    coverage_u8 = source[..., 3]
    packed = np.empty_like(source)
    packed[..., 3] = coverage_u8
    frame_width = width // FRAME_COLUMNS
    frame_height = height // FRAME_ROWS
    for frame_y in range(FRAME_ROWS):
        for frame_x in range(FRAME_COLUMNS):
            y0 = frame_y * frame_height
            y1 = y0 + frame_height
            x0 = frame_x * frame_width
            x1 = x0 + frame_width
            coverage = coverage_u8[y0:y1, x0:x1].astype(np.float32) / 255.0
            normal = frame_normal(coverage)
            packed[y0:y1, x0:x1, :3] = np.clip(
                np.rint((normal * 0.5 + 0.5) * 255.0), 0.0, 255.0
            ).astype(np.uint8)

    Image.fromarray(packed, mode="RGBA").save(OUTPUT, optimize=True)


if __name__ == "__main__":
    main()
