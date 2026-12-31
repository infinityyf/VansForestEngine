"""Read-only source scene inventory and archived shadow data helpers."""
from pathlib import Path
import hashlib, json, re

D = Path(__file__).resolve().parent
EV = D.parents[6] / 'EngineDoc/07_Evidence'

def require(ok,what):
    if not ok:raise RuntimeError(what)
def read(p):return json.loads(p.read_text('utf-8-sig'))
def save(p,v):p.write_text(json.dumps(v,indent=2,ensure_ascii=False)+'\n','utf8')
def sha(p):
    h=hashlib.sha256()
    with p.open('rb') as f:
        for b in iter(lambda:f.read(4194304),b''):h.update(b)
    return h.hexdigest()
def inventory(project):
    import numpy as np
    scene=(project/read(project/'ForestProject.json')['defaultScene']).resolve(strict=True)
    require(project in scene.parents,'default scene outside project')
    doc=read(scene);by={x['id']:x for x in doc['entities']}
    index={read(p).get('guid'):p.with_suffix('') for p in (project/'Assets').rglob('*.meta')}
    def world(e):
        tr=next(c['data'] for c in e['components'] if c['type']=='Transform')
        x,y,z,w=tr['rotation'];m=np.eye(4);m[:3,3]=tr['position']
        m[:3,:3]=np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])@np.diag(tr['scale'])
        return world(by[e['parent']['entityGuid']])@m if e.get('parent') else m
    shelves=[];lights=[];scripts=[]
    for e in by.values():
        parent=by.get((e.get('parent') or {}).get('entityGuid'),{})
        for c in e['components']:
            v=c['data']
            if c['type']=='Script' and c['enabled']:scripts.append(v.get('path'))
            if e['name'] in ('Dusk_U01_SensorLight_NW','U01_NW_Bulkhead_UpperLobe288','U01_NW_Bulkhead_WallLobe293') and c['type'] in ('PointLight','SpotLight'):
                m=world(e);axis=m[:3,2]/np.linalg.norm(m[:3,2])
                lights.append(dict(name=e['name'],entity=e['id'],component=c['id'],enabled=c['enabled'],type=c['type'][:-5].lower(),position=m[:3,3].tolist(),toLight=axis.tolist(),settings=v))
            if c['type']!='ModelRenderer' or not re.fullmatch('WH_(North|South)[1-4]',parent.get('name','')):continue
            p=index[v['model']['guid']];meta=read(Path(str(p)+'.meta'));settings=meta['settings']
            require(p.suffix.lower()=='.obj',str(p))
            indices=sum(3*(len(q.split())-3) for q in p.read_text().splitlines() if q.startswith('f '))
            material=index[v['materialOverrides']['default']['guid']];mat=read(material)
            eligible=bool(c['enabled'] and v.get('renderType','opaque')=='opaque' and v.get('rayTracingMode','auto')!='disabled' and settings.get('buildRayTracingData'))
            shelves.append(dict(name=e['name'],rack=parent['name'],entity=e['id'],component=c['id'],enabled=c['enabled'],settings=v,model=p.relative_to(project).as_posix(),modelSHA=sha(p),shaderGuid=mat.get('shader',{}).get('guid'),importSettings=settings,authorRTCandidate=eligible,indices=indices,matrix=world(e).T.flatten().tolist()))
    require(shelves,'Missing shelves')
    jacket=None
    for e in by.values():
        if e['name']!='SurvivalCharacter':continue
        c=next(t for t in e['components'] if t['type']=='ModelRenderer');v=c['data']
        named=v['materialOverrides']['Jacket1'];slot=v['submeshMaterialOverrides']['0']
        mat=index[named['guid']];tex=read(mat)['textures']['roughness'];p=index[tex['guid']]
        jacket=dict(entity=e['id'],component=c['id'],named=named,slot0=slot,roughness=tex,sourceSHA=sha(p),textureMeta=read(Path(str(p)+'.meta')))
    return dict(scene=str(scene),sceneHash=sha(scene),lights=lights,shelves=shelves,jacketAuthor=jacket,activeScripts=scripts,limitations='Source eligibility only. Runtime mesh support, culling, BLAS builds and TLAS instance membership require independent evidence.')
