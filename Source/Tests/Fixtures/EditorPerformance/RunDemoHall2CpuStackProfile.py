"""Capture native CPU/GPU scopes and a bounded WPR CPU stack diagnostic window."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('output', 'editor', 'project', 'route'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    source = Path(__file__).resolve().parents[4]
    wpr = Path(os.environ['WINDIR']) / 'System32/wpr.exe'
    flags = subprocess.CREATE_NO_WINDOW
    status = subprocess.run([str(wpr), '-status'], capture_output=True, text=True, creationflags=flags)
    (root / 'wpr_status_before.log').write_text(status.stdout + status.stderr, encoding='utf-8')
    assert 'WPR is not recording' in status.stdout, 'An existing WPR session must remain untouched'
    shell = shutil.which('pwsh')
    assert shell
    env = {k: v for k, v in os.environ.items() if not k.startswith('FORESTENGINE_')}
    env.pop('VK_INSTANCE_LAYERS', None)
    env['VK_LOADER_LAYERS_DISABLE'] = 'VK_LAYER_KHRONOS_validation'
    command = [shell, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
               str(Path(__file__).with_name('RunEditorProfiler.ps1')), '-Mode', 'Play', '-FixedWindow',
               '-OutputDirectory', str(root / 'Native'), '-EditorPath', str(args.editor.resolve()),
               '-ProjectPath', str(args.project.resolve()), '-RoutePath', str(args.route.resolve())]
    record = {'scope': 'WPR CPU stacks plus native GPU timestamps; diagnostic overhead, not an FPS baseline',
              'editorSha256': hashlib.sha256(args.editor.read_bytes()).hexdigest(), 'wprStarted': False}
    tracing = False
    started = time.monotonic()
    offset = 0
    log_tail = ''
    with (root / 'runner.log').open('wb') as output:
        process = subprocess.Popen(command, cwd=source, env=env, stdout=output,
                                   stderr=subprocess.STDOUT, creationflags=flags)
        try:
            while process.poll() is None:
                if time.monotonic() - started > 1000:
                    raise TimeoutError('Owned diagnostic Editor exceeded its timeout')
                native_log = root / 'Native/stdout.log'
                if native_log.is_file() and not record['wprStarted']:
                    with native_log.open('r', encoding='utf-8-sig', errors='replace') as stream:
                        stream.seek(offset)
                        log_tail = (log_tail + stream.read())[-8192:]
                        offset = stream.tell()
                    if '[Profiler] Warmup finished' in log_tail:
                        record['startRequestedNs'] = time.perf_counter_ns()
                        result = subprocess.run([str(wpr), '-start', 'CPU', '-filemode'],
                                                capture_output=True, text=True, creationflags=flags)
                        (root / 'wpr_start.log').write_text(result.stdout + result.stderr, encoding='utf-8')
                        assert result.returncode == 0, result.stderr
                        tracing = True
                        record['wprStarted'] = True
                        record['startCompletedNs'] = time.perf_counter_ns()
                        print('WPR CPU sampling started after native warmup', flush=True)
                if tracing and (root / 'Native/profile/profile_capture.json').is_file():
                    record['stopRequestedNs'] = time.perf_counter_ns()
                    result = subprocess.run([str(wpr), '-stop', str(root / 'cpu_stacks.etl')],
                                            capture_output=True, text=True, creationflags=flags)
                    (root / 'wpr_stop.log').write_text(result.stdout + result.stderr, encoding='utf-8')
                    assert result.returncode == 0, result.stderr
                    tracing = False
                    record['stopCompletedNs'] = time.perf_counter_ns()
                    print('WPR CPU stacks saved', flush=True)
                time.sleep(.2)
        finally:
            if tracing:
                result = subprocess.run([str(wpr), '-cancel'], capture_output=True, text=True, creationflags=flags)
                (root / 'wpr_owned_cancel.log').write_text(result.stdout + result.stderr, encoding='utf-8')
            if process.poll() is None:
                launch = root / 'Native/launch.json'
                if launch.is_file():
                    pid = json.loads(launch.read_text(encoding='utf-8-sig')).get('pid')
                    if pid:
                        subprocess.run(['taskkill', '/PID', str(pid)], capture_output=True, creationflags=flags)
                process.terminate()
                process.wait(timeout=30)
            record['runnerExitCode'] = process.returncode
            (root / 'diagnostic_run.json').write_text(json.dumps(record, indent=2) + '\n', encoding='utf-8')
    assert process.returncode == 0 and record['wprStarted'] and (root / 'cpu_stacks.etl').is_file()
    print(json.dumps(record), flush=True)


if __name__ == '__main__':
    main()
