"""核对 VMA detailed map 与同采样点 aggregate，按 owner 标签分类；不推测未命名分配的归属。"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def allocation_records(value, path=()):
    if isinstance(value, dict):
        # free span 没有 Usage；统计对象没有逐 allocation 的 Type/Size/Usage。
        if all(key in value for key in ('Type', 'Size', 'Usage')):
            memory_type = None
            for component in path:
                match = re.fullmatch(r'Type\s*(\d+)', str(component))
                if match:
                    memory_type = int(match[1])
            yield dict(path=list(path), type=value['Type'], sizeBytes=int(value['Size']),
                       usage=int(value['Usage']), name=value.get('Name', ''), memoryType=memory_type)
        for key, child in value.items():
            yield from allocation_records(child, path + (key,))
    elif isinstance(value, list):
        for index, child in enumerate(value):
            yield from allocation_records(child, path + (index,))


def group(record):
    name = record['name']
    for prefix in ('AS/BLAS/Storage/', 'AS/BLAS/BuildScratch/', 'AS/TLAS/Storage/',
                   'AS/TLAS/Scratch/', 'AS/TLAS/Instances/', 'Texture/Cooked/', 'Texture/Streaming/',
                   'Upload/DeviceStage/', 'GI/World/', 'GI/Shared/', 'GI/Region/', 'GI/FrameScratch/',
                   'GI/Previews/', 'GI/SSGI/', 'GI/Receiver/', 'GI/AmbientSky/', 'Mesh/Vertex/',
                   'Mesh/Index/', 'Vegetation/WindVertex/', 'Transparency/Workspace/', 'Environment/Sky/',
                   'Atmosphere/NearMedia/', 'Atmosphere/Cloud/', 'Texture/Source2D/'):
        if name.startswith(prefix):
            return prefix.rstrip('/')
    if name.startswith('RenderTarget/'):
        return '/'.join(name.split('/')[:3])
    if name:
        return 'other_named'
    if record['type'] == 'BUFFER':
        return 'owner_unclassified_buffer'
    if record['type'].startswith('IMAGE'):
        return 'owner_unclassified_image'
    return 'owner_unclassified_other'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--map', type=Path, required=True)
    parser.add_argument('--snapshot', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    raw = json.loads(args.map.read_text(encoding='utf-8-sig'))
    snapshot = json.loads(args.snapshot.read_text(encoding='utf-8-sig'))
    records = list(allocation_records(raw))
    types = {}
    heaps = {}
    for heap_name, heap in raw.get('MemoryInfo', {}).items():
        heaps[heap_name] = dict(flags=heap.get('Flags', []), sizeBytes=heap.get('Size'), budget=heap.get('Budget'))
        for type_name, memory_type in heap.get('MemoryPools', {}).items():
            match = re.fullmatch(r'Type\s*(\d+)', type_name)
            if match:
                types[int(match[1])] = dict(heap=heap_name, flags=memory_type['Flags'])
    groups = defaultdict(lambda: dict(count=0, allocationBytes=0, deviceLocalAllocationBytes=0))
    for record in records:
        record['group'] = group(record)
        memory = types.get(record['memoryType'])
        record['memoryFlags'] = memory['flags'] if memory else None
        record['heap'] = memory['heap'] if memory else None
        record['deviceLocal'] = 'DEVICE_LOCAL' in memory['flags'] if memory else None
        groups[record['group']]['count'] += 1
        groups[record['group']]['allocationBytes'] += record['sizeBytes']
        if record['deviceLocal']:
            groups[record['group']]['deviceLocalAllocationBytes'] += record['sizeBytes']
    total = sum(row['sizeBytes'] for row in records)
    local_total = sum(row['sizeBytes'] for row in records if row['deviceLocal'])
    unresolved = sum(row['deviceLocal'] is None for row in records)
    matched = (snapshot.get('source') == 'VMA' and len(records) == snapshot['allocationCount']
               and total == snapshot['allocationBytes'] and unresolved == 0
               and local_total == snapshot['deviceLocalAllocationBytes'])
    names = Counter(row['name'] for row in records if row['group'] == 'Texture/Cooked')
    repeated = [{'name': name, 'allocationCount': count,
                 'allocationBytes': sum(row['sizeBytes'] for row in records if row['name'] == name)}
                for name, count in names.items() if count > 1]
    summary = dict(type='native_allocation_map_classification',
                   status='EXACT_AGGREGATE_MATCH' if matched else 'AGGREGATE_MISMATCH_REQUIRES_INVESTIGATION',
                   mapPath=str(args.map.resolve()), mapSha256=digest(args.map),
                   snapshotPath=str(args.snapshot.resolve()), snapshotSha256=digest(args.snapshot),
                   samplePoint=snapshot.get('samplePoint'), allocationCount=len(records), allocationBytes=total,
                   deviceLocalAllocationBytes=local_total, unresolvedMemoryTypeCount=unresolved, heaps=heaps,
                   expectedAllocationCount=snapshot['allocationCount'], expectedAllocationBytes=snapshot['allocationBytes'],
                   expectedDeviceLocalAllocationBytes=snapshot['deviceLocalAllocationBytes'],
                   groups=dict(sorted(groups.items())),
                   largestOwnerUnclassified=sorted((r for r in records if r['group'].startswith('owner_unclassified')),
                                                   key=lambda r: r['sizeBytes'], reverse=True)[:96],
                   repeatedCookedNames=sorted(repeated, key=lambda r: r['allocationBytes'], reverse=True),
                   limitations=['Owner-unclassified includes known systems not yet tagged; it is not the historical 3.02 GiB residual.',
                                'Repeated cooked names require checking color-space/format and retired versions; not automatic waste.',
                                'Allocation size is distinct from reserved blocks, OS residency and peak usage.',
                                'VMA excludes allocations managed directly by drivers or external SDKs.'])
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / 'allocation_records.json').write_text(json.dumps(records, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    (args.output / 'allocation_summary.json').write_text(json.dumps(summary, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(status=summary['status'], allocationCount=len(records), allocationBytes=total,
                          groups=summary['groups']), ensure_ascii=False))
    return 0 if matched else 1


if __name__ == '__main__':
    raise SystemExit(main())
