"""Compile and validate every shader stage affected by explicit GI include changes."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess


# 与 VansShaderCompiler::SpirvArgument/TargetArguments 保持一致。
COMPILE_OPTIONS = ('-V', '--target-env', 'vulkan1.2', '-Os')
VALIDATION_OPTIONS = ('--target-env', 'vulkan1.2')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine', type=Path, required=True)
    parser.add_argument('--changed', type=Path, nargs='+', required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--compiler', type=Path, required=True)
    parser.add_argument('--validator', type=Path, required=True)
    args = parser.parse_args()
    engine = args.engine.resolve(strict=True)
    output = args.output.resolve()
    if output == engine:
        parser.error('--output must differ from the engine source root')
    output.mkdir(parents=True, exist_ok=True)
    shader_root = engine / 'EngineAssets/Shaders'
    paths = [p for root in (shader_root, engine / 'Source/Tests/Fixtures', engine / 'Source/Tests/Shaders')
             for p in root.rglob('*') if p.suffix in
             ('.glsl', '.h', '.comp', '.vert', '.frag', '.tesc', '.tese', '.geom', '.rgen', '.rmiss', '.rchit', '.rahit')]
    include_pattern = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)
    dependencies = {}
    for path in paths:
        includes = set()
        for relative in include_pattern.findall(path.read_text(encoding='utf-8-sig')):
            for candidate in (path.parent / relative, shader_root / relative):
                if candidate.is_file():
                    includes.add(candidate.resolve())
                    break
        dependencies[path.resolve()] = includes
    affected = {(engine / p).resolve(strict=True) if not p.is_absolute() else p.resolve(strict=True)
                for p in args.changed}
    while True:
        enlarged = affected | {path for path, inputs in dependencies.items() if inputs & affected}
        if enlarged == affected:
            break
        affected = enlarged
    stages = sorted(p for p in affected if p.suffix not in ('.h', '.glsl'))
    assert stages, 'No affected shader stages'
    input_hashes = {}

    def record_inputs(path):
        key = str(path.relative_to(engine))
        if key in input_hashes:
            return
        input_hashes[key] = hashlib.sha256(path.read_bytes()).hexdigest()
        for dependency in sorted(dependencies.get(path, ())):
            record_inputs(dependency)

    for source in stages:
        record_inputs(source)
    records = []
    with (output / 'compiler.log').open('w', encoding='utf-8') as log:
        for source in stages:
            # 验证产物只写 --output 镜像，禁止替换生产源码旁的 sidecar。
            target = (output / source.relative_to(engine)).with_name(source.stem + source.suffix[1:] + '.spv')
            target.parent.mkdir(parents=True, exist_ok=True)
            temporary = target.with_suffix('.candidate.spv')
            record = dict(source=str(source.relative_to(engine)),
                          source_sha256=input_hashes[str(source.relative_to(engine))],
                          output=str(target))
            command = [str(args.compiler), *COMPILE_OPTIONS,
                       '-I' + str(shader_root), str(source), '-o', str(temporary)]
            record['compile_command'] = command
            result = subprocess.run(command, capture_output=True, text=True, errors='replace')
            log.write(str(source) + '\n' + result.stdout + result.stderr)
            record['compile_exit'] = result.returncode
            if result.returncode == 0:
                validation_command = [str(args.validator), *VALIDATION_OPTIONS, str(temporary)]
                record['validation_command'] = validation_command
                validated = subprocess.run(validation_command,
                                           capture_output=True, text=True, errors='replace')
                log.write(validated.stdout + validated.stderr)
                record['validation_exit'] = validated.returncode
                if validated.returncode == 0:
                    record['spirv_sha256'] = hashlib.sha256(temporary.read_bytes()).hexdigest()
                    temporary.replace(target)
            if temporary.exists():
                temporary.unlink()
            records.append(record)
    passed = all(r.get('validation_exit') == 0 for r in records)
    manifest = dict(passed=passed, count=len(records), compiler=str(args.compiler.resolve()),
                    compile_options=COMPILE_OPTIONS, validation_options=VALIDATION_OPTIONS,
                    input_sha256=input_hashes, stages=records)
    (output / 'shader-manifest.json').write_text(json.dumps(manifest,
                                                           indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(passed=passed, count=len(records), failures=[r['source'] for r in records
                     if r.get('validation_exit') != 0])))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
