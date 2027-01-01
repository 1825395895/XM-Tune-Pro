"""在 macOS 上核对 VST3 的宿主名称和老工程依赖的标识。"""
import json
from pathlib import Path
import plistlib
import re
import sys


def check(actual, expected):
    if actual != expected:
        raise SystemExit(f"预期 {expected!r}，实际 {actual!r}")


root = Path(sys.argv[1]) / "OpenTune_artefacts"
name = "XM Tune Pro"
version = "1.0.1"
bundle = root / "Release" / "VST3" / (name + ".vst3") / "Contents"
info = plistlib.loads((bundle / "Info.plist").read_bytes())
for key, value in {
    "CFBundleExecutable": name,
    "CFBundleName": name,
    "CFBundleDisplayName": name,
    "CFBundleVersion": version,
    "CFBundleShortVersionString": version,
    "CFBundleIdentifier": "cn.xmaudio.xmopentune",
}.items():
    check(info[key], value)

# JUCE 的模块描述允许数组和对象末项带逗号。
text = (bundle / "Resources" / "moduleinfo.json").read_text(encoding="utf-8")
module = json.loads(re.sub(r",(?=\s*[}\]])", "", text))
for item in [module, *module["Classes"]]:
    check(item["Name"], name)
    check(item["Version"], version)
check({c["Category"]: c["CID"] for c in module["Classes"]}, {
    "Audio Module Class": "ABCDEF019182FAEB586D4175584F7431",
    "Component Controller Class": "ABCDEF011234ABCD586D4175584F7431",
})

defs = (root / "JuceLibraryCode" / "Release" / "Defs.txt").read_text(encoding="utf-8")
for setting in (
    "JucePlugin_ManufacturerCode=0x586d4175",
    "JucePlugin_PluginCode=0x584f7431",
):
    check(setting in defs.split(";"), True)
print(name, version, "宿主名称、版本、VST3 标识通过")
