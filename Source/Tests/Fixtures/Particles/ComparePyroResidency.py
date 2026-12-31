"""Compare the same Pyro scene before and after frame residency changes."""
import argparse
import json
from pathlib import Path

def read(path):
    return json.loads(path.read_text(encoding='utf8'))

def compare(before, after):
    cost, = before.glob('*-cost.json')
    label = cost.name[:-len('-cost.json')]
    a, b = read(cost), read(after/cost.name)
    assert a['validation'] == b['validation'], 'Mixing benchmark and validation runs'
    assert read(before/'sources.json') == read(after/'sources.json'), 'Different source atlases'
    names = sorted(p.name for p in before.glob(label+'-[0-9]*.json'))
    assert names and names == sorted(p.name for p in after.glob(label+'-[0-9]*.json'))
    frames, resources = {}, {}
    for name in names:
        x, y = read(before/name), read(after/name)
        # Dispatch grouping changes the job table upload, not the particle stream.
        counters={'simulationDispatches','compactionDispatches','savedDispatches','uploadBytes','allocatedBytes'}
        def stream(sample):
            return {k:v for k,v in sample['particles'].items() if k not in counters}
        frames[name] = {key:x[key] == y[key] for key in ('hdrSHA256','displaySHA256')}
        frames[name]['particles']=stream(x)==stream(y)
        resources[name]=[{k:v for k,v in sample['particles'].items() if k in counters} for sample in (x,y)]
    lo, hi = a['deviceVmaBytes'][1], b['deviceVmaBytes'][1]
    return dict(scene=label, reference=before.name, sample=after.name, validation=a['validation'],
                referenceBytes=lo, currentBytes=hi, savedMiB=(lo-hi)/1048576, savedPercent=(1-hi/lo)*100,
                frames=frames, resources=resources, beforeUs=a['microseconds'], afterUs=b['microseconds'],
                arrayFrames=b['activeArrayFrames'], measurements=b['samples'])

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reference', type=Path)
    parser.add_argument('sample', type=Path)
    args=parser.parse_args()
    checked=compare(args.reference,args.sample)
    (args.sample/'comparison.json').write_text(json.dumps(checked,indent=2),encoding='utf8')
    print(checked['scene'], checked['savedMiB'], 'MiB saved', checked['frames'])
    if not all(all(v.values()) for v in checked['frames'].values()):
        raise RuntimeError('Pixel or stream comparison failed')
