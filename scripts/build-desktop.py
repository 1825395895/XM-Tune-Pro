"""标准目标的独立构建和 SoundTouch 源码替换。仅使用自行准备的依赖和空构建目录。"""
import argparse
from collections import defaultdict
import hashlib
import json
import platform
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
targets = {'vst': 'OpenTune_VST3', 'app': 'OpenTuneStandalone_Standalone', 'au': 'OpenTuneAU_AU'}


def check_sources(build, soundtouch, components):
    # 逐目标核实实际编译路径，避免因缓存或回退而静默使用旧库。
    database = json.loads((build / 'compile_commands.json').read_text(encoding='utf-8'))
    compiled = defaultdict(set)
    for row in database:
        file = Path(row['file']).resolve()
        if file.parent.name != 'SoundTouch':
            continue
        command = (row.get('output', '') + ' ' + row['command']).replace('\\', '/')
        for key in components:
            owner = targets[key].rsplit('_', 1)[0]
            if 'CMakeFiles/' + owner + '.dir/' in command:
                compiled[key].add(file)
    for key in components:
        files = compiled[key]
        if len(files) != 12 or any(f.parent != soundtouch / 'source/SoundTouch' for f in files):
            raise ValueError('SoundTouch 编译路径或数量异常 ' + key)
        print(key, '已核对 12 个 SoundTouch 编译输入', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('deps', type=Path)
    parser.add_argument('build', type=Path)
    parser.add_argument('components', choices=tuple(targets), nargs='+')
    parser.add_argument('--soundtouch', type=Path, default=root / 'ThirdParty/soundtouch-2.3.2')
    parser.add_argument('--universal', action='store_true')
    parser.add_argument('-j', type=int, default=2)
    args = parser.parse_args()
    build, deps, lib = (p.resolve() for p in (args.build, args.deps, args.soundtouch))
    if sys.platform not in ('darwin', 'win32') or args.j < 1:
        parser.error('仅支持 macOS 或 Windows，任务数须为正')
    options = ['-DCMAKE_BUILD_TYPE=Release', '-DOPENTUNE_BUILD_TESTS=OFF',
               '-DJUCE_COPY_PLUGIN_AFTER_BUILD=OFF', '-DFETCHCONTENT_FULLY_DISCONNECTED=ON',
               '-DXM_DEPS=' + str(deps), '-DSOUNDTOUCH_DIR=' + str(lib)]
    if sys.platform == 'darwin':
        options.append('-DXM_MAC_NO_DEMO=ON')
        arch = 'x86_64;arm64' if args.universal else platform.machine()
        options.append('-DCMAKE_OSX_ARCHITECTURES=' + arch)
    else:
        if 'au' in args.components or args.universal:
            parser.error('AU 和通用架构仅用于 macOS')
        options.append('-DCMAKE_NINJA_CMCLDEPS_RC=0')
    for row in (root / 'scripts/resources.sha256').read_text().splitlines():
        expected, name = row.split('  ', 1)
        if hashlib.sha256((deps / name).read_bytes()).hexdigest() != expected:
            parser.error('请核对外部资源版本 ' + name)
    build.mkdir()
    subprocess.run(['cmake', '-S', str(root), '-B', str(build), '-G', 'Ninja', *options], check=True)
    check_sources(build, lib, args.components)
    subprocess.run(['cmake', '--build', str(build), '-j', str(args.j), '--target',
                    *(targets[c] for c in args.components)], check=True)


if __name__ == '__main__':
    main()
