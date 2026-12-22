"""Run an owned acceptance matrix using the existing native runners and gates."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import traceback


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine',type=Path,required=True)
    parser.add_argument('--matrix',type=Path,required=True)
    args=parser.parse_args()
    root=args.engine.resolve(strict=True);matrix_path=args.matrix.resolve(strict=True)
    evidence=matrix_path.parent;matrix=json.loads(matrix_path.read_text(encoding='utf-8-sig'))
    assert root in evidence.parents and matrix_path.suffix=='.json'
    prefix=matrix['prefix'];summary=matrix['summary']
    assert re.fullmatch(r'[A-Za-z][A-Za-z0-9_]*',prefix)
    assert Path(summary).name==summary and summary.endswith('.json')
    assert not(evidence/summary).exists(),'Use a fresh matrix summary'
    build=root.parent/'.build/cmake-win';tools=root/'Tools/Rendering/TransparencyCapture'
    stage=evidence/(prefix+'SettingsStage');stage.mkdir(exist_ok=False)
    originals={};report=dict(completed=False,tests=[],native=[],profiles=[],matrix_sha256=hashlib.sha256(matrix_path.read_bytes()).hexdigest(),runner_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest())
    def publish():
        (evidence/summary).write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
    def run(command,log):
        print('RUN',log.name,flush=True)
        with log.open('wb') as output:
            value=subprocess.run([str(v) for v in command],cwd=root,stdout=output,stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW)
        print('EXIT',log.name,value.returncode,flush=True)
        return value.returncode
    def merge(target,changes):
        for key,value in changes.items():
            assert key in target,'Unknown rendering override: '+key
            if isinstance(value,dict):
                assert isinstance(target[key],dict);merge(target[key],value)
            else:target[key]=value
    def configure(case):
        project=(evidence/case['project']).resolve(strict=True)
        assert project.parent==evidence and (project/'ForestProject.json').is_file()
        path=project/'ProjectSettings/RenderSettings.json'
        if path not in originals:
            originals[path]=path.read_bytes();(stage/(project.name+'.json')).write_bytes(originals[path])
        settings=json.loads(originals[path].decode('utf-8-sig'));merge(settings,case['overrides'])
        path.write_text(json.dumps(settings,indent=2)+'\n',encoding='utf-8')
        return project,hashlib.sha256(path.read_bytes()).hexdigest()
    try:
        for case in matrix['tests']:
            config=case['configuration'];assert config in ['Release','Debug']
            log=evidence/(prefix+config+'Ctest.log')
            code=run(['ctest','--test-dir',build,'-C',config,'--output-on-failure','-j','1'],log)
            selected=re.search(r'100% tests passed, 0 tests failed out of (\d+)',log.read_text(encoding='utf-8-sig',errors='replace'))
            passed=code==0 and selected is not None and int(selected.group(1))==case['count']
            report['tests'].append(dict(configuration=config,count=case['count'],passed=passed,log=log.name));publish();assert passed,'Full regression selection or execution failed'
        for kind in ['native','profiles']:
            names=set()
            for case in matrix[kind]:
                name=case['name'];assert re.fullmatch(r'[A-Za-z][A-Za-z0-9_]*',name) and name not in names;names.add(name)
                config=case['configuration'];assert config in ['Release','Debug']
                project,digest=configure(case);suffix='Native' if kind=='native' else 'Profile'
                output=evidence/(prefix+name+suffix)
                command=[sys.executable,tools/('RunNativeValidation.py' if kind=='native' else 'RunNativeProfile.py'),'--editor',build/'ForestEngine'/config/'ForestEditor.exe','--engine',root,'--project',project,'--output',output]
                if kind=='native':command+=['--seconds','24','--play-seconds','8','--timeout','100','--sync']
                else:command+=['--timeout','300']
                code=run(command,evidence/(prefix+name+suffix+'.log'))
                proof=output/('validation.json' if kind=='native' else 'profile-validation.json');d=read(proof)
                passed=code==0 and d['passed']
                report[kind].append(dict(name=name,passed=passed,settings_sha256=digest,report=proof.relative_to(evidence).as_posix()));publish()
                if kind=='native':assert passed,'Native validation failed: '+name
        report.update(completed=True,functional_passed=all(v['passed'] for v in report['tests']+report['native']),all_profile_stability_passed=all(v['passed'] for v in report['profiles']))
    except Exception:report['error']=traceback.format_exc()
    finally:
        for path,data in originals.items():path.write_bytes(data)
        report['fixture_settings_restored_exactly']=all(path.read_bytes()==data for path,data in originals.items())
        # 只删除本工具创建的逐文件备份；不递归删除项目目录。
        for path in originals:
            backup=stage/(path.parents[1].name+'.json')
            assert backup.parent.resolve()==stage.resolve() and backup.read_bytes()==originals[path]
            backup.unlink()
        stage.rmdir();report['temporary_settings_backups_removed']=True;publish()
    return 0 if report.get('completed') and report.get('functional_passed') else 1


if __name__=='__main__':
    raise SystemExit(main())
