# XM Tune Pro · macOS 1.0.1 / Windows 1.0.0

[XM Tune Pro](https://github.com/1825395895/XM-Tune-Pro) 永久免费。

XM Audio 小名基于 [OpenTune](https://github.com/YuFeng926/OpenTune) 的独立改良版。公开源码用于普通 AU、VST3 和独立版。发行安装包另含未公开的插件格式和宿主集成，本仓无法完整重建发行件。没有安装程序、模型、音频素材或 SDK。

## 多声部对齐

在插件声部列表中指定参考轨与目标轨。先用「节奏对齐」匹配音块、起音和收音，手动固定点保持原位。唱同一旋律的声部还可用「旋律对齐」移动音块中心，调整力度并保留各自颤音。不同旋律的和声建议仅做节奏对齐。

| 功能 | 入口 |
| --- | --- |
| 参考与目标选择、分组和试听 | [ChoirEditor.inc](Source/Plugin/ChoirEditor.inc)、[StudioGroups.inc](Source/Plugin/StudioGroups.inc) |
| 节奏、收音及旋律计算 | [ChoirAlignment.h](Source/Plugin/ChoirAlignment.h)、[StudioRhythm.inc](Source/Plugin/StudioRhythm.inc)、[TailTiming.h](Source/Plugin/TailTiming.h) |
| 曲线优化 | [ChoirContour.h](Source/Standalone/UI/PianoRoll/ChoirContour.h) |

2026-12-31 改名为 XM Tune Pro。基于 OpenTune 1.8.13 的 XM OTKey 改良分支，包含多声部编辑、分组、按键操作、显式音高写入后的异步结果保护、过期提示清理和收音边界重复对齐修正。更名时产品独立编号为 1.0.0。保留 XmAu / XOt1。独立版沿用改名前的设置目录，macOS 外部编辑保留旧应用查找路径。OpenTune 与 OpenDyne 在编辑器中也表示两种编辑模式。公开工程将依赖移至仓外，整理 JUCE 补丁、独立测试脚本及个别测试注释。

## macOS 1.0.1 的共享模型

普通 AU、VST3 和独立版共用一份模型。两份权重与 1.0.0 相同，只改变部署位置与校验方式。运行时仅从 `/Library/Application Support/XM Audio/XM Tune Pro/Models/1.0.1` 读取 `fcpe.onnx`（43,340,548 字节）和 `hifigan.onnx`（56,616,643 字节）。从 `XM Audio` 至版本目录的各级目录需为 root:wheel、0755，文件为 root:wheel、0644，不得使用链接。缺失、权限异常或摘要不匹配时请修复安装，程序不会改读旧包、工作目录或用户目录。旧版仍依赖组件内的模型，升级或回退请保留完整原组件，勿单独删改其资源。

## 在 Apple 芯片 Mac 上构建 AU、VST3 和独立版

需要 Xcode 命令行工具、Python 3.9 以上、Git、CMake 3.22 以上和 Ninja。以下命令在源码根目录用 Bash 执行。依赖和产物放在一次性工作目录，按各自条款取得。先检查本地磁盘空间和网络访问权限。

```bash
set -eu
src="$PWD"
work=$(mktemp -d)
export XM_DEPS="$work/deps"
b="$work/build"
mkdir -p "$XM_DEPS/ThirdParty"
# 按下文准备外部依赖后校验资源并应用补丁。
(cd "$XM_DEPS" && shasum -a 256 -c "$src/scripts/resources.sha256")
python3 scripts/prepare-juce.py "$XM_DEPS/JUCE-master"
```

按 [资源清单](scripts/resources.sha256) 单独取得 OpenTune 上游公开资源，保持目录结构。另备 r8brain-free-src-master 至 ThirdParty，含 LICENSE。将干净的 [JUCE 8.0.12](https://github.com/juce-framework/JUCE/releases/tag/8.0.12) 核心模块及构建工具放在 `$XM_DEPS/JUCE-master`，仅需普通格式，无需其他格式专有 SDK。准备脚本校验并应用两个补丁。将 ONNX Runtime 1.20.0 放在 `$XM_DEPS/ThirdParty/onnxruntime-osx-universal2-1.20.0`，含 include、lib、LICENSE 和 ThirdPartyNotices.txt，或指定 `-DONNXRUNTIME_ROOT=绝对路径`。

准备以下两个外部模型，路径相对 `$XM_DEPS`。Mac 编译不嵌入模型，暂存时才需要这两个输入。模型、字体和采样的再分发需单独核实。

- [FCPE 导出文件](https://raw.githubusercontent.com/KCKT0112/HachiTune/d68808c37dede264d80d2d1050dce27af34ad654/Resources/models/fcpe.onnx) 存为 `models/fcpe.onnx`，SHA-256 为 `013b507acd406de122b61ee497300ac6be082511101bc2136b886e48d9737e5d`。
- 按 ZIP 解开 [OpenVPI 的 2025.02 声码器包](https://github.com/openvpi/vocoders/releases/download/pc-nsf-hifigan-44.1k-hop512-128bin-2025.02/pc_nsf_hifigan_44.1k_hop512_128bin_2025.02.oudep)，将包内的 ONNX 文件放到 `pc_nsf_hifigan_44.1k_ONNX/pc_nsf_hifigan_44.1k_hop512_128bin_2025.02.onnx`，SHA-256 为 `b297c0c790dbcfe6b2123d87cc20bf8718969f91ffa3170a198c8fb53686155d`。

```bash
cmake -S . -B "$b" -G Ninja -DXM_DEPS="$XM_DEPS" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG" -DOPENTUNE_BUILD_TESTS=ON
cmake --build "$b" --target OpenTunePlayHeadStateTests OpenTuneVst3ProcessorStateCodecTests OpenTuneStandaloneProcessorStateCodecTests OpenTune_VST3 OpenTuneAU_AU OpenTuneStandalone_Standalone -j 5
python3 Tests/CheckMacIdentity.py "$b"
ctest --test-dir "$b" -R 'PlayHeadStateTests|ProcessorStateCodecTests' --output-on-failure
```

产物分别位于 `$b` 下的 `OpenTuneAU_artefacts/Release/AU/`、`OpenTune_artefacts/Release/VST3/` 和 `OpenTuneStandalone_artefacts/Release/Standalone/`。以上检查覆盖宿主标识、播放头和两类状态编解码。

## 替换和重新链接 SoundTouch

2027-01-01 署名修订沿用产品版本和历史标识，在关于页补充库版权、许可和源码入口。包含 Olli Parviainen 的 [SoundTouch 2.3.2](ThirdParty/soundtouch-2.3.2) 所用头文件和实现，依据 LGPL 2.1 或更新版本。保持浮点采样接口，在源码副本中修改库，然后重新构建。例如沿用上述环境，在复制与配置之间编辑副本。

```bash
cp -R ThirdParty/soundtouch-2.3.2 "$work/modified"
cmake -S . -B "$work/relink" -G Ninja -DXM_DEPS="$XM_DEPS" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DSOUNDTOUCH_DIR="$work/modified"
cmake --build "$work/relink" --target OpenTune_VST3 -j 4
```

可先在自己生成且可信的未改库 macOS Release Ninja 目录运行 `python3 scripts/verify-relink.py "$b" OpenTune_VST3`。脚本临时替换 12 个对象并核验新链接产物中的标记，不改原产物。macOS 工程将声明放在各目标的 Contents/Resources/Notices，另备的运行库目录也须包含 LICENSE 和 ThirdPartyNotices.txt。Windows 暂存脚本会归集 Docs/Licenses。此处未包含安装器、生产签名和其他格式适配，不能据此复现全部发行件。

## 桌面构建及安装控制

[构建脚本](scripts/build-desktop.py) 使用全新 Ninja 目录，按所选组件检查 12 个 SoundTouch 实现文件的实际编译路径。参数 `vst`、`au`、`app` 分别对应 VST3、AU 和独立版。macOS 默认当前架构，添加 `--universal` 构建 x86_64 和 arm64，目标系统最低为 macOS 12。测试目标另用前面的 CMake 命令。

```bash
# 复用上文的三件产物。单独构建时可改用以下两行。
# b="$work/mac"
# python3 scripts/build-desktop.py "$XM_DEPS" "$b" vst au app -j 4
python3 scripts/stage.py mac "$b" "$XM_DEPS" "$work/root" vst au app
python3 scripts/install-control.py mac "$work/root"
(cd "$work/root" && shasum -a 256 -c ../root.sha256)
```

暂存脚本将声码器改名为 `hifigan.onnx`，把两个文件各复制一次到 `$work/root` 下对应的共享路径并核对 SHA-256。暂存不改变所有者，运行前需由管理员在测试系统按上面的路径、属主和权限部署共享文件。仅暂存无法启用推理。

暂存目录按 Applications、Library/Audio/Plug-Ins/VST3 和 Library/Audio/Plug-Ins/Components 布局，更新 AU 标识。控制脚本用 pkgbuild 分析生成 root.plist 与 root.sha256。组件不自动重定位，采用 upgrade，版本和兼容性需在安装前单独检查。暂存过程中修改了元数据，不保留原有签名有效性的假设。无需运行安装器即可检查这些输出。

### Windows x64 1.0.0

复现现有 Windows 版请使用[对应源码快照](https://github.com/1825395895/XM-Tune-Pro/tree/9563d689e9e3a06dd3538d7075d8f8d9122c13b7)。Windows 仍将模型放在各自模块旁的 `models` 目录，以上 Mac 共享目录和版本变更不适用。

在 Visual Studio x64 原生工具命令行准备 MSVC 19.44、Windows SDK 10.0.26100.0、CMake 3.31、Ninja 1.11 和 Python 3.13。沿用前述资源、JUCE 补丁、r8brain 和两个模型。将以下包解压到 `XM_DEPS` 的 ThirdParty 子目录，保留所列目录及各包原始许可。

|依赖|目录|关键文件或子目录|
|---|---|---|
|[ONNX Runtime CPU](https://github.com/microsoft/onnxruntime/releases/tag/v1.24.4) Windows x64|onnxruntime-win-x64-1.24.4|include/onnxruntime_cxx_api.h|
|[Microsoft.ML.OnnxRuntime.DirectML](https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime.DirectML/1.24.4)|onnxruntime-dml-1.24.4|build/native/include、runtimes/win-x64/native|
|[Microsoft.AI.DirectML](https://www.nuget.org/packages/Microsoft.AI.DirectML/1.15.4)|microsoft.ai.directml.1.15.4|include、bin/x64-win|
|[Microsoft.Direct3D.D3D12](https://www.nuget.org/packages/Microsoft.Direct3D.D3D12/1.619.5)|microsoft.direct3d.d3d12.1.619.5|build/native|

以下命令在源码根目录的 cmd.exe 运行，预先设置 `XM_DEPS`、`WORK` 指向仓外依赖和工作目录，`ST` 指向自行修改且保留相同接口和目录结构的 SoundTouch 源码副本。只构建原库时省略最后一行。

```bat
python scripts/build-desktop.py "%XM_DEPS%" "%WORK%\base" vst app -j 1
python scripts/stage.py win "%WORK%\base" "%XM_DEPS%" "%WORK%\layout" vst app
python scripts/install-control.py win "%WORK%\layout"
python scripts/build-desktop.py "%XM_DEPS%" "%WORK%\relinked" vst app --soundtouch "%ST%" -j 1
```

Windows 不需要演示工程和音频。VST3 在 Common Files/VST3，独立版在 XM Audio/XM Tune Pro/Standalone。只选一个组件时也暂存 Docs/Licenses。layout.inc 是 Inno Setup 6 的 [Files] 输入，源目录设为 layout 的父目录，`{app}` 指向程序目录下的 XM Audio\XM Tune Pro。布局文件按实际内容计算 SHA-256，同名同摘要的运行库和模型复用输入。安装说明和安装器自身许可由实际打包方提供。若修改 SoundTouch，使用新构建目录重新暂存，记录原文件及替换文件的摘要，检查新库逻辑是否生效。

[暂存](scripts/stage.py) 和 [安装控制](scripts/install-control.py) 只在新目录及其旁生成文件，不写系统目录。发行侧另外检查现有组件、旧名 XM OpenTune、版本和文件指纹，遇到未知或重复组件时停止。确认旧件后备份旧路径并保留恢复途径。这里不含历史发行件指纹、生产收据、自动迁移、发行安装器或签发流程。使用其他来源或修改资源时应相应调整输入清单并重新检查许可。

## 其他目标与许可

- 程序沿用 [GNU AGPL 第 3 版](LICENSE)，保留各文件的许可标识。原作 © 2024–2026 DAYA，主力开发风语（YuFeng926 / FengYu-Mix），贡献者 Coulin9、W-MS，感谢苡柠 YiNing。JUCE 补丁涉及 Raw Material Software Limited 的模块，采用其 [AGPLv3 选项](LICENSES/JUCE.md)。另见 [原组合许可](LICENSES/LICENSE-COMBINED.txt) 和 [SoundTouch](LICENSES/soundtouch.LGPL-2.1.txt)、[光标](LICENSES/cursors.LGPL-3.0.txt) 许可文本。
- 外部依赖包括 Aleksey Vaneev 的 r8brain、Microsoft ONNX Runtime。致谢 CNChTu / FCPE、PitchNet、yxlllc / RMVPE 及 OpenVPI / DiffSinger 社区。原 [中文声明](NOTICE.zh-CN.txt) 和 [英文声明](NOTICE.txt) 保留完整署名。OpenVPI 声码器权重采用 [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)，本仓库不分发权重。
- [OpenTune 素材说明](https://github.com/YuFeng926/OpenTune/blob/8b2f7497b4f7cdeb6f56273d5af99314cdb3716b/Resources/About/credits.md) 分列 HONOR 字体与琴键试听采样，后者注明需逐项核实。光标来源和加工说明见 [LGPL 文本前言](LICENSES/cursors.LGPL-3.0.txt)。[资源清单](scripts/resources.sha256) 覆盖固定快照中的 88 项试听音、21 张光标、3 张图集、字体和应用图标。摘要供版本比对，未包含素材本体、原始录音出处或绘图工程。第三方内容适用各自声明，参见 [FCPE](LICENSES/FCPE-MIT.txt)、[VST3](LICENSES/VST3-MIT.txt)、[ASIO](LICENSES/ASIO-原声明.txt)、[GPLv3](LICENSES/GPL-3.0.txt) 及 [CC BY-NC-SA 4.0](LICENSES/CC-BY-NC-SA-4.0.txt)。
