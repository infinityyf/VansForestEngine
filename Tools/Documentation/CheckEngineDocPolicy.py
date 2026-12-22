"""检查 EngineDoc 唯一根目录、归档清单、导航和仍在使用的工具路径。"""

from pathlib import Path
from urllib.parse import unquote
import json
import re
import sys


SOURCE = Path(__file__).resolve().parents[2]
WORKSPACE = SOURCE.parent.parent
DOCS = WORKSPACE / 'EngineDoc'


def main():
    errors = []
    if (SOURCE / 'EngineDoc').exists():
        errors.append('禁止重建源码根内层 EngineDoc；请合并到工作区外层。')
    required = [
        DOCS / 'README.md', DOCS / 'INDEX.md', DOCS / 'AGENTS.md',
        DOCS / '00_Archive/文件迁移清单_20261105.json',
    ]
    for path in required:
        if not path.is_file():
            errors.append(f'缺少文档入口：{path}')
    if errors:
        print('\n'.join(errors))
        return 1

    records = json.loads(required[-1].read_text(encoding='utf-8'))
    migrated = [record for record in records if record['action'] == 'move']
    for record in migrated:
        if not Path(record['destination']).is_file():
            errors.append(f'迁移文件缺失：{record["destination"]}')

    # 仅检查当前导航；历史正文中的已清理截图/临时数据引用另见归档报告。
    links = 0
    navigation = [DOCS / 'README.md', DOCS / 'INDEX.md',
                  *DOCS.glob('*/README.md'), *DOCS.glob('01_CurrentDesign/*/*20261105.md'),
                  *DOCS.glob('00_Archive/*.md')]
    for page in dict.fromkeys(navigation):
        content = page.read_text(encoding='utf-8')
        for match in re.finditer(r'!?\[[^\]\n]*\]\((<[^>\n]+>|[^\s)]+)\)', content):
            url = match[1].strip('<>')
            if url.startswith(('#', 'https:', 'http:', 'codex:', 'mailto:')):
                continue
            target = unquote(url.split('#', 1)[0])
            if target and not (page.parent / target).resolve().exists():
                errors.append(f'导航断链：{page}: {target}')
            links += 1

    for name in ['CollectRefactorBaseline.ps1', 'RunRefactorBaselineTests.ps1',
                 'CollectRenderArchitectureInventory.ps1', 'CheckArchitectureBoundaries.ps1']:
        path = SOURCE / 'Tools/Refactor' / name
        text = path.read_text(encoding='utf-8-sig')
        defaults = [line for line in text.splitlines()
                    if '$OutputRoot =' in line or '$BaselineRoot =' in line]
        if len(defaults) != 1 or 'EngineDoc\\07_Evidence\\Architecture\\Refactor_2026-09-22' not in defaults[0]:
            errors.append(f'工具默认输出未统一：{path}')
        elif not ('..\\..\\..\\..' in defaults[0]):
            errors.append(f'工具未从源码目录定位工作区外层：{path}')

    for name in ['InspectHairGlass.py', 'InspectRain.py']:
        path = SOURCE / 'Tools/Rendering/TransparencyCapture' / name
        text = path.read_text(encoding='utf-8-sig')
        compile(text, str(path), 'exec')
        if 'EngineDoc/Rendering/' in text or 'root.parent.parent' not in text:
            errors.append(f'透明检查器仍引用内层目录：{path}')
    test = SOURCE / 'Source/Tests/NavigationAIContractTests.cpp'
    text = test.read_text(encoding='utf-8-sig')
    if 'EngineDoc/Examples' in text or 'Fixtures/Navigation' not in text:
        errors.append('导航契约仍依赖文档目录。')
    for name in ['NavigationAgentMove.lua', 'NavigationLinkTraversal.lua']:
        if not (SOURCE / 'Source/Tests/Fixtures/Navigation' / name).is_file():
            errors.append('导航 Lua fixture 缺失：' + name)

    for path in [WORKSPACE / 'AGENTS.md', SOURCE / 'AGENTS.md', SOURCE / 'CLAUDE.md', DOCS / 'AGENTS.md']:
        text = path.read_text(encoding='utf-8-sig')
        if 'D:/WorkSpace/ForestEngine/EngineDoc/' not in text or '禁止' not in text:
            errors.append(f'缺少唯一文档根约定：{path}')
    if errors:
        print('\n'.join(errors))
        return 1
    print(json.dumps({'status': 'PASS', 'canonical_root': str(DOCS),
                      'inner_directory_absent': True, 'migrated_files_present': len(migrated),
                      'navigation_links_checked': links,
                      'live_refactor_tools': 4, 'replay_reference_tools': 2,
                      'navigation_fixtures': 2}, ensure_ascii=False))
    return 0


if __name__ == '__main__':
    sys.exit(main())
