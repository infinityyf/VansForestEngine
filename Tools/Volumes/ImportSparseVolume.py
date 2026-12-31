"""Build a streamable Forest SVT clip from axis-aligned OpenVDB FloatGrids.

Run with Python 3.14+, numpy and the OpenVDB Python module. No source reader
or Python dependency is required by the player. One file is one frame.
"""
import argparse
from compression import zstd
from hashlib import sha256
import json
import math
from pathlib import Path
import re
from struct import Struct
from tempfile import NamedTemporaryFile
import zlib

import numpy as np
import openvdb

HEADER = Struct('<8s6I7f5I')
FRAME = Struct('<10I')
BLOCK = Struct('<Q4I')
BRICKS_PER_CHUNK = 256
MAX_BLOCK = 512 * 1024
MAX_FRAMES = 16384
MAX_TABLE = 4 * 1024 * 1024
FIELDS = ('density', 'flame', 'temperature')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sequence(src):
    if src.is_file() and src.suffix.lower() == '.vdb':
        return [src]
    files = list(src.glob('*.vdb'))
    require(0 < len(files) <= MAX_FRAMES, 'expected 1 to 16384 VDB files')
    if len(files) == 1:
        return files
    entries = {}
    prefix = None
    for path in files:
        name = re.fullmatch(r'(.*?)([0-9]+)', path.stem)
        require(name is not None, f'frame number missing in {path.name}')
        if prefix is None:
            prefix = name[1]
        i = int(name[2])
        require(prefix == name[1] and i not in entries, f'ambiguous sequence at {path.name}')
        entries[i] = path
    require(max(entries) - min(entries) + 1 == len(entries), 'missing frame number')
    return [entries[i] for i in sorted(entries)]


def digest(path):
    with path.open('rb') as stream:
        h = sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
        return h.hexdigest()


def load(path, mapping):
    result = {}
    grids, _ = openvdb.readAll(str(path))
    for grid in grids:
        if grid.name not in mapping:
            continue
        key = mapping[grid.name]
        require(key not in result and isinstance(grid, openvdb.FloatGrid) and grid.background == 0,
                f'{path.name} {key} needs a unique scalar FloatGrid with zero background')
        result[key] = grid
    require(result, f'no selected fields in {path.name}')
    return result


def scan(files, mapping, auxiliary):
    origin = pitch = lo = hi = None
    peaks = {key: 0. for key in FIELDS}
    sources = []
    for path in files:
        sources.append(dict(file=path.name, sha256=digest(path)))
        for key, grid in load(path, mapping).items():
            xf = grid.transform
            if origin is None:
                origin, pitch = np.asarray(xf.indexToWorld((0, 0, 0))), xf.voxelSize()[0]
            require(xf.isLinear and math.isfinite(pitch) and pitch > 0 and np.isfinite(origin).all(),
                    'invalid or nonlinear transform')
            for axis in [(0,0,0), (1,0,0), (0,1,0), (0,0,1)]:
                delta = np.asarray(xf.indexToWorld(axis)) - origin - pitch * np.asarray(axis)
                require(abs(delta).max() < pitch * .0001,
                        f'{path.name} requires resampling onto a common isotropic XYZ grid')
            if not grid.activeVoxelCount():
                continue
            a, b = map(np.asarray, grid.evalActiveVoxelBoundingBox())
            lo, hi = (a, b) if lo is None else (np.minimum(lo, a), np.maximum(hi, b))
            lower, upper = grid.evalMinMax()
            require(0 <= lower <= upper and math.isfinite(upper), f'invalid {key} values in {path.name}')
            peaks[key] = max(peaks[key], upper)
    require(lo is not None, 'all grids empty')
    if auxiliary == 'auto':
        auxiliary = 'flame' if peaks['flame'] else ('temperature' if peaks['temperature'] else 'none')
    channels = ['density', auxiliary]
    ranges = np.array([peaks.get(key, 0.) for key in channels], np.float32)
    require(ranges.max() > 0., 'selected fields have no signal')
    # Permanently reserve a zero sample around the union of active cells.
    lo -= 1
    shape = ((hi-lo+2+31)//32)*32
    require(max(shape) <= 256, f'{tuple(shape)} exceeds 256 samples per axis, resample first')
    lo -= (shape - (hi-lo+2))//2
    return sources, lo, shape, origin+pitch*lo, pitch, channels, ranges


def bricks(data):
    # Z,Y,X,RG storage. Keep all positive neighbours required by trilinear sampling.
    padded = np.pad(data, [(0,1)]*3 + [(0,0)])
    view = np.lib.stride_tricks.sliding_window_view(padded, (9,9,9), axis=(0,1,2))
    tiles = np.moveaxis(view[::8,::8,::8], 3, -1)
    active = tiles.any(axis=(3,4,5,6))
    z,y,x = active.shape
    pages = np.full(active.shape, 0xffffffff, dtype='<u4')
    pages[active] = np.arange(int(active.sum()), dtype='<u4')
    groups = active.reshape(z//2,2,y//4,4,x//4,4).transpose(0,2,4,1,3,5)
    masks = np.packbits(groups.reshape(-1), bitorder='little')
    return pages.tobytes()+masks.tobytes(), tiles[active]


def write_clip(src, dst, fps=24., up='y', auxiliary='auto', fields=FIELDS):
    require(dst.suffix.lower() == '.svt' and 0 < fps <= 240., 'expected .svt and 0 < fps <= 240')
    require(len(set(fields)) == 3, 'field names must be unique')
    files = sequence(src)
    mapping = {k:v for k,v in zip(fields,FIELDS) if v=='density' or auxiliary in ('auto',v)}
    sources, lo, shape, origin, pitch, channels, ranges = scan(files, mapping, auxiliary)
    extent = shape.copy()
    if up == 'z':
        # Rotate -90 about X, without mirroring vorticity.
        origin = [origin[0], origin[2], -origin[1] - pitch*(shape[1]-1)]
        extent = shape[[0,2,1]]
    frames, blocks = [], []
    dst.parent.mkdir(parents=True, exist_ok=True)
    peak_error = np.zeros(2)
    spool = NamedTemporaryFile(dir=dst.parent, delete=False)
    try:
        with spool as stream:
            def append(raw):
                assert len(raw) <= MAX_BLOCK
                encoded = zstd.compress(raw, level=5)
                blocks.append((stream.tell(), len(encoded), len(raw), zlib.crc32(encoded), zlib.crc32(raw)))
                stream.write(encoded)

            for path, source in zip(files, sources):
                sample = np.zeros((*shape,2), np.float32)
                for key, grid in load(path, mapping).items():
                    if key not in channels:
                        continue
                    scalar = np.zeros(tuple(shape), np.float32)
                    grid.copyToArray(scalar, ijk=tuple(map(int,lo)))
                    sample[...,channels.index(key)] = scalar
                require(digest(path) == source['sha256'], f'{path.name} changed during import')
                require(np.isfinite(sample).all() and sample.min() >= 0, f'nonfinite or negative in {path.name}')
                sample = sample.transpose(2,1,0,3) if up=='y' else sample.transpose(1,2,0,3)[::-1]
                d,h,w,_ = sample.shape
                norm = 255. / np.where(ranges > 0, ranges, 1.)
                coarse = sample.reshape(d//4,4,h//4,4,w//4,4,2).mean(axis=(1,3,5))
                fine = np.rint(sample*norm).clip(0,255).astype('u1')
                peak_error = np.maximum(peak_error, abs(fine/norm-sample).max(axis=(0,1,2)))
                table, pool = bricks(fine)
                active = fine.any(axis=-1)
                start, end = [0]*3, [0]*3
                if active.any():
                    for axis in range(3):
                        indices = np.flatnonzero(active.any(axis=tuple(i for i in range(3) if i != 2-axis)))
                        start[axis], end[axis] = indices[0], indices[-1]+1
                base = len(blocks)
                append(np.rint(coarse*norm).clip(0,255).astype('u1').tobytes())
                for offset in range(0,max(1,len(pool)),BRICKS_PER_CHUNK):
                    append((table if not offset else b'') + pool[offset:offset+BRICKS_PER_CHUNK].tobytes())
                frames.append(FRAME.pack(base,len(blocks)-base,len(pool),len(table),*start,*end))
                require(len(frames)*FRAME.size+len(blocks)*BLOCK.size <= MAX_TABLE, 'clip directory exceeds 4 MiB')
        start = HEADER.size+len(frames)*FRAME.size+len(blocks)*BLOCK.size
        table = b''.join(frames)+b''.join(BLOCK.pack(pos+start,*fields) for pos,*fields in blocks)
        aux = ('none','flame','temperature').index(channels[1])
        header = HEADER.pack(b'FORESTV1',1,len(frames),*extent,aux,fps,pitch,*ranges,*origin,
                             len(blocks),zlib.crc32(table),BRICKS_PER_CHUNK,0,0)
        output = NamedTemporaryFile(dir=dst.parent, delete=False)
        try:
            with output as out, open(spool.name, 'rb') as stream:
                out.write(header)
                out.write(table)
                for block in iter(lambda:stream.read(1024*1024), b''):
                    out.write(block)
            Path(output.name).replace(dst)
        finally:
            Path(output.name).unlink(missing_ok=True)
    finally:
        Path(spool.name).unlink(missing_ok=True)
    return dict(version=1, fps=fps, up=up, inputFields=fields, sources=sources, channels=channels,
                voxelSize=pitch, origin=list(map(float,origin)), dimensions=extent.tolist(),
                peaks=ranges.tolist(), maxError=peak_error.tolist(), blocks=len(blocks),
                bytes=dst.stat().st_size, sha256=digest(dst))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='one VDB or a directory of sequential frames')
    parser.add_argument('output', type=Path)
    parser.add_argument('--fps', type=float, default=24.)
    parser.add_argument('--up', choices=['y','z'], default='y')
    parser.add_argument('--aux', choices=['auto','none','temperature','flame'], default='auto')
    parser.add_argument('--fields', nargs=3, default=FIELDS, metavar=('DENSITY','FLAME','TEMPERATURE'))
    parser.add_argument('--report', type=Path)
    args=parser.parse_args()
    result=write_clip(args.source,args.output,args.fps,args.up,args.aux,args.fields)
    if args.report:
        args.report.parent.mkdir(parents=True,exist_ok=True)
        args.report.write_text(json.dumps(result,indent=2)+'\n',encoding='utf8')
    print(args.output, len(result['sources']), result['dimensions'], result['channels'], result['bytes'])


if __name__ == '__main__':
    main()
