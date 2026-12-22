"""Generate the deterministic RGBA seed texture used by rain ripples.

The encoding follows Sebastien Lagarde's "Water drop 2b": R is inverse
normalized distance, GB is radial direction, and A is one constant random time
offset per non-overlapping circle. The result is a tileable linear data map.
"""

from __future__ import annotations

import argparse
from pathlib import Path

import numpy as np
from PIL import Image


def generate_ripple_seed(path: Path, size: int = 1024, cells: int = 16) -> None:
    rng = np.random.default_rng(0x5241494E)
    jitter = rng.uniform(-0.12, 0.12, (cells, cells, 2))
    radii = rng.uniform(0.24, 0.36, (cells, cells))
    phases = rng.uniform(0.0, 1.0, (cells, cells))

    yy, xx = np.mgrid[0:size, 0:size]
    uv = np.stack(((xx + 0.5) / size, (yy + 0.5) / size), axis=-1)
    cell_uv = uv * cells
    base = np.floor(cell_uv).astype(np.int32)
    best_distance = np.full((size, size), np.inf, dtype=np.float32)
    best_direction = np.zeros((size, size, 2), dtype=np.float32)
    best_phase = np.zeros((size, size), dtype=np.float32)

    for oy in (-1, 0, 1):
        for ox in (-1, 0, 1):
            candidate = base + np.array((ox, oy), dtype=np.int32)
            wrapped_x = np.mod(candidate[..., 0], cells)
            wrapped_y = np.mod(candidate[..., 1], cells)
            center = candidate.astype(np.float32) + 0.5 + jitter[wrapped_y, wrapped_x]
            delta = cell_uv - center
            distance = np.linalg.norm(delta, axis=-1)
            normalized = distance / radii[wrapped_y, wrapped_x]
            replace = normalized < best_distance
            best_distance = np.where(replace, normalized, best_distance)
            direction = delta / np.maximum(distance[..., None], 1.0e-6)
            best_direction = np.where(replace[..., None], direction, best_direction)
            best_phase = np.where(replace, phases[wrapped_y, wrapped_x], best_phase)

    inside = best_distance <= 1.0
    rgba = np.zeros((size, size, 4), dtype=np.uint8)
    rgba[..., 0] = np.round(
        np.clip(np.where(inside, 1.0 - best_distance, 0.0), 0.0, 1.0) * 255.0
    ).astype(np.uint8)
    rgba[..., 1:3] = np.round(
        np.clip(best_direction * 0.5 + 0.5, 0.0, 1.0) * 255.0
    ).astype(np.uint8)
    rgba[..., 3] = np.round(np.clip(best_phase, 0.0, 1.0) * 255.0).astype(np.uint8)
    path.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(rgba, "RGBA").save(path, optimize=True)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine-root", required=True, type=Path)
    args = parser.parse_args()
    generate_ripple_seed(
        args.engine_root / "EngineAssets/Textures/Weather/RainRippleSeed.png"
    )


if __name__ == "__main__":
    main()
