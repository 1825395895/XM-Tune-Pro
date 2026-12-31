"""从 stage.py 的输出生成 pkgbuild 组件属性或 Inno Setup 的 [Files] 输入。"""
import argparse
import hashlib
from pathlib import Path
import plistlib
import subprocess
import tempfile


def mac(root, output):
    with tempfile.TemporaryDirectory() as name:
        plist = Path(name) / 'components.plist'
        subprocess.run(['pkgbuild', '--analyze', '--root', str(root), str(plist)], check=True)
        rows = plistlib.loads(plist.read_bytes())
    if not rows:
        raise ValueError('没有组件')
    for row in rows:
        row.update(BundleIsRelocatable=False, BundleIsVersionChecked=False,
                   BundleOverwriteAction='upgrade')
    with output.open('xb') as stream:
        plistlib.dump(rows, stream)


def windows(root, output):
    rows = []
    included = set()
    shared = {}
    for file in sorted(root.rglob('*')):
        if not file.is_file():
            continue
        parts = file.relative_to(root).parts
        if parts[:3] == ('Common Files', 'VST3', 'XM Tune Pro.vst3'):
            component = 'vst'
            dest = ('{commoncf64}', *parts[1:-1])
        elif parts[:2] == ('XM Audio', 'XM Tune Pro') and parts[2] in ('Standalone', 'Docs'):
            component = 'app' if parts[2] == 'Standalone' else ''
            dest = ('{app}', *parts[2:-1])
        else:
            raise ValueError(file)
        included.add(component)
        # 固定相对于控制文件的源路径，不嵌入构建机目录。
        for part in (root.name, *parts):
            if any(c in part for c in '{}"\r\n'):
                raise ValueError(part)
        source = '\\'.join((root.name, *parts))
        folder = '\\'.join(dest)
        flags = 'ignoreversion'
        if file.suffix.lower() in ('.dll', '.onnx'):
            flags += ' nocompression'
            digest = hashlib.sha256(file.read_bytes()).hexdigest()
            source = shared.setdefault((file.name, digest), source)
        rule = f'Source: "{source}"; DestDir: "{folder}"; Flags: {flags}'
        if component:
            rule += '; Components: ' + component
        rows.append(rule)
    if '' not in included or not included.intersection({'app', 'vst'}):
        raise ValueError('需要至少一个组件以及共用声明')
    with output.open('x', encoding='utf-8-sig') as stream:
        stream.write('\n'.join(rows) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('system', choices=('mac', 'win'))
    parser.add_argument('stage', type=Path)
    args = parser.parse_args()
    root = args.stage.resolve(strict=True)
    if not root.is_dir():
        parser.error('需要暂存目录')
    files = []
    for path in sorted(root.rglob('*')):
        if path.is_symlink():
            raise ValueError('暂存目录含链接 ' + str(path))
        if path.is_file():
            files.append(hashlib.sha256(path.read_bytes()).hexdigest() + '  ' +
                         path.relative_to(root).as_posix())
    if args.system == 'mac':
        mac(root, root.with_name(root.name + '.plist'))
    else:
        windows(root, root.with_name(root.name + '.inc'))
    with root.with_name(root.name + '.sha256').open('x', encoding='utf-8') as stream:
        stream.write('\n'.join(files) + '\n')


if __name__ == '__main__':
    main()
