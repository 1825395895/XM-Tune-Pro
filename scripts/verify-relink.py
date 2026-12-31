"""仅在受信任的 macOS Release Ninja 构建目录验证替换 SoundTouch，不覆盖产物。"""
import json, os, shlex, subprocess, sys, tempfile
from pathlib import Path
build=Path(sys.argv[1]).resolve()
os.chdir(build)
commands=json.loads(Path('compile_commands.json').read_text())
def run(args):
    return subprocess.check_output(args,stderr=subprocess.PIPE)
for target in sys.argv[2:]:
    lines=run(['ninja','-t','commands',target]).decode().splitlines()
    steps=[shlex.split(part) for line in lines if 'SharedCode.a' in line for part in line.split(' && ')]
    link=next(t for t in steps if t and t[0].endswith('/c++') and '-o' in t and '/Contents/MacOS/' in t[t.index('-o')+1])
    lib=next(t for t in link if t.endswith('_SharedCode.a'))
    ar=next(t for t in steps if len(t)>2 and t[1]=='qc' and t[2]==lib)
    objs=[o for o in ar[3:] if '/source/SoundTouch/' in o]
    assert len(objs)==12 and all(o.endswith('.o') for o in ar[3:])
    source=Path(__file__).resolve().parents[1]/'ThirdParty/soundtouch-2.3.2'
    with tempfile.TemporaryDirectory() as name:
        root=Path(name)
        marker='XM_ST_RELINK_CHECK_232'
        replacements=[]
        for obj in objs:
            cmd=next(shlex.split(x['command']) for x in commands if obj in x['command'] and Path(x['file']).name+'.o'==Path(obj).name)
            assert cmd[0].endswith('/c++') and cmd[-4:-1]==['-o',obj,'-c']
            old=Path(cmd[-1])
            original=source/'source/SoundTouch'/old.name
            assert original.read_bytes()==old.read_bytes()
            flags=[v.replace(str(old.parents[2]/'include'),str(source/'include')) for v in cmd[:-4]]
            new=original
            if original.name=='SoundTouch.cpp':
                text=original.read_text().replace('SOUNDTOUCH_VERSION;', 'SOUNDTOUCH_VERSION "-'+marker+'";')
                assert marker in text
                new=root/'SoundTouch.cpp'
                new.write_text(text)
            replacements.append(str(root/Path(obj).name))
            run(flags+['-I',str(original.parent),'-o',replacements[-1],'-c',str(new)])
        other=[o for o in ar[3:] if o not in objs]
        run(['/usr/bin/libtool','-static','-o',str(root/'application.a'),*other])
        link[link.index('-o')+1]=str(root/'check')
        i=link.index(lib)
        link[i:i+1]=[str(root/'application.a')]+replacements
        run(link)
        arches=run(['lipo','-archs',str(root/'check')]).decode().split()
        for arch in arches:
            part=root/'check'
            if len(arches)>1:
                part=root/arch
                run(['lipo',str(root/'check'),'-thin',arch,'-output',str(part)])
            assert marker.encode() in part.read_bytes()
        print(target,arches,len(other),len(objs),'已验证替换标记',flush=True)
