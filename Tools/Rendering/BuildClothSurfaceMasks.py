"""从作者粗糙度/金属分类图生成 Cloth 的局部 Sheen 与粗糙度贴图。

这是离线资产制作工具，不扩展运行时 schema。粗糙度只用作已确认织物材质
内部的光泽分类代理，不能用来自动判定任意模型的面料类型。
"""
import argparse
from pathlib import Path

import numpy as np
from PIL import Image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--roughness', type=Path, required=True)
    parser.add_argument('--metal', type=Path)
    parser.add_argument('--sheen-mask', type=Path, required=True)
    parser.add_argument('--surface-roughness', type=Path, required=True)
    parser.add_argument('--hardware-roughness-factor', type=float, required=True)
    parser.add_argument('--fabric-low', type=float, default=.65)
    parser.add_argument('--fabric-high', type=float, default=.85)
    parser.add_argument('--mask-size', type=int, default=2048)
    args = parser.parse_args()
    if not 0 <= args.fabric_low < args.fabric_high <= 1:
        parser.error('Fabric thresholds must satisfy 0 <= low < high <= 1')
    if not 0 < args.hardware_roughness_factor <= 1 or args.mask_size < 1:
        parser.error('Invalid roughness factor or mask size')
    source = Image.open(args.roughness).convert('RGB')
    roughness = np.asarray(source.getchannel('R'), dtype=np.float32) / 255
    metal = np.zeros_like(roughness)
    if args.metal:
        image = Image.open(args.metal).convert('RGB')
        if image.size != source.size:
            parser.error('Metal classification and roughness must have identical dimensions')
        metal = np.asarray(image.getchannel('R'), dtype=np.float32) / 255
    fabric = np.clip((roughness - args.fabric_low) /
                     (args.fabric_high - args.fabric_low), 0, 1)
    fabric = fabric * fabric * (3 - 2 * fabric) * (1 - metal)
    # 无纤维绒光区域保留原粗糙度乘数；织物区域使用原作者粗糙度。
    surface = roughness * (args.hardware_roughness_factor +
                          (1 - args.hardware_roughness_factor) * fabric)
    mask = Image.fromarray(np.rint(fabric * 255).astype(np.uint8))
    mask.thumbnail((args.mask_size, args.mask_size), Image.Resampling.LANCZOS)
    for path in (args.sheen_mask, args.surface_roughness):
        path.parent.mkdir(parents=True, exist_ok=True)
    mask.save(args.sheen_mask)
    Image.fromarray(np.rint(surface * 255).astype(np.uint8)).save(args.surface_roughness)


if __name__ == '__main__':
    main()
