"""Run the existing native scene fixture with fixed frames and original project quality."""
import argparse
from datetime import date
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable', type=Path, required=True)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--fixture', type=Path, default=Path(__file__).with_name('GrassTileVisualAB.json'))
    parser.add_argument('--timeout', type=float, default=900)
    args = parser.parse_args()
    executable, project, output = (p.resolve() for p in (args.executable, args.project, args.output))
    assert not output.exists(), 'Use a fresh output directory'
    active = subprocess.run(['powershell', '-NoProfile', '-Command',
        '@(Get-Process ForestEditor*,ForestContractTests*,ForestGameLauncher -ErrorAction SilentlyContinue).Count'],
        capture_output=True, text=True, creationflags=subprocess.CREATE_NO_WINDOW)
    assert active.returncode == 0 and active.stdout.strip() == '0', 'Another native render process is active'
    fixture = args.fixture.resolve()
    config = json.loads(fixture.read_text(encoding='utf-8'))
    config.update(output=str(output), engineRoot=str(Path(__file__).resolve().parents[4]))
    project_config = json.loads((project/'ForestProject.json').read_text(encoding='utf-8-sig'))
    guards = [project/project_config['defaultScene'], project/'ProjectSettings/RenderSettings.json',
              project/'Assets/Vegetation/DemoHall2TownPlanting.json']
    before = {str(p): sha(p) for p in guards if p.is_file()}
    env = {k: v for k, v in os.environ.items() if not k.startswith('FORESTENGINE_')}
    env.pop('VK_INSTANCE_LAYERS', None)
    env['VK_LOADER_LAYERS_DISABLE'] = 'VK_LAYER_KHRONOS_validation'
    started = time.monotonic()
    # 运行配置仅在自有临时目录中，正式场景、设置和工具输入不改动。
    with tempfile.TemporaryDirectory(prefix='ForestGrassVisual-') as temporary:
        config_path = Path(temporary)/'config.json'
        config_path.write_text(json.dumps(config), encoding='utf-8')
        log = output.parent/(output.name+'.log')
        with log.open('wb') as stream:
            process = subprocess.Popen([str(executable), '--gi-receiver-motion-editor', str(project), str(config_path)],
                cwd=config['engineRoot'], env=env, stdout=stream, stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NO_WINDOW)
            try:
                code = process.wait(timeout=args.timeout)
            except subprocess.TimeoutExpired:
                process.terminate()
                process.wait(timeout=30)
                raise
    unchanged = all(sha(Path(p)) == digest for p, digest in before.items())
    report = {'date': date.today().isoformat(), 'scope': 'Fixed-preview-time native scene images; original project rendering; not a frame-rate measurement',
              'executable': str(executable), 'executableSha256': sha(executable), 'fixtureSha256': sha(fixture),
              'exitCode': code, 'elapsedSeconds': time.monotonic()-started, 'guards': before,
              'guardsUnchanged': unchanged, 'config': config}
    output.mkdir(parents=True, exist_ok=True)
    (output/'run.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    assert code == 0 and unchanged, report
    assert all((output/(str(frame)+'.ppm')).is_file() for frame in config['captureFrames'])
    print(json.dumps({'exitCode': code, 'guardsUnchanged': unchanged, 'captures': len(config['captureFrames'])}), flush=True)


if __name__ == '__main__':
    main()
