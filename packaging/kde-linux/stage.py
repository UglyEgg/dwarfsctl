#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage an exact-image KDE Linux companion; installation and qualification are separate."""
import argparse,hashlib,json,re,shlex,shutil,struct,subprocess,sys
from pathlib import Path

NAME='dwarfsctl-companion'
BUS='org.quest.entropy.dwarfsctl.Tray'
UNIT='dwarfsctl-tray.service'
SERVICE='''[Unit]
Description=DwarFSctl image integration
After=graphical-session-pre.target
PartOf=graphical-session.target

[Service]
Type=dbus
BusName=org.quest.entropy.dwarfsctl.Tray
ExecStart=/usr/bin/dwarfsctl-tray
Environment=QT_QPA_PLATFORM=wayland
KillMode=process
ExitType=main
Restart=on-failure
RestartSec=3
TimeoutStopSec=10

[Install]
WantedBy=graphical-session.target
'''

def release(path):
    result={}
    for line in path.read_text().splitlines():
        if not line or line.startswith('#'): continue
        key,sep,value=line.partition('=')
        if not sep or not re.fullmatch(r'[A-Z_]+',key): raise ValueError('invalid release record')
        words=shlex.split(value)
        if len(words)!=1: raise ValueError('invalid release value')
        result[key]=words[0]
    return result

def identity(data):
    if data.get('ID')!='kde-linux': raise ValueError('target must be KDE Linux')
    if not re.fullmatch(r'[0-9]{12}',data.get('VERSION_ID','')): raise ValueError('an exact KDE Linux image version is required')
    if data.get('SYSEXT_LEVEL'): raise ValueError('unexpected SYSEXT_LEVEL needs a new compatibility policy')
    return data['VERSION_ID']

def digest(path): return hashlib.sha256(path.read_bytes()).hexdigest()

def put(root,path,text):
    p=root/path
    p.parent.mkdir(parents=True,exist_ok=True)
    p.write_text(text)

def stage(payload,target,plugin_dir,out):
    version=identity(release(target))
    if not plugin_dir.startswith('/usr/lib/') or '..' in Path(plugin_dir).parts or not plugin_dir.endswith('/qt6/plugins'):
        raise ValueError('unsupported target Qt plugin directory')
    for file in (payload/'usr').rglob('*'):
        if file.is_file() and not file.is_symlink():
            with file.open('rb') as stream:
                header=stream.read(20)
            if header[:4]==b'\x7fELF' and (len(header)<20 or header[4:6]!=b'\x02\x01' or struct.unpack_from('<H',header,18)[0]!=62):
                raise ValueError('native companion must contain x86-64 ELF files')
    if out.resolve().is_relative_to(payload.resolve()): raise ValueError('output must be outside the input payload')
    if out.exists(): raise ValueError('output must be a new directory')
    if not (payload/'usr/bin/dwarfsctl-tray').is_file(): raise ValueError('incomplete native payload')
    candidates=list((payload/'usr/lib').glob('**/qt6/plugins'))
    if len(candidates)!=1: raise ValueError('ambiguous native Qt plugin directory')
    files=list(payload.rglob('*'))
    if any(p.is_symlink() for p in files): raise ValueError('input symlinks require explicit review')
    etcfiles=[p.relative_to(payload).as_posix() for p in files if p.is_file() and p.relative_to(payload).parts[0]!='usr']
    if sorted(etcfiles)!=['etc/dwarfs-dolphin/config.toml','etc/xdg/autostart/dwarfsctl-tray.desktop']:
        raise ValueError('unreviewed payload outside /usr')
    out.mkdir(parents=True)
    shutil.copytree(payload/'usr',out/'usr')
    old=out/candidates[0].relative_to(payload)
    new=out/plugin_dir.lstrip('/')
    if old!=new:
        new.parent.mkdir(parents=True,exist_ok=True)
        old.rename(new)
    # Use a single service authority instead of generated XDG autostart units.
    olddrop=out/'usr/lib/systemd/user/app-dwarfsctl\\x2dtray@autostart.service.d'
    if olddrop.exists(): shutil.rmtree(olddrop)
    put(out,'usr/lib/systemd/user/'+UNIT,SERVICE)
    wants=out/'usr/lib/systemd/user/graphical-session.target.wants'
    wants.mkdir(parents=True,exist_ok=True)
    (wants/UNIT).symlink_to('../'+UNIT)
    put(out,'usr/share/dbus-1/services/'+BUS+'.service',
        '[D-BUS Service]\nName='+BUS+'\nExec=/usr/bin/dwarfsctl-tray\nSystemdService='+UNIT+'\n')
    put(out,'usr/lib/extension-release.d/extension-release.'+NAME,
        'ID=kde-linux\nVERSION_ID='+version+'\nARCHITECTURE=x86-64\n')
    manifest={
        'status':'STAGED - TARGET BUILD AND DESKTOP QUALIFICATION REQUIRED',
        'target':{'ID':'kde-linux','VERSION_ID':version,'ARCHITECTURE':'x86-64'},
        'qt_plugins':plugin_dir,'input_release_sha256':digest(target),
        'payload':{str(p.relative_to(payload)):digest(p) for p in files if p.is_file()},
        'omitted_etc':etcfiles,
        'activation':'managed by the authenticated installer',
        'runtime_libraries':'target dependency checks must pass before activation',
    }
    put(out,'usr/share/dwarfsctl/companion-staging.json',json.dumps(manifest,indent=2)+'\n')
    return manifest

def preflight(extension,target,sysroot):
    manifest=json.loads((extension/'usr/share/dwarfsctl/companion-staging.json').read_text())
    current=identity(release(target))
    if manifest['target']['VERSION_ID']!=current: raise ValueError('OS version mismatch; rebuild the companion')
    expected=(extension/'usr/lib/extension-release.d'/('extension-release.'+NAME)).read_text()
    if 'VERSION_ID='+current+'\n' not in expected: raise ValueError('extension identity mismatch')
    if not (sysroot/manifest['qt_plugins'].lstrip('/')).is_dir(): raise ValueError('target Qt plugin directory is absent')
    # This is an early SONAME check, not a substitute for a target build or load test.
    libraries={p.name for root in ('usr/lib','usr/lib64') for p in (sysroot/root).rglob('*.so*') if p.is_file()}
    missing={}
    for p in (extension/'usr').rglob('*'):
        if not p.is_file() or p.is_symlink(): continue
        with p.open('rb') as f: magic=f.read(4)
        if magic!=b'\x7fELF': continue
        dynamic=subprocess.check_output(['readelf','-d',str(p)],text=True)
        deps=re.findall(r'\(NEEDED\).*?\[(.*?)\]',dynamic)
        absent=sorted(set(deps)-libraries)
        if absent: missing[str(p.relative_to(extension))]=absent
    return {'target_version':current,'missing_dependencies':missing,
            'activation_allowed':False,'runtime_qualified':False,
            'next_gate':'target-native build, symbol versions and live Plasma lifecycle tests'}

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    sub=parser.add_subparsers(dest='command',required=True)
    s=sub.add_parser('stage')
    s.add_argument('--payload',type=Path,required=True)
    s.add_argument('--os-release',type=Path,required=True)
    s.add_argument('--qt-plugins',required=True)
    s.add_argument('--output',type=Path,required=True)
    p=sub.add_parser('preflight')
    p.add_argument('--extension',type=Path,required=True)
    p.add_argument('--os-release',type=Path,required=True)
    p.add_argument('--sysroot',type=Path,required=True)
    args=parser.parse_args()
    try:
        if args.command=='stage': result=stage(args.payload,args.os_release,args.qt_plugins,args.output)
        else: result=preflight(args.extension,args.os_release,args.sysroot)
        print(json.dumps(result,indent=2))
        return 1 if result.get('missing_dependencies') else 0
    except (ValueError,OSError,subprocess.CalledProcessError) as e:
        print(str(e),file=sys.stderr)
        return 2
if __name__=='__main__': sys.exit(main())
