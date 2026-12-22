"""离线生成共享 BRDF 积分纹理。需要 NumPy 和 Pillow。

R、G 是单次散射 GGX split-sum 的 Schlick Fresnel 系数，运行时使用
F0 * R + G。保留原 LUT 的 IBL 遮蔽模型（Schlick-GGX，k = roughness² / 2）。
按实际纹理采样坐标积分：U = N·V，V = 1 - 感知粗糙度，样本位于 texel 中心。
"""

import argparse
from pathlib import Path

import numpy as np
from PIL import Image


SIZE = 400
SAMPLE_COUNT = 16384
GRAZING_SAMPLE_COUNT = 262144
GRAZING_TEXELS = SIZE // 20


def ggx_samples(count):
    indices = np.arange(count, dtype=np.uint32)
    radial = np.zeros(count, dtype=np.float64)
    for bit in range(count.bit_length() - 1):
        radial += ((indices >> bit) & 1) * 2.0 ** (-bit - 1)
    # Hammersley 序列取分层区间中点，避开极点。
    radial += 0.5 / count
    azimuth_cosine = np.cos(2.0 * np.pi * (indices + 0.5) / count)
    return radial, azimuth_cosine


def integrate_row(no_v, roughness, radial, azimuth_cosine):
    alpha = roughness * roughness
    alpha_squared = alpha * alpha
    no_h = np.sqrt((1.0 - radial) / (1.0 + (alpha_squared - 1.0) * radial))
    half_x = np.sqrt(np.maximum(0.0, 1.0 - no_h * no_h)) * azimuth_cosine
    vo_h = np.clip(np.sqrt(1.0 - no_v * no_v) * half_x + no_v * no_h, 0.0, 1.0)
    no_l = np.maximum(2.0 * vo_h * no_h - no_v, 0.0)

    # GGX 法线重要性采样抵消 D 项及其 PDF，剩余 G * V·H / (N·V * N·H)。
    k = alpha * 0.5
    visibility = no_l * vo_h / ((no_l * (1.0 - k) + k) * (no_v * (1.0 - k) + k) * no_h)
    fresnel = (1.0 - vo_h) ** 5
    scale = np.mean(visibility * (1.0 - fresnel), axis=1)
    bias = np.mean(visibility * fresnel, axis=1)
    return np.stack((scale, bias), axis=-1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    regular_samples = ggx_samples(SAMPLE_COUNT)
    grazing_samples = ggx_samples(GRAZING_SAMPLE_COUNT)
    centers = (np.arange(SIZE, dtype=np.float64) + 0.5) / SIZE
    no_v = centers[:, None]
    pixels = np.zeros((SIZE, SIZE, 3), dtype=np.uint8)
    for row, roughness in enumerate(1.0 - centers):
        # 掠射角处少量高权重样本收敛较慢，积分预算单独提高到量化误差以下。
        grazing = integrate_row(no_v[:GRAZING_TEXELS], roughness, *grazing_samples)
        regular = integrate_row(no_v[GRAZING_TEXELS:], roughness, *regular_samples)
        coeffs = np.concatenate((grazing, regular))
        pixels[row, :, :2] = np.rint(np.clip(coeffs, 0.0, 1.0) * 255.0).astype(np.uint8)

    Image.fromarray(pixels).save(args.output, format="PNG")


if __name__ == "__main__":
    main()
