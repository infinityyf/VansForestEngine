"""Generate RainLayerTexture as linear rain data.

The authoring coverage is kept separately from the packed runtime texture so
generation is deterministic. R stores a narrowed pre-motion-blurred streak
coverage. GBA stores a repeat-safe tangent-space normal derived from that
coverage. No environment, light colour, highlight, exposure, or other baked
radiance is written.
"""

from pathlib import Path

import numpy as np
from PIL import Image


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "Tools" / "Weather" / "Assets" / "RainLayerCoverage.png"
OUTPUT = ROOT / "EngineAssets" / "Textures" / "Weather" / "RainLayerTexture.png"

# Preserve the authored streak centers and lengths while removing the broad
# low-energy shoulders that expand after mip filtering and alpha composition.
COVERAGE_PROFILE_POWER = 2.2


def periodic_blur(values: np.ndarray) -> np.ndarray:
    result = values.astype(np.float32, copy=True)
    for _ in range(2):
        result = (
            result * 4.0
            + np.roll(result, 1, axis=0)
            + np.roll(result, -1, axis=0)
            + np.roll(result, 1, axis=1)
            + np.roll(result, -1, axis=1)
        ) / 8.0
    return result


def main() -> None:
    authored_coverage = np.asarray(Image.open(SOURCE).convert("L"), dtype=np.float32) / 255.0
    narrowed_coverage = np.power(
        np.clip(authored_coverage, 0.0, 1.0), COVERAGE_PROFILE_POWER
    )
    coverage_u8 = np.clip(np.rint(narrowed_coverage * 255.0), 0.0, 255.0).astype(
        np.uint8
    )
    height = periodic_blur(coverage_u8.astype(np.float32) / 255.0)

    gradient_x = (np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)) * 0.5
    gradient_y = (np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)) * 0.5
    normal = np.stack((-gradient_x * 2.0, -gradient_y * 2.0, np.ones_like(height)), axis=-1)
    normal /= np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1.0e-6)

    packed = np.empty((*coverage_u8.shape, 4), dtype=np.uint8)
    packed[..., 0] = coverage_u8
    packed[..., 1:4] = np.clip(np.rint((normal * 0.5 + 0.5) * 255.0), 0.0, 255.0).astype(np.uint8)
    Image.fromarray(packed, mode="RGBA").save(OUTPUT, optimize=True)


if __name__ == "__main__":
    main()
