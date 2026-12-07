"""仅构建独立PhysX诊断；作者模板只在新的scratch build目录物化。"""
from pathlib import Path
import argparse,subprocess,hashlib,json
ROOT=Path(__file__).resolve().parent
p=argparse.ArgumentParser(description=__doc__);p.add_argument('--build-root',type=Path,required=True);p.add_argument('--physx-root',type=Path,required=True);a=p.parse_args();build=a.build_root.resolve();physx=a.physx_root.resolve()
if build.exists():raise SystemExit('refuse existing build-root; preserve old evidence')
if '.scratch'not in build.parts or ROOT in build.parents:raise SystemExit('build-root must be a new .scratch directory outside fixture source')
if not(physx/'include/PxPhysicsAPI.h').is_file():raise SystemExit('explicit existing PhysX SDK required; no download')
build.mkdir(parents=True)
commands=[['cmake','-S',str(ROOT/'CPU'),'-B',str(build),'-G','Visual Studio 17 2022','-A','x64','-DPHYSX_ROOT='+str(physx)],['cmake','--build',str(build),'--config','Release','--','/m:1','/nr:false','/p:BuildInParallel=false']]
for i,cmd in enumerate(commands):
 r=subprocess.run(cmd,stdout=subprocess.PIPE,stderr=subprocess.STDOUT);(build/('configure.log'if i==0 else'build.log')).write_bytes(r.stdout);print(r.stdout.decode('utf-8',errors='replace'),end='')
 if r.returncode:raise SystemExit(r.returncode)
sha=lambda path:hashlib.sha256(path.read_bytes()).hexdigest()
template=ROOT/'CPU/clearance309.cpp.in';generated=build/'generated/clearance309.cpp';assert template.read_bytes()==generated.read_bytes()
exe=build/'Release/B2Clearance309.exe';report=dict(status='INDEPENDENT_SDK_BUILD_PASS',sourceTemplateSHA256=sha(template),generatedCompileUnitSHA256=sha(generated),generatedPath=str(generated),exe=str(exe),exeSHA256=sha(exe),commands=commands,engineTargetsModified=False,gpuStarted=False)
(build/'build_result.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8');print(json.dumps(report,ensure_ascii=False))
