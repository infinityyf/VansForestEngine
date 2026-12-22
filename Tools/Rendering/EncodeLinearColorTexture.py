"""将已按 Linear RGB 解释的 LDR 作者图重新编码为 sRGB，保留线性颜色。"""
import argparse
from pathlib import Path

import numpy as np
from PIL import Image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.source.resolve() == args.output.resolve():
        parser.error('Source and output must differ')
    image = Image.open(args.source)
    if image.mode not in ('RGB', 'RGBA'):
        parser.error('Only RGB/RGBA source colors are supported')
    data = np.asarray(image).copy()
    linear = data[..., :3].astype(np.float32) / 255
    encoded = np.where(linear <= .0031308, linear * 12.92,
                       1.055 * np.power(linear, 1 / 2.4) - .055)
    data[..., :3] = np.rint(np.clip(encoded, 0, 1) * 255).astype(np.uint8)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(data).save(args.output)


if __name__ == '__main__':
    main()
