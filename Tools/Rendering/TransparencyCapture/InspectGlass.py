"""只读核对当前完整 Glass 查询；同一合同覆盖驻留、空间窗口与剥离。

通过 qrenderdoc --python 运行，使用当前源码与当前捕获 ABI；所有诊断仅存在于回放。
"""
import json,os,re,sys,traceback
from pathlib import Path
import renderdoc as rd
sys.dont_write_bytecode=True
root=Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])
sys.path.insert(0,str(root/'Tools/Rendering/TransparencyCapture'))
from InspectTransparencyQueries import audit_queries
output=Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT']);output.mkdir(parents=True,exist_ok=True)
report=dict(passed=False,status='opening');capture=controller=None;code=1
targets=[];replacements=set();temporaries=[]
try:
    capture=rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'],'',None)==rd.ResultCode.Succeeded
    status,controller=capture.OpenCapture(rd.ReplayOptions(),None);assert status==rd.ResultCode.Succeeded,str(status)
    vuids=sorted({v for m in controller.GetDebugMessages() for v in re.findall(r'VUID-[A-Za-z0-9-]+',m.description)})
    result=audit_queries(controller,rd,output,root,targets,replacements,temporaries)
    assert result is not None,'The fixture did not execute a real two-phase Glass query'
    report=result;report['captured_vuid_types']=vuids
    peeling=report.get('maximum_peel_passes',1)>1
    if 'TRANSPARENCY_EXPECT_PEELING' in os.environ:
        assert peeling==(os.environ['TRANSPARENCY_EXPECT_PEELING']=='1'),'Unexpected capture strategy'
    reference=os.environ.get('TRANSPARENCY_REFERENCE_GLASS_AUDIT') or os.environ.get('TRANSPARENCY_REFERENCE_GLASS_HDR_AUDIT')
    if reference:
        expected=json.loads(Path(reference).read_text(encoding='utf-8-sig'));assert expected['passed']
        for key in ['width','height','records_per_traversal','background_hdr_sha256','final_hdr_sha256']:
            assert report[key]==expected[key],('Complete-query reference mismatch',key)
        assert report['raw_record_multiset_sha256']==expected['raw_record_multiset_sha256'],'Reference raw material inputs differ'
        report.update(complete_reference_matched=True,reference_audit=reference)
    code=0
except Exception:report.update(passed=False,status='failed',error=traceback.format_exc())
finally:
    if controller is not None:
        for shader in replacements:controller.RemoveReplacement(shader)
        for target in targets:controller.FreeTargetResource(target)
    report['temporary_cleanup']=[]
    for path in temporaries:
        if path.exists():report['temporary_cleanup'].append(dict(name=path.name,bytes=path.stat().st_size));path.unlink()
    (output/'glass-audit.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    if controller is not None:controller.Shutdown()
    if capture is not None:capture.Shutdown()
    os._exit(code)
