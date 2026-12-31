"""用两份原始 Pixor CC0 ZIP 对照稀疏砖与稠密采样。仅为离线实验，不是运行时格式。

Python 3.14+, numpy, openvdb 13。脚本不联网，不运行素材内脚本，仅解包指定 VDB。
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from compression import zstd
from hashlib import sha256
import json
from pathlib import Path
from struct import Struct
from tempfile import TemporaryDirectory
from zipfile import ZipFile
import zlib

import numpy as np
import openvdb


SOURCES = {
    'smoke-puff-vdb': (30, 'c26fc7ec5f249a66fb258a1d5feefbecea34b2cc3b4aeef33fd418565c8a3d31'),
    'campfire-flames-vdb': (24, '2a4c58d196ba25871ec560e46b9959f83a972bd4d0608db1a1a8d2ba78744dcd'),
}
SIDE = 64
PROXY = 16
EMPTY = 0xffffffff
CHANNELS = ['density', 'temperature', 'flame']
HEADER = Struct('<8s6I5f')
REGION = Struct('<QIIII')


def check(ok, message):
    if not ok:
        raise ValueError(message)


def load_source(path, name):
    count, digest = SOURCES[name]
    check(sha256(path.read_bytes()).hexdigest() == digest, f'{name} source hash mismatch')
    frames = []
    scale = None
    with TemporaryDirectory() as temp, ZipFile(path) as archive:
        for index in range(1, count + 1):
            filename = f'{name}_{index:04}.vdb'
            local = Path(temp) / filename
            local.write_bytes(archive.read(f'pixor-library-{name}/simulation/vdb/{filename}'))
            grids, _ = openvdb.readAll(str(local))
            check(sorted(g.name for g in grids) == sorted(CHANNELS), filename)
            field = np.zeros((SIDE, SIDE, SIDE, 3), np.float32)
            for grid in grids:
                check(grid.background == 0 and grid.transform.isLinear, filename)
                scale = scale or grid.transform.voxelSize()[0]
                for axis in [(0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 1)]:
                    check(np.allclose(grid.transform.indexToWorld(axis), np.array(axis) * scale), filename)
                if grid.activeVoxelCount():
                    lo, hi = grid.evalActiveVoxelBoundingBox()
                    check(min(lo) >= 0 and max(hi) < SIDE, filename)
                a = np.zeros((SIDE,) * 3, dtype=np.float32)
                grid.copyToArray(a, ijk=(0, 0, 0))
                check(np.isfinite(a).all() and a.min() >= 0, filename)
                field[..., CHANNELS.index(grid.name)] = a.transpose(2, 1, 0)
            frames.append(field)
    return frames, scale


def pack_bricks(a, b):
    # 在正方向保留一层邻域。即使核心为空，也不能漏掉邻域有贡献的砖。
    n = SIDE // b
    padded = np.pad(a, [(0, 1)] * 3 + [(0, 0)])
    windows = np.lib.stride_tricks.sliding_window_view(padded, (b+1,) * 3, axis=(0, 1, 2))
    bricks = np.moveaxis(windows[::b, ::b, ::b], 3, -1)
    active = bricks.any(axis=(3, 4, 5, 6))
    pages = np.full((n, n, n), EMPTY, dtype='<u4')
    count = int(active.sum())
    pages[active] = np.arange(count, dtype='<u4')
    groups = active.reshape(n//2, 2, n//4, 4, n//4, 4).transpose(0, 2, 4, 1, 3, 5)
    masks = np.packbits(groups.reshape(-1), bitorder='little')
    return pages.tobytes() + masks.tobytes() + bricks[active].tobytes(), count


def write_probe(path, b, scale, ranges, coarse, high):
    # 低分与高分帧可独立读，目录回填。运行时还需按砖簇细分大帧。
    entries = []
    with path.open('wb') as f:
        f.write(HEADER.pack(b'SVTPRB02', 2, len(high), b, SIDE, PROXY, high[0].shape[-1], *ranges, scale))
        f.seek(2 * len(high) * REGION.size, 1)
        for level in (coarse, high):
            for a in level:
                raw, count = (a.tobytes(), 0) if level is coarse else pack_bricks(a, b)
                block = zstd.compress(raw, level=5)
                entries.append((f.tell(), len(block), len(raw), zlib.crc32(block), count))
                f.write(block)
        f.seek(HEADER.size)
        for e in entries:
            f.write(REGION.pack(*e))


def read_block(path, entry):
    start, size, decoded_size, checksum, _ = entry
    with path.open('rb') as f:
        f.seek(start)
        payload = f.read(size)
    check(len(payload) == size and zlib.crc32(payload) == checksum, 'invalid block')
    raw = zstd.decompress(payload)
    check(len(raw) == decoded_size, 'invalid decompressed size')
    return raw


def read_bricks(path, entry, b, channels):
    n = SIDE // b
    raw = read_block(path, entry)
    page = np.frombuffer(raw, '<u4', n**3).reshape((n,) * 3)
    bits = np.frombuffer(raw, 'u1', n**3//8, offset=page.nbytes)
    groups = np.unpackbits(bits, bitorder='little').reshape(n//2, n//4, n//4, 2, 4, 4)
    mask = groups.transpose(0, 3, 1, 4, 2, 5).reshape(page.shape)
    check(np.array_equal(mask, page != EMPTY), 'occupancy mismatch')
    samples = np.frombuffer(raw, 'u1', offset=page.nbytes + bits.nbytes)
    return page, samples.reshape(entry[-1], b+1, b+1, b+1, channels)


def sample(page, bricks, reference, pos, b):
    lo = pos.astype(int)
    frac = pos - lo
    ids = page[tuple((lo // b).T)]
    valid = ids != EMPTY
    total = np.zeros((len(pos), reference.shape[-1]))
    for corner in np.ndindex(2, 2, 2):
        w = np.where(corner, frac, 1-frac).prod(axis=1)
        values = np.zeros_like(total)
        values[valid] = bricks[(ids[valid], *tuple((lo[valid] % b + corner).T))]
        check(np.array_equal(values, reference[tuple((lo + corner).T)]), 'sample corner mismatch')
        total += w[:, None] * values
    return total


def verify(path, b, scale, ranges, coarse, high):
    count, channels = len(high), high[0].shape[-1]
    with path.open('rb') as f:
        h = HEADER.unpack(f.read(HEADER.size))
        check(h[:7] == (b'SVTPRB02', 2, count, b, SIDE, PROXY, channels), 'header mismatch')
        check(np.allclose(h[7:], [*ranges, scale]), 'channel scales mismatch')
        entries = [REGION.unpack(f.read(REGION.size)) for _ in range(2*count)]
    for i, entry in enumerate(entries[:count]):
        check(read_block(path, entry) == coarse[i].tobytes(), 'proxy data mismatch')
    fine = entries[count:]
    for i, entry in enumerate(fine):
        page, bricks = read_bricks(path, entry, b, channels)
        active = page != EMPTY
        data = np.zeros((SIDE//b,)*3 + (b, b, b, channels), dtype='u1')
        data[active] = bricks[page[active], :b, :b, :b]
        restored = data.transpose(0, 3, 1, 4, 2, 5, 6).reshape(high[i].shape)
        check(np.array_equal(restored, high[i]), 'dense reconstruction mismatch')
    rng = np.random.default_rng(20261229)
    order = list(range(count)) + [count-1, 0, count//2, 1, count-2, 7, 23, 2] + list(reversed(range(count)))
    samples = 0
    with ThreadPoolExecutor(2) as pool:
        for i in order:
            j = min(i+1, count-1)
            reads = {k: pool.submit(read_bricks, path, fine[k], b, channels) for k in sorted({i, j})}
            pos = rng.uniform(0, SIDE-1, (2048, 3))
            # 一半随机点落在当前帧的跨砖插值带，轮换 XYZ 方向。
            pos[:1024, i%3] = rng.choice(np.arange(b, SIDE, b), 1024) + rng.uniform(-0.99, 0, 1024)
            values = {k: sample(*job.result(), high[k], pos, b) for k, job in reads.items()}
            check(np.isfinite(values[i]*0.375 + values[j]*0.625).all(), 'invalid interpolation')
            samples += len(pos)*len(reads)
    return dict(
        file=path.name, sha256=sha256(path.read_bytes()).hexdigest(), fileBytes=path.stat().st_size,
        coarseRawBytes=sum(e[2] for e in entries[:count]), highRawBytes=sum(e[2] for e in fine),
        highPackedBytes=sum(e[1] for e in fine), largestFramePackedBytes=max(e[1] for e in fine),
        peakPairDecodedBytes=max(x[2]+y[2] for x,y in zip(fine, fine[1:])),
        meanOccupancy=sum(e[-1] for e in fine) / (count * (SIDE//b)**3),
        bricksPerFrame=[e[-1] for e in fine], playbackRequests=len(order),
        trilinearSamples=samples, exactDenseQuantizedRoundTrip=True, exactCorners=True)


def probe(path, name, out, compact):
    frames, scale = load_source(path, name)
    peaks = np.max([a.max(axis=(0, 1, 2)) for a in frames], axis=0)
    source_peaks = dict(zip(CHANNELS, peaks.tolist()))
    names = CHANNELS + ['unused']
    if compact:
        # 整段序列统一选定辅助通道，不能逐帧改变语义或量化范围。
        aux = 2 if peaks[2] > 0 else 1
        names = ['density', CHANNELS[aux]]
        for a in frames:
            if aux == 2:
                a[..., 1] = a[..., 2]
            a[..., 2] = 0
        peaks = np.array([peaks[0], peaks[aux], 0], dtype=np.float32)
    channels = 4 if peaks[2] > 0 else 2
    ranges = np.ones(4, dtype=np.float32)
    ranges[:3] = np.where(peaks > 0, peaks, 1)

    def encode(a):
        result = np.zeros(a.shape[:3] + (channels,), dtype='u1')
        used = min(3, channels)
        result[..., :used] = np.rint(a[..., :used] * 255 / ranges[:used]).clip(0, 255)
        return result

    high = [encode(a) for a in frames]
    coarse = [encode(a.reshape(16,4,16,4,16,4,3).mean(axis=(1,3,5))) for a in frames]
    error = np.max([np.abs(q[..., :3].astype(float)/255 * ranges[:channels][:3] - a[..., :channels])
                    .max(axis=(0, 1, 2)) for q,a in zip(high, frames)], axis=0)
    result = dict(source=f'https://pixor.art/library/elements/{name}/', license='CC0-1.0',
                  zipSha256=SOURCES[name][1], frameCount=len(frames), voxelSize=scale,
                  channelNames=names[:channels], peakValues=peaks.tolist(),
                  denseQuantizedBytes=sum(a.nbytes for a in high), maxQuantizationError=error.tolist(),
                  layouts={})
    if compact:
        result.update(sourcePeakValues=source_peaks, peakValues=peaks[:2].tolist())
    for b in ((8,) if compact else (4, 8)):
        target = out / f'{name}-b{b}.svtprobe'
        write_probe(target, b, scale, ranges, coarse, high)
        result['layouts'][b] = verify(target, b, scale, ranges, coarse, high)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--smoke', type=Path, required=True)
    parser.add_argument('--campfire', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--compact', action='store_true',
                        help='只测 8³ RG8，密度加火焰或温度，使用单独的输出目录。')
    args = parser.parse_args()
    args.output.mkdir(exist_ok=True, parents=True)
    result = dict(scope='Offline only. CPU float reference and RG8/RGBA8 decoded comparisons. No GPU timing.',
                  openvdb=openvdb.LIBRARY_VERSION, samples={})
    for name, path in zip(SOURCES, (args.smoke, args.campfire)):
        result['samples'][name] = probe(path, name, args.output, args.compact)
        print(name, 'PASS')
    (args.output/'results.json').write_text(json.dumps(result, indent=2), encoding='utf8')


if __name__ == '__main__':
    main()
