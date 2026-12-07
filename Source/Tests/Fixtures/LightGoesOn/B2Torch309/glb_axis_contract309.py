"""真实发布GLB数据契约与旧309日志离线方向重算；不改资源/原始证据，不使用GPU。"""
from pathlib import Path
import argparse,json,hashlib,struct,math,re
ROOT=Path(__file__).resolve().parent
EXPECTED='85979d2c5894fd389092a63f7c0763cc09bb789c012c401e1cf0a868f6bf9c0f'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def unit(v):
 n=math.sqrt(sum(x*x for x in v));assert n>1e-10;return[x/n for x in v]
def angle(a,b):return math.degrees(math.acos(max(-1,min(1,sum(x*y for x,y in zip(unit(a),unit(b)))))))
def check(glb):
 b=glb.read_bytes();assert sha(glb)==EXPECTED,'published GLB SHA mismatch';assert struct.unpack_from('<III',b)==(0x46546c67,2,len(b));chunks=[];off=12
 while off<len(b):
  n,k=struct.unpack_from('<II',b,off);chunks.append((k,b[off+8:off+8+n]));off+=8+n
 j=json.loads(next(v for k,v in chunks if k==0x4e4f534a));raw=next(v for k,v in chunks if k==0x004e4942)
 assert len(j['nodes'])==1 and j['nodes'][0].get('mesh')==0
 assert all(k not in j['nodes'][0]for k in ['matrix','translation','rotation','scale','children']),'unexpected node transform'
 def values(index):
  a=j['accessors'][index];v=j['bufferViews'][a['bufferView']];assert a['componentType']==5126 and a['type']=='VEC3'and not a.get('sparse');off=v.get('byteOffset',0)+a.get('byteOffset',0);stride=v.get('byteStride',12)
  points=[struct.unpack_from('<fff',raw,off+i*stride)for i in range(a['count'])];assert all(math.isfinite(x)for p in points for x in p);return points
 primitives={j['materials'][p['material']]['name']:p for p in j['meshes'][0]['primitives']};assert set(primitives)=={'Body','Lens','Emitter'}
 body=values(primitives['Body']['attributes']['POSITION']);lens=values(primitives['Lens']['attributes']['POSITION']);normals=values(primitives['Lens']['attributes']['NORMAL'])
 bounds=lambda points:[[min(p[a]for p in points)for a in range(3)],[max(p[a]for p in points)for a in range(3)]]
 bb,lb=bounds(body),bounds(lens);assert abs(bb[0][2])<1e-8 and abs(bb[1][2]-.172)<1e-7;assert abs(lb[0][2])<1e-8 and 0<lb[1][2]<.0015
 front=[n for p,n in zip(lens,normals)if abs(p[2]-lb[0][2])<1e-7];assert len(front)>100 and max(n[2]for n in front)<-.9
 forward=unit([0,0,lb[0][2]-bb[1][2]]);assert forward==[0,0,-1]
 runtime=(ROOT/'Runtime/Scripts/b2_torch309.lua').read_text('utf-8');assert 'visualAxis=unit(sub(va,vb))'in runtime and 'visualAxisBasis=tailToLensMinusZ'in runtime
 return dict(glb=str(glb),sha256=sha(glb),identityNode=j['nodes'][0],bodyBounds=bb,lensBounds=lb,frontLensNormalZ=[min(n[2]for n in front),max(n[2]for n in front)],frontLensVertices=len(front),visibleForwardLocal=forward,oldOriginToTailAxis=[0,0,1],oldAxisVsFrontDegrees=angle(forward,[0,0,1]),nativeAcceptance=False)
def recompute(path):
 rows=[]
 for i,line in enumerate(path.read_text('utf-8-sig').splitlines(),1):
  if '[B2Torch309]'not in line or 'visualAxis='not in line:continue
  def field(key):
   m=re.search(r'(?:^| )'+re.escape(key)+r'=([^ ]+)',line);return m.group(1)if m else None
  if field('visualAxisBasis'):raise RuntimeError('refuse already corrected/new runtime log: '+str(path))
  axis=list(map(float,field('axis').split(',')));old=list(map(float,field('visualAxis').split(',')));correct=[-x for x in old];rows.append(dict(line=i,event=field('event'),update=int(field('update')),on=field('on'),oldVisualAxis=old,correctedVisualAxis=correct,spotAxis=axis,oldReportedMeshSpotDegrees=float(field('meshSpotDeg')),correctedMeshSpotDegrees=angle(axis,correct),precision='from logged rounded vectors; not native high-precision readback'))
 assert rows,'no old309 geometry rows';return dict(path=str(path),sha256=sha(path),rows=rows,originalModified=False)
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--project',type=Path,required=True);p.add_argument('--output',type=Path,required=True);p.add_argument('--old-log',type=Path,action='append',default=[]);a=p.parse_args();out=a.output.resolve();assert not out.exists(),'preserve existing output';assert a.project.resolve()not in out.parents,'output outside input project required'
 report=dict(date='2026-12-04',status='CPU_GLB_AXIS_CONTRACT_PASS',geometry=check(a.project/'Assets/Slice/HandTorch/HandTorch.glb'),offline=[recompute(x)for x in a.old_log],scope='audit direction only; no production model/socket/animation/controller/Scene mutation; original native evidence unchanged')
 out.parent.mkdir(parents=True,exist_ok=True);out.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8');print(json.dumps(dict(status=report['status'],GLB=report['geometry']['sha256'],visibleForwardLocal=report['geometry']['visibleForwardLocal'],oldLogRows=[len(x['rows'])for x in report['offline']],correctedRanges=[[min(r['correctedMeshSpotDegrees']for r in x['rows']),max(r['correctedMeshSpotDegrees']for r in x['rows'])]for x in report['offline']]),ensure_ascii=False))
if __name__=='__main__':main()
