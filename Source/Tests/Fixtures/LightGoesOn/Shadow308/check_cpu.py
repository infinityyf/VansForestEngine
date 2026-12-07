"""CPU checks only. Optional --archive reads already exported Shadow278Read342 bytes, never an RDC."""
from run import *
from decode import decode,depth_tile,END
from matching import match_lights
import struct
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--archive',type=Path);p.add_argument('--project',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();out=a.output.resolve();require(EV.resolve() in out.parents and not out.exists(),'new outer evidence directory')
    out.mkdir(parents=True)
    for f in D.glob('*.py'):compile(f.read_text('utf8'),str(f),'exec')
    script=adapter(TOOLS/'RunRenderDocCapture.py')
    assert 'TerminateProcess' not in script and 'target.TriggerCapture(1)' in script
    subprocess.run([sys.executable,'-B',str(D/'decode.py')],check=True)
    pos=[32.409878,2.965458,-13.02]
    targets=[dict(name=n,entity=n,component=n,position=pos,toLight=axis,type='spot',settings=dict(radius=r,intensity=i))
             for n,axis,r,i in [('upper',[-.680784,-.680784,-.27031],3,12),('wall',[0,0,1],2,28)]]
    rows=[dict(type='spot',position=pos,direction=t['toLight'],**t['settings']) for t in targets]
    match=match_lights(targets,dict(lights=rows[::-1]));assert [m['candidates'] for m in match]==[[rows[0]],[rows[1]]]
    report=dict(scope='CPU only. No Editor, capture, replay, GPU or Stage writes.',adapterCompiled=True,coincidentSpotTest=True,syntheticOwnerAndD32=True,fixtureHashes={p.name:sha(p)for p in D.glob('*.py')})
    if a.project:
        inv=inventory(a.project.resolve());save(out/'inventory.json',inv)
        report.update(scene=inv['sceneHash'],shelves=len(inv['shelves']),sourceRTCandidates=sum(s['authorRTCandidate'] for s in inv['shelves']),activeLights=[x['name']for x in inv['lights']])
    if a.archive:
        src=a.archive;old=read(src/'report.json');lights=decode((src/'LightsData-prefix.bin').read_bytes())
        tiles=[]
        for slot in range(2):
            path=src/('atlas%d.d32f'%slot);assert sha(path)==old['allAtlas'][str(slot)]['sha256']
            data=path.read_bytes()
            for v in lights['views']:
                if v.get('atlas')!=slot:continue
                stats,_=depth_tile(data,lights['atlasSize'],v['rect']);tiles.append(dict(view=v['index'],slot=slot,**stats))
        for f in old['faces']:
            hit=next(t for t in tiles if t['view']==f['index']);assert hit['sha256']==f['depth']['sha256']
        draws=read(src/'draws.json');usage={v['event'] for v in read(src/'atlas-usage.json')}
        assert all(len(t['matrixColumnMajor'])==16 for row in draws for t in row['instances'])
        report.update(historicalOnly=dict(archive=str(src),tiles=len(tiles),nonempty=sum(t['nonempty'] for t in tiles),originalNWHashesMatched=len(old['faces']),drawRows=len(draws),drawsInUsage=sum(r['event'] in usage for r in draws)))
        save(out/'historical-tiles.json',tiles)
    save(out/'cpu.json',report);print(json.dumps(report,indent=2))
if __name__=='__main__':main()

