"""Transport for CpuCompute.cc. Point FOREST_CPU_FIXTURE_DIR at its build directory."""
from pathlib import Path
import os,subprocess,tempfile,struct
import numpy as np
here=Path(os.environ['FOREST_CPU_FIXTURE_DIR']).resolve()
engine=Path(__file__).resolve().parents[4]
sdk=Path(os.environ['VULKAN_SDK'])/'Bin'
if not __debug__ or Path(os.environ['VK_DRIVER_FILES']).name!='vk_swiftshader_icd.json':
    raise RuntimeError('Requires Python assertions and a SwiftShader-only VK_DRIVER_FILES manifest')


def dispatch(module,dims,push,bindings):
    assert len(push)%4==0 and len(push)<=128
    with tempfile.TemporaryDirectory(dir=here,prefix='cpu_only_') as tmp:
        request=Path(tmp)/'request.bin'
        result=Path(tmp)/'output.bin'
        with request.open('wb') as f:
            f.write(struct.pack('<5I',*dims,len(push),len(bindings)))
            f.write(push)
            for group,index,ubo,data in bindings:
                f.write(struct.pack('<4I',group,index,int(ubo),data.nbytes))
                f.write(data.tobytes())
        run=subprocess.run([here/'CpuCompute.exe',module,request,result],capture_output=True,text=True,timeout=75)
        if run.returncode:print(run.stdout,run.stderr,flush=True)
        assert run.returncode==0 and 'SwiftShader Device' in run.stdout,run.returncode
        assert 'validation error' not in (run.stdout+run.stderr).lower(),run.stderr
        outputs=[]
        with result.open('rb') as f:
            for group,index,ubo,data in bindings:
                outputs.append(np.fromfile(f,data.dtype,data.size).reshape(data.shape))
            assert not f.read(1)
        return outputs
