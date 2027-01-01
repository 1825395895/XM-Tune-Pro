"""在全新目录复现标准组件安装布局，不写系统、不自动覆盖或迁移旧版本。"""
import argparse
import hashlib
from pathlib import Path
import plistlib
import re
import shutil

SOURCE = Path(__file__).resolve().parents[1]
NAME = 'XM Tune Pro'
MODELS = {
    'fcpe.onnx': '013b507acd406de122b61ee497300ac6be082511101bc2136b886e48d9737e5d',
    'hifigan.onnx': 'b297c0c790dbcfe6b2123d87cc20bf8718969f91ffa3170a198c8fb53686155d',
}
MAC = {
    'vst': ('OpenTune', 'VST3', 'Library/Audio/Plug-Ins/VST3', '.vst3'),
    'app': ('OpenTuneStandalone', 'Standalone', 'Applications', '.app'),
    'au': ('OpenTuneAU', 'AU', 'Library/Audio/Plug-Ins/Components', '.component'),
}


def copy(src, dst):
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dst)


def check_models(directory):
    for name, expected in MODELS.items():
        if hashlib.sha256((directory / name).read_bytes()).hexdigest() != expected:
            raise ValueError(name)


def mac_models(deps, output):
    target = output / 'Library/Application Support/XM Audio/XM Tune Pro/Models/1.0.1'
    sources = {
        'fcpe.onnx': deps / 'models/fcpe.onnx',
        'hifigan.onnx': deps / 'pc_nsf_hifigan_44.1k_ONNX/pc_nsf_hifigan_44.1k_hop512_128bin_2025.02.onnx',
    }
    for name, source in sources.items():
        if source.is_symlink() or not source.is_file():
            raise ValueError('模型必须是普通文件 ' + str(source))
        copy(source, target / name)
        (target / name).chmod(0o644)
    check_models(target)
    for folder in (target, *tuple(target.parents)[:3]):
        folder.chmod(0o755)


def mac(build, output, component):
    target, fmt, parent, suffix = MAC[component]
    name = NAME + suffix
    source = build / (target + '_artefacts') / 'Release' / fmt / name
    dest = output / parent / name
    if source.is_symlink() or any(p.is_symlink() for p in source.rglob('*')):
        raise ValueError('构建目录含链接，无法安全暂存 ' + str(source))
    shutil.copytree(source, dest)
    contents = dest / 'Contents'
    res = contents / 'Resources'
    if (res / 'models').exists() or any(contents.rglob('*.onnx')):
        raise ValueError('组件含旧模型，请在空目录重新构建')
    if not (res / 'Notices/LICENSES/soundtouch.LGPL-2.1.txt').is_file():
        raise ValueError('缺少 SoundTouch 声明')
    info = contents / 'Info.plist'
    data = plistlib.loads(info.read_bytes())
    if data['CFBundleShortVersionString'] != '1.0.1' or data['CFBundleVersion'] != '1.0.1':
        raise ValueError('版本不匹配')
    if component == 'au':
        audio = data['AudioComponents'][0]
        if (audio['type'], audio['subtype'], audio['version']) != ('aufx', 'XOt1', 65537):
            raise ValueError('AU 标识不匹配')
        audio['tags'] = ['Effect']
        data['CFBundleIdentifier'] = 'cn.xmaudio.xmopentune.au'
    data.update(XMBuildLabel='XM-1.0.1', XMEdition='XM-Alignment',
                CFBundleGetInfoString=NAME + ' 1.0.1')
    info.write_bytes(plistlib.dumps(data))


def windows_notices(deps, dest):
    for name in ('LICENSE', 'NOTICE.txt', 'NOTICE.zh-CN.txt'):
        copy(SOURCE / name, dest / name)
    for src in (SOURCE / 'LICENSES').iterdir():
        copy(src, dest / src.name)
    for package, names in {
        'r8brain-free-src-master': ('LICENSE',),
        'onnxruntime-dml-1.24.4': ('LICENSE', 'ThirdPartyNotices.txt'),
        'microsoft.ai.directml.1.15.4': ('LICENSE-CODE.txt', 'LICENSE.txt', 'ThirdPartyNotices.txt'),
        'microsoft.direct3d.d3d12.1.619.5': ('LICENSE-CODE.txt', 'LICENSE.txt'),
    }.items():
        for name in names:
            copy(deps / 'ThirdParty' / package / name, dest / (package + '-' + name))


def windows(build, output, component):
    if component == 'vst':
        bundle = NAME + '.vst3'
        src = build / 'OpenTune_artefacts/Release/VST3' / bundle
        dst = output / 'Common Files/VST3' / bundle
        for file in ('Contents/Resources/moduleinfo.json', 'Plugin.ico', 'desktop.ini'):
            if (src / file).is_file():
                copy(src / file, dst / file)
        source = src / 'Contents/x86_64-win'
        target = dst / 'Contents/x86_64-win'
        binary = bundle
    else:
        source = build / 'OpenTuneStandalone_artefacts/Release/Standalone'
        target = output / 'XM Audio/XM Tune Pro/Standalone'
        binary = NAME + '.exe'
        copy(source / 'docs/UserGuide.html', target / 'docs/UserGuide.html')
    for file in (binary, 'OpenTuneOnnxRuntime_1_24_4.dll', 'DirectML.dll',
                 'D3D12/D3D12Core.dll', 'D3D12/D3D12SDKLayers.dll'):
        copy(source / file, target / file)
    check_models(source / 'models')
    for file in MODELS:
        copy(source / 'models' / file, target / 'models' / file)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('system', choices=('mac', 'win'))
    for key in ('build', 'deps', 'output'):
        parser.add_argument(key, type=Path)
    parser.add_argument('components', choices=tuple(MAC), nargs='+')
    args = parser.parse_args()
    if args.system == 'win' and 'au' in args.components:
        parser.error('Windows 无 AU')
    out = args.output.resolve()
    if any(p == out or p in out.parents for p in (SOURCE, args.build.resolve(), args.deps.resolve())):
        parser.error('输出须放在源码、依赖及构建目录之外')
    out.mkdir()
    if args.system == 'win':
        windows_notices(args.deps, out / 'XM Audio/XM Tune Pro/Docs/Licenses')
    else:
        mac_models(args.deps, out)
    for component in dict.fromkeys(args.components):
        if args.system == 'mac':
            mac(args.build, out, component)
        else:
            windows(args.build, out, component)


if __name__ == '__main__':
    main()
