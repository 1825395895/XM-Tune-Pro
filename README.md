# XM Tune Pro 1.0.0

[XM Tune Pro](https://github.com/1825395895/XM-Tune-Pro) 永久免费。安装、首次启动、音频处理和工程恢复均无需登录、购买或激活，也不依赖下载工具。

XM Audio 小名基于 [OpenTune](https://github.com/YuFeng926/OpenTune) 的独立改良版。公开源码用于普通 AU、VST3 和独立版。发行安装包另含未公开的插件格式和宿主集成，本仓无法完整重建发行件。没有安装程序、模型、音频素材或 SDK。

## 多声部对齐

在插件声部列表中指定参考轨与目标轨。先用「节奏对齐」匹配音块、起音和收音，手动固定点保持原位。唱同一旋律的声部还可用「旋律对齐」移动音块中心，调整力度并保留各自颤音。不同旋律的和声建议仅做节奏对齐。

| 功能 | 入口 |
| --- | --- |
| 参考与目标选择、分组和试听 | [ChoirEditor.inc](Source/Plugin/ChoirEditor.inc)、[StudioGroups.inc](Source/Plugin/StudioGroups.inc) |
| 节奏、收音及旋律计算 | [ChoirAlignment.h](Source/Plugin/ChoirAlignment.h)、[StudioRhythm.inc](Source/Plugin/StudioRhythm.inc)、[TailTiming.h](Source/Plugin/TailTiming.h) |
| 曲线优化 | [ChoirContour.h](Source/Standalone/UI/PianoRoll/ChoirContour.h) |

2026-12-31 改名为 XM Tune Pro，版本仍为 1.0.0。基于 OpenTune 1.8.13 的 XM OTKey 改良分支，包含多声部编辑、分组、按键操作、显式音高写入后的异步结果保护、过期提示清理和收音边界重复对齐修正。产品独立编号为 1.0.0。保留 XmAu / XOt1。独立版沿用改名前的设置目录，macOS 外部编辑保留旧应用查找路径。OpenTune 与 OpenDyne 在编辑器中也表示两种编辑模式。公开工程将依赖移至仓外，整理 JUCE 补丁、独立测试脚本及个别测试注释。

## 在 Apple 芯片 Mac 上构建 VST3

需要 Xcode 命令行工具、Python 3.9 以上、Git、CMake 3.22 以上和 Ninja。以下命令在源码根目录用 Bash 执行。依赖和产物放在一次性工作目录，按各自条款取得。先检查本地磁盘空间和网络访问权限。

```bash
set -eu
src="$PWD"
work=$(mktemp -d)
export XM_DEPS="$work/deps"
b="$work/build"
mkdir -p "$XM_DEPS/ThirdParty"
# 按下文准备依赖。
git -C "$XM_DEPS/JUCE-master" apply --whitespace=nowarn "$src/scripts/juce-opentune.patch"
git -C "$XM_DEPS/JUCE-master" apply "$src/scripts/xm-project-path.patch"
git clone --depth 1 --branch 2.3.2 https://codeberg.org/soundtouch/soundtouch.git "$XM_DEPS/ThirdParty/soundtouch-2.3.2"
```

单独准备外部 Resources 中的 AppIcon.png、Fonts、PianoSamples-mp3 和 UI，保持目录结构。另备 r8brain-free-src-master 至 ThirdParty，含 LICENSE。将干净的 [JUCE 8.0.12](https://github.com/juce-framework/JUCE/releases/tag/8.0.12) 核心模块及构建工具放在 `$XM_DEPS/JUCE-master`，仅需普通格式，无需其他格式专有 SDK。应用两个通用补丁。将 ONNX Runtime 1.20.0 放在 `$XM_DEPS/ThirdParty/onnxruntime-osx-universal2-1.20.0`，含 include、lib、LICENSE 和 ThirdPartyNotices.txt，或指定 `-DONNXRUNTIME_ROOT=绝对路径`。

准备以下两个外部模型，路径相对 `$XM_DEPS`。构建会将模型复制到本地插件。模型、字体和采样的再分发需单独核实。

- [FCPE 导出文件](https://raw.githubusercontent.com/KCKT0112/HachiTune/d68808c37dede264d80d2d1050dce27af34ad654/Resources/models/fcpe.onnx) 存为 `models/fcpe.onnx`，SHA-256 为 `013b507acd406de122b61ee497300ac6be082511101bc2136b886e48d9737e5d`。
- 解开 [OpenVPI 的 2025.02 声码器包](https://github.com/openvpi/vocoders/releases/download/pc-nsf-hifigan-44.1k-hop512-128bin-2025.02/pc_nsf_hifigan_44.1k_hop512_128bin_2025.02.oudep)，放到 `pc_nsf_hifigan_44.1k_ONNX/pc_nsf_hifigan_44.1k_hop512_128bin_2025.02.onnx`，SHA-256 为 `b297c0c790dbcfe6b2123d87cc20bf8718969f91ffa3170a198c8fb53686155d`。

```bash
cmake -S . -B "$b" -G Ninja -DXM_DEPS="$XM_DEPS" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_CXX_FLAGS_RELEASE="-O1 -DNDEBUG" -DOPENTUNE_BUILD_TESTS=ON
cmake --build "$b" --target OpenTunePlayHeadStateTests OpenTuneVst3ProcessorStateCodecTests OpenTuneStandaloneProcessorStateCodecTests OpenTune_VST3 -j 5
python3 Tests/CheckMacIdentity.py "$b"
ctest --test-dir "$b" -R 'PlayHeadStateTests|ProcessorStateCodecTests' --output-on-failure
```

产物在 `$b/OpenTune_artefacts/Release/VST3/`。同一配置也可构建 `OpenTuneAU_AU` 和 `OpenTuneStandalone_Standalone`。以上检查覆盖宿主标识、播放头和两类状态编解码。

## 其他目标与许可

- 程序沿用 [GNU AGPL 第 3 版](LICENSE)，保留各文件的许可标识。原作 © 2024–2026 DAYA，主力开发风语（YuFeng926 / FengYu-Mix），贡献者 Coulin9、W-MS，感谢苡柠 YiNing。JUCE 补丁涉及 Raw Material Software Limited 的模块，采用其 [AGPLv3 选项](LICENSES/JUCE.md)。另见 [原组合许可](LICENSES/LICENSE-COMBINED.txt) 和 [SoundTouch](LICENSES/soundtouch.LGPL-2.1.txt)、[光标](LICENSES/cursors.LGPL-3.0.txt) 许可文本。
- 外部依赖包括 Aleksey Vaneev 的 r8brain、SoundTouch、Microsoft ONNX Runtime。致谢 CNChTu / FCPE、PitchNet、yxlllc / RMVPE 及 OpenVPI / DiffSinger 社区。原 [中文声明](NOTICE.zh-CN.txt) 和 [英文声明](NOTICE.txt) 保留完整署名。OpenVPI 声码器权重采用 [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)，本仓库不分发权重。
