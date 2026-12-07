"""CPU cross-directory archival contract. Uses only a new disposable synthetic spool."""
import tempfile,uuid,os,ast
from types import SimpleNamespace
from pathlib import Path
import run321 as r
def rejected(fn):
    try:fn()
    except RuntimeError:return
    raise AssertionError('negative case unexpectedly passed')
def main():
    r.check(r.old.D5)
    src=r.adapter(r.old.TOOLS/'RunRenderDocCapture.py')
    assert src.count('TriggerCapture(')==1 and 'destination=original_capture' in src
    assert "str(capture_directory/'ForestEngine')" in src and "root/'native'" in src
    ast.parse((r.OLD/'replay.py').read_text('utf8'),feature_version=(3,6))
    with tempfile.TemporaryDirectory(prefix='Shadow321Contract_') as tmp:
        # The process has no way to launch a GPU command in this test.
        r.TEMP=Path(tmp).resolve()
        token=uuid.uuid4().hex
        spool=r.TEMP/('ForestShadow321_'+token);out=r.TEMP/'evidence'
        root=spool/'Engine';p=root/'Captures/RenderDoc/ForestEngine_frame9.rdc'
        owner=dict(id=token,output=str(out),spool=str(spool))
        a=SimpleNamespace(out=out,root=root,spool=spool,owner=owner,execute=True,failed=True,remove_spool=False)
        r.install(root);p.parent.mkdir(parents=True);out.mkdir();(root/'native').mkdir()
        p.write_bytes(os.urandom(1000009)+b'XYZ'*2000000)
        (root/'native/engine.log').write_text('preserve VUID and Streamline errors')
        r.save(root/'native/capture-validation.json',dict(path=str(p),capture_bytes=p.stat().st_size,capture_sha256=r.sha(p)))
        r.save(out/'owner.json',owner);r.save(spool/'owner.json',owner);r.save(out/'frozen.json',r.F)
        r.owned(a)
        actual_inventory=r.inventory
        r.inventory=lambda:[dict(pid=991,name='ForestEditor.exe',path=str(root/'Release/ForestEditor.exe'))]
        rejected(lambda:r.require_spool_idle(a))
        r.inventory=lambda:[dict(pid=992,name='ForestContractTests.exe',path=str(r.TEMP/'OtherTask/ForestContractTests.exe'))]
        r.require_spool_idle(a)
        r.inventory=actual_inventory
        a.failed=False;rejected_replay=False
        try:r.archive(a)
        except FileNotFoundError:rejected_replay=True
        assert rejected_replay
        a.failed=True;r.archive(a);assert p.exists()
        m=r.read(out/'archive.json');assert 'Engine/native/engine.log' in m['files'] and len(m['files'])==3
        x=out/(p.name+'.xz');original=x.read_bytes();x.write_bytes(original[:-1]);a.remove_spool=True
        rejected(lambda:r.archive(a));assert p.exists()
        x.write_bytes(original)
        r.save(spool/'owner.json',dict(id='foreign'));rejected(lambda:r.owned(a));assert p.exists()
        r.save(spool/'owner.json',owner)
        # Same owner JSON encoded identically, restore original tar member timestamp by using a fresh canonical attachments file.
        (out/'attachments.tar.xz').unlink()
        r.archive(a);assert not spool.exists() and (out/'cleanup.json').exists()
        print('PASS: private copy, single trigger, failed evidence, corrupt archive refusal, foreign owner refusal, verified cleanup')
if __name__=='__main__':main()
