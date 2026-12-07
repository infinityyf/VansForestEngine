"""Explicit native Play experiment, with byte-exact restoration of the source hook."""
import argparse, ctypes, hashlib, json, os, shutil, subprocess, time, traceback
from pathlib import Path

def sha(data): return hashlib.sha256(data).hexdigest()

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--scenarios',nargs='+',default=['multi_phase'])
    ap.add_argument('--timeout',type=int,default=900)
    ap.add_argument('--editor',type=Path,default=Path('D:/WorkSpace/ForestEngine/ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditorTownProfileBaseline.exe'))
    ap.add_argument('--capture-display',action='store_true',help='Read the final display only after measurement completes')
    ap.add_argument('--basic-capture',action='store_true',help='Omit extra draw-packet/raw-run diagnostics for scene timing')
    ap.add_argument('--skip-arrival',action='store_true',help='Skip the arrival cinematic in this gameplay fixture only')
    args=ap.parse_args()
    engine=Path('D:/WorkSpace/ForestEngine/ForestEngine/ForestEngine')
    project=Path('D:/WorkSpace/ForestEngine/DemoHall2Project')
    editor=args.editor.resolve(strict=True)
    source=project/'Scripts/forest_lua_behaviors.lua'
    fixture=Path(__file__).with_name('DemoHall2TownProfileDriver.lua').resolve()
    out=args.output.resolve();out.mkdir(parents=True,exist_ok=True)
    active=subprocess.run(['powershell','-NoProfile','-Command','@(Get-Process ForestEditor* -ErrorAction SilentlyContinue).Count'],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
    assert active.returncode==0 and active.stdout.strip()=='0','Another Editor owns shared engine log'
    original=source.read_bytes()
    assert b'FORESTENGINE_TOWN_PROFILE_DRIVER' not in original,'Source already contains a profile hook'
    hook=b"local townProfileDriver=os.getenv('FORESTENGINE_TOWN_PROFILE_DRIVER')\nif townProfileDriver then dofile(townProfileDriver)(M) end\n"
    marker=b'return M'
    index=original.rfind(marker);assert index>=0
    patched=original[:index]+hook+original[index:]
    (out/'forest_lua_behaviors.original.lua').write_bytes(original)
    report={'source':str(source),'source_before_sha256':sha(original),'source_hook_sha256':sha(patched),'editor':str(editor),
        'editor_sha256':sha(editor.read_bytes()),'fixture_sha256':sha(fixture.read_bytes()),'scenarios':[],
        'render_settings_sha256':sha((project/'ProjectSettings/RenderSettings.json').read_bytes()),
        'scene_sha256':sha((project/'Scenes/DemoHall2.json').read_bytes()),'scope':'Native Release Editor Play, production LeonMove and crowd dialogue, scripted keyboard state; no debugger/RenderDoc'}
    logpath=engine/'LOG/ForestEngine.log'
    process=None
    def save(): (out/'run_report.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
    try:
        source.write_bytes(patched)
        for scenario in args.scenarios:
            dest=out/scenario;assert not dest.exists(),str(dest)
            dest.mkdir();trigger=dest/'capture.trigger'
            measurement_frames=2048 if scenario=='multi_phase' else 512 if scenario in ('exit_diagnostic','resume_paired_diagnostic') else 32
            env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
            env.update(FORESTENGINE_AUTOPEN_PROJECT=str(project),FORESTENGINE_AUTOPLAY_SECONDS=str(args.timeout-20),
                FORESTENGINE_AUTOPLAY_UI_ACTION='ui.start_game',FORESTENGINE_AUTOCLOSE_SECONDS='0',
                FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(dest),FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1',
                FORESTENGINE_GPU_PROFILE_FIXED_WINDOW='1',FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES=str(measurement_frames),
                FORESTENGINE_TOWN_PROFILE_DRIVER=str(fixture),FORESTENGINE_TOWN_PROFILE_SCENARIO=scenario,
                FORESTENGINE_TOWN_PROFILE_TRIGGER=str(trigger),FORESTENGINE_TOWN_PROFILE_TELEMETRY=str(dest/'fixture_telemetry.csv'),VK_LOADER_LAYERS_DISABLE='VK_LAYER_KHRONOS_validation')
            extra_diagnostics=not args.basic_capture and scenario in ('walk_stable','multi_phase','exit_diagnostic','resume_paired_diagnostic')
            if extra_diagnostics:
                env.update(FORESTENGINE_DRAW_PACKET_PROFILE='1',FORESTENGINE_PROFILE_RAW_CAPTURE_RUNS='1')
            if args.capture_display:
                env['FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY']='1'
            if args.skip_arrival:
                env['FORESTENGINE_TOWN_PROFILE_SKIP_ARRIVAL']='1'
            row={'scenario':scenario,'phase':'starting','measurement_frames':measurement_frames,'fixture_telemetry_hz':'in-memory every update; one CSV write during disable','extra_diagnostics':extra_diagnostics,'post_measurement_display_readback':args.capture_display,'skip_arrival':args.skip_arrival}
            report['scenarios'].append(row);save()
            start=time.monotonic();wall_started=time.time();begun=False
            with (dest/'stdout.log').open('wb') as stdout,(dest/'stderr.log').open('wb') as stderr:
                process=subprocess.Popen([str(editor)],cwd=engine,env=env,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
                row.update(phase='running',pid=process.pid);save()
                while process.poll() is None:
                    if time.monotonic()-start>args.timeout: raise TimeoutError(f'{scenario} exceeded {args.timeout}s')
                    try: log=logpath.read_text(encoding='utf-8-sig',errors='replace')
                    except OSError: log=''
                    if not begun and logpath.exists() and logpath.stat().st_mtime>=wall_started and '[Profiler] Warmup finished after' in log and f'[TownProfile] {scenario} READY resident=' in log:
                        trigger.write_text('capture',encoding='ascii');begun=True
                        row['trigger_after_launch_seconds']=time.monotonic()-start;save()
                    time.sleep(.025 if begun else .15)
            row.update(exit_code=process.returncode,elapsed_seconds=time.monotonic()-start,phase='completed')
            process=None
            if logpath.exists(): shutil.copyfile(logpath,dest/'ForestEngine.log')
            log=(dest/'ForestEngine.log').read_text(encoding='utf-8-sig',errors='replace')
            row['fixture_events']=[line for line in log.splitlines() if '[TownProfile]' in line]
            row['trace_exists']=(dest/'profiler_trace.json').exists()
            row['capture_exists']=(dest/'profile_capture.json').exists()
            row['normal_shutdown']='[ForestEngine] Engine shutdown complete!' in log
            row['driver_ready']=any(' READY resident=' in line for line in row['fixture_events'])
            row['measure_entry_success']=any('MEASURE_ENTRY success=true' in line for line in row['fixture_events'])
            row['prewarm_entry_success']=any('PREWARM_ENTRY success=true' in line for line in row['fixture_events'])
            row['errors']=[line for line in log.splitlines() if '[error]' in line.lower()]
            row['warning_count']=sum('[WARN]' in line for line in log.splitlines())
            row['camera_lens_clamp_count']=log.count('Camera lens was clamped')
            save()
            print(json.dumps({k:row[k] for k in ['scenario','exit_code','elapsed_seconds','trace_exists','driver_ready','measure_entry_success','prewarm_entry_success']}),flush=True)
            assert row['exit_code']==0 and row['trace_exists'] and row['driver_ready'], \
                f"{scenario}: exit={row['exit_code']} trace={row['trace_exists']} driver_ready={row['driver_ready']}; see run_report.json"
            if scenario=='multi_phase':
                assert row['measure_entry_success'], 'Town gameplay capture did not enter dialogue; see fixture_events'
    except Exception:
        report['failure']=traceback.format_exc();save();raise
    finally:
        if process is not None and process.poll() is None:
            # 唯一属于本次捕获的进程；先请求正常关闭，超时后保留失败结果。
            user32=ctypes.windll.user32
            callback=ctypes.WINFUNCTYPE(ctypes.c_bool,ctypes.c_void_p,ctypes.c_void_p)
            def close(hwnd,_):
                pid=ctypes.c_ulong();user32.GetWindowThreadProcessId(hwnd,ctypes.byref(pid))
                if pid.value==process.pid:user32.PostMessageW(hwnd,0x0010,0,0)
                return True
            user32.EnumWindows(callback(close),0)
            try:process.wait(timeout=15)
            except subprocess.TimeoutExpired:process.terminate();process.wait(timeout=15)
        assert source.read_bytes()==patched,'Concurrent source edit; refusing to overwrite it'
        source.write_bytes(original)
        report['source_after_sha256']=sha(source.read_bytes());report['source_restored_exactly']=source.read_bytes()==original
        report['render_settings_after_sha256']=sha((project/'ProjectSettings/RenderSettings.json').read_bytes())
        report['scene_after_sha256']=sha((project/'Scenes/DemoHall2.json').read_bytes())
        save()

if __name__=='__main__':main()
