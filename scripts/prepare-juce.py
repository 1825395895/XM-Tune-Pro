"""核对 JUCE 8.0.12，在独立临时目录规范换行并应用补丁。"""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile

base = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve(strict=True)
entries = [line.split() for line in (base / 'juce.sha256').read_text().splitlines()]


def read(path):
    return path.read_bytes().replace(b'\r\n', b'\n') if path.exists() else None


def digest(data):
    return '-' if data is None else hashlib.sha256(data).hexdigest()


for _, _, name in entries:
    path = root / name
    if not name.startswith('modules/') or '..' in path.parts or path.resolve() != path:
        sys.exit('非预期路径 ' + name)
original = {name: read(root / name) for _, _, name in entries}
if all(digest(original[name]) == new for _, new, name in entries):
    sys.exit(0)
with tempfile.TemporaryDirectory() as directory:
    temp = Path(directory)
    for old, _, name in entries:
        if digest(original[name]) != old:
            sys.exit('需要干净的 JUCE 8.0.12 副本，文件不符 ' + name)
        if old != '-':
            (temp / name).parent.mkdir(parents=True, exist_ok=True)
            (temp / name).write_bytes(original[name])
    subprocess.run(['git', 'init', '-q', '--template='], cwd=temp, check=True)
    for patch in ('juce-opentune.patch', 'xm-project-path.patch'):
        subprocess.run(['git', '-c', 'core.autocrlf=false', 'apply', '--whitespace=nowarn',
                        str(base / patch)], cwd=temp, check=True)
    for _, new, name in entries:
        if digest(read(temp / name)) != new or read(root / name) != original[name]:
            sys.exit('文件校验失败 ' + name)
    for _, _, name in entries:
        (root / name).write_bytes(read(temp / name))
print('JUCE 补丁校验通过', len(entries))
