from geometry309 import *
import pickle,struct
import argparse
ap=argparse.ArgumentParser();ap.add_argument('--project',type=Path,required=True);ap.add_argument('--output',type=Path,required=True);args=ap.parse_args();project=args.project.resolve();ROOT=args.output.resolve();ROOT.mkdir(parents=True,exist_ok=True)
s,r,p,h=collect(project)
with (ROOT/'geometry.cache').open('wb')as f:pickle.dump((s,r,p,h),f)
with (ROOT/'physics.bin').open('wb')as f:
 f.write(struct.pack('<I',len(p)))
 for m in p:
  f.write(struct.pack('<I',len(m['tri'])));f.write(m['tri'].astype('<f4').tobytes())
print('collected',len(r),'render',len(p),'physics',sum(len(x['tri'])for x in p),'physics triangles')
for m in r:
 if any(n in m['name']for n in ['Jacket_Navy','Jacket_Pile','Evidence_Receipt','Bench_Worktop','Dusty_Glass']):print(m['name'],m['min'],m['max'],m['material'],m['castShadows'])
print('PHYSICS')
for m in p:print(m['name'],len(m['tri']),m['min'].round(3),m['max'].round(3))
