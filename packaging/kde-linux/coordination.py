#!/usr/bin/env python3
"""Exact-image pre-staging and OS handoff; no companion network requests."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import signal
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import time

SYSUPDATE='/usr/lib/systemd/systemd-sysupdate'
BOOTCTL='/usr/bin/bootctl'
MSTACK=Path('/system/etc.mstack.v')
NATIVE_NOTIFY='/run/systemd/sysupdate/notify/etc-mstack-prepare.socket'
EFI_ONESHOT=Path('/sys/firmware/efi/efivars/LoaderEntryOneShot-4a67b082-0a4c-41cf-b6c7-440b29bb8c4f')
METHOD='io.systemd.SysUpdate.Notify.OnCompletedUpdate'
SOCKET_UNIT='''[Unit]
Description=Observe OS updates for DwarFSctl readiness
[Socket]
ListenStream=/run/systemd/sysupdate/notify/dwarfsctl-companion.socket
SocketMode=0600
Accept=yes
MaxConnections=4
[Install]
WantedBy=sockets.target
'''
NOTIFY_UNIT='''[Unit]
Description=Record DwarFSctl OS update event
[Service]
ExecStart=/usr/bin/python3 -I /var/lib/dwarfsctl-companion/control/manager.py notify-os
StandardInput=socket
StandardOutput=socket
StandardError=journal
RuntimeMaxSec=10
TimeoutStopSec=2
MemoryMax=64M
TasksMax=16
'''
RECONCILE_UNIT='''[Unit]
Description=Check DwarFSctl readiness after an OS update
ConditionDirectoryNotEmpty=/var/lib/dwarfsctl-companion/os-events
[Service]
Type=oneshot
ExecStart=/usr/bin/python3 -I /var/lib/dwarfsctl-companion/control/manager.py reconcile-os
TimeoutStartSec=40
TimeoutStopSec=5
MemoryMax=128M
TasksMax=32
Nice=10
'''
TIMER_UNIT='''[Unit]
Description=Reconcile coalesced DwarFSctl OS update events
[Timer]
OnBootSec=15
OnUnitInactiveSec=30
Unit=dwarfsctl-companion-os-reconcile.service
[Install]
WantedBy=timers.target
'''


def units(m):
    return [(m.SYSTEM_DIRECTORY/'dwarfsctl-companion-os-notify.socket',SOCKET_UNIT,'sockets.target.wants'),
            (m.SYSTEM_DIRECTORY/'dwarfsctl-companion-os-notify@.service',NOTIFY_UNIT,None),
            (m.SYSTEM_DIRECTORY/'dwarfsctl-companion-os-reconcile.service',RECONCILE_UNIT,None),
            (m.SYSTEM_DIRECTORY/'dwarfsctl-companion-os-reconcile.timer',TIMER_UNIT,'timers.target.wants')]


def version(m,value):
    m.require(isinstance(value,str) and re.fullmatch(r'[0-9]{12}',value),'Invalid OS version')
    return value


def command(args,timeout=20):
    """Terminate only this invocation's process group on timeout or cancellation."""
    process=subprocess.Popen(args,stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                             start_new_session=True,env={**os.environ,'SYSTEMD_PAGER':'cat','LC_ALL':'C'})
    try:
        out,err=process.communicate(timeout=timeout)
    except (subprocess.TimeoutExpired,KeyboardInterrupt):
        try:os.killpg(process.pid,signal.SIGTERM)
        except ProcessLookupError:pass
        try:process.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            try:os.killpg(process.pid,signal.SIGKILL)
            except ProcessLookupError:pass
            process.communicate(timeout=3)
        raise
    if process.returncode:
        raise ValueError('OS operation failed (%s): %s' % (Path(args[0]).name,err.decode(errors='replace')[-1000:]))
    return out


def regular_root(m,path):
    info=path.lstat()
    m.require(stat.S_ISREG(info.st_mode) and info.st_uid==0 and not info.st_mode&0o022 and info.st_size>0,
              'OS resource is not a protected regular file: '+str(path))


def image_record(m,image):
    image=version(m,image)
    d=m.load_json(command([SYSUPDATE,'--offline','--json=short','list',image]))
    m.require(d.get('version')==image and d.get('installed') is True and
              not any(d.get(n) for n in ('partial','incomplete','obsolete')),'OS image is not completely installed')
    entries=m.load_json(command([BOOTCTL,'--json=short','list']))
    pattern=r'kde-linux_'+image+r'(?:\+[0-9]+(?:-[0-9]+)?)?\.efi'
    candidates=[e for e in entries if e.get('version')==image and e.get('type')=='type2' and
                re.fullmatch(pattern,e.get('id','')) and e.get('profile',0)==0]
    m.require(len(candidates)==1,'OS boot entry is absent or ambiguous')
    entry=candidates[0]
    m.require(entry.get('path')=='/boot/EFI/Linux/'+entry['id'],'Unexpected OS boot resource')
    expected={'/system/kde-linux_'+image+'.erofs','/system/kde-linux_'+image+'.erofs.caibx',entry['path']}
    m.require({r.get('path') for r in d.get('contents',[])}==expected and
              all(r.get('type')=='regular-file' for r in d['contents']),'OS resource layout needs review')
    for name in expected:regular_root(m,Path(name))
    return {'image':image,'entry':entry['id'],'resources':sorted(expected)}


def qualified(m,image,selected_release=None):
    image=version(m,image);state=m.catalog()
    m.require(state.get('enabled') is True,'Integration is removed')
    choices=state['images'].get(image,[]);m.require(bool(choices),'No staged companion for this OS image')
    release=selected_release or choices[0]
    m.require(release in choices and re.fullmatch(r'[a-f0-9]{64}',release),'Invalid staged/selected release')
    root=m.BASE/'releases'/release
    m.verify_signature(root,m.CONTROL/'release-key.asc')
    raw=m.read_limited(root/'manifest.json',1024*1024);manifest=m.load_json(raw);m.validate_manifest(manifest)
    target={'ID':'kde-linux','VERSION_ID':image,'ARCHITECTURE':'x86-64'}
    m.require(m.digest(raw)==release and manifest['target']==target,'Staged companion target changed')
    m.check_tree(root,manifest)
    record=state.get('qualifications',{}).get(release)
    m.require(isinstance(record,dict) and record.get('target')==target,'Companion needs qualified update staging')
    m.require(isinstance(record.get('sha256'),str) and re.fullmatch(r'[a-f0-9]{64}',record['sha256']),
              'Invalid qualification reference')
    attestation=m.BASE/'attestations'/record['sha256']
    q=m.read_limited(attestation/'qualification.json',1024*1024)
    m.require(m.digest(q)==record.get('sha256'),'Stored qualification changed')
    updates=m.module('updates');updates.trust=m.trust
    updates.qualification(q,m.read_limited(attestation/'qualification.asc',128*1024),
        m.read_limited(m.CONTROL/'release-key.asc',128*1024),
        {'target':target,'release':release,'generation':record['generation']},manifest)
    return {'release':release,'generation':record['generation'],'target':target}


def own_units(m,root=Path('/etc')):
    items=[('systemd/system/dwarfsctl-companion-select.service',m.SYSTEM_UNIT,'sysinit.target.wants'),
           ('systemd/user/dwarfsctl-companion-session.service',m.USER_UNIT,'graphical-session.target.wants')]
    items += [('systemd/system/'+p.name,text,wants) for p,text,wants in units(m)]
    return [(root/name,text,wants) for name,text,wants in items]


def check_units(m,root=Path('/etc'),write=False):
    specs=own_units(m,root)
    # Preflight the complete batch, preserving foreign state before any writes.
    for path,text,wants in specs:
        for parent in path.parents:
            if parent==root.parent:break
            m.require(not parent.is_symlink() and (not parent.exists() or parent.is_dir()),'Unsafe unit parent')
        present=os.path.lexists(path)
        m.require((write and not present) or (present and not path.is_symlink() and path.is_file() and
                  path.read_bytes()==text.encode()),'Missing or foreign startup unit: '+path.name)
        if wants:
            link=path.parent/wants/path.name
            m.require(not link.parent.is_symlink(),'Unsafe startup link parent')
            m.require((write and not os.path.lexists(link)) or
                      (link.is_symlink() and os.readlink(link)=='../'+path.name),'Missing or foreign startup link: '+path.name)
    if write:
        for path,text,wants in specs:
            if not path.exists():m.atomic(path,text.encode())
            if wants:
                link=path.parent/wants/path.name;link.parent.mkdir(parents=True,exist_ok=True)
                if not link.is_symlink():link.symlink_to('../'+path.name);m.sync_dir(link.parent)


def enroll_worker(m,image):
    """Inspect/enroll an inactive retained /etc view in a private mount namespace."""
    m.require(os.geteuid()==0,'Administrator authentication is required')
    image=version(m,image);m.require(image!=m.identity()['VERSION_ID'],'Do not remount the active configuration')
    qualified(m,image);image_record(m,image)
    stack=MSTACK/('etc_'+image+'.mstack')
    retained=os.path.lexists(stack)
    if retained:
        m.require(stack.is_dir() and not stack.is_symlink(),'Unsafe retained OS configuration')
        layers=sorted(p.name for p in stack.glob('layer@*'))
        m.require(layers==['layer@0'] and (stack/'layer@0').is_symlink() and
                  os.readlink(stack/'layer@0')=='/sysusr/usr/share/factory/etc','Unreviewed configuration stack layout')
        for p in [stack/'rw',stack/'rw/data',stack/'rw/work']:
            s=p.lstat();m.require(stat.S_ISDIR(s.st_mode) and s.st_uid==0 and not s.st_mode&0o022,'Unsafe configuration storage')
    temporary=Path(tempfile.mkdtemp(prefix='dwarfsctl-os-etc-'));osroot=temporary/'os';view=temporary/'etc'
    osroot.mkdir();view.mkdir();mounted=[]
    try:
        command(['/usr/bin/mount','-t','erofs','-o','ro,loop','/system/kde-linux_'+image+'.erofs',str(osroot)])
        mounted.append(osroot)
        observed=m.release(osroot/'usr/lib/os-release')
        m.require(observed.get('ID')=='kde-linux' and observed.get('VERSION_ID')==image and
                  observed.get('IMAGE_VERSION')==image and observed.get('VARIANT_ID')=='testing' and
                  not observed.get('SYSEXT_LEVEL'),'Retained OS content differs from qualified target/policy')
        factory=osroot/'usr/share/factory/etc';m.require(factory.is_dir(),'No target factory configuration')
        if retained:
            options='lowerdir='+str(factory)+',upperdir='+str(stack/'rw/data')+',workdir='+str(stack/'rw/work')+',userxattr,index=off,metacopy=off,redirect_dir=nofollow'
            command(['/usr/bin/mount','-t','overlay','overlay','-o',options,str(view)]);mounted.append(view)
            check_units(m,view,write=True);check_units(m,view)
        # Check future base collisions without treating the running companion as its base.
        manifest=m.load_json((m.BASE/'releases'/qualified(m,image)['release']/'manifest.json').read_bytes())
        m.conflicts(manifest,sysroot=osroot)
        return {'configuration':'enrolled-retained' if retained else 'verified-unmaterialized','image':image}
    finally:
        for mount in reversed(mounted):
            subprocess.run(['/usr/bin/umount',str(mount)],capture_output=True,timeout=10)
        # Never recursively clean a mountpoint, including on cleanup failure.
        for p in (view,osroot,temporary):
            try:p.rmdir()
            except OSError:pass


def configuration(m,image):
    if image==m.identity()['VERSION_ID']:
        check_units(m)
        preferred=qualified(m,image)
        manifest=m.load_json((m.BASE/'releases'/preferred['release']/'manifest.json').read_bytes())
        previous=m.selected_manifest()
        if previous:m.check_tree(m.EXT,previous)
        m.conflicts(manifest,previous)
        return {'configuration':'enrolled-current','image':image}
    data=command(['/usr/bin/unshare','--mount','--propagation','private','/usr/bin/python3','-I',
                 str(m.CONTROL/'coordination.py'),'--enroll-worker',image],timeout=30)
    result=m.load_json(data)
    if result['configuration']=='enrolled-retained':return result
    # The native initrd helper will snapshot this specific origin on first boot.
    origin=m.release(MSTACK/('origin-for_'+image+'.os-release'))
    current=m.identity();m.require(origin.get('ID')==current['ID'] and
        origin.get('VERSION_ID')==current['VERSION_ID'] and origin.get('IMAGE_VERSION')==current['VERSION_ID'] and
        origin.get('VARIANT_ID')=='testing',
        'Future configuration has no verified running origin')
    check_units(m)
    return {'configuration':'inherits-enrolled-origin','origin':current['VERSION_ID'],'image':image}


def readiness(m,image,prepare_origin=False):
    version(m,image)
    try:
        q=qualified(m,image);record=image_record(m,image)
        if prepare_origin and image!=m.identity()['VERSION_ID']:
            command(['/usr/bin/varlinkctl','--timeout=10','call',NATIVE_NOTIFY,METHOD,
                     json.dumps({'version':image})])
        config=configuration(m,image)
        return {'image':image,'ready':True,**q,**record,**config}
    except (m.Refused,m.trust.Refused,ValueError,OSError,KeyError,TypeError,subprocess.SubprocessError) as error:
        return {'image':image,'ready':False,'reason':str(error)[:1000]}


def oneshot(m):
    if not EFI_ONESHOT.exists():return ''
    raw=m.read_limited(EFI_ONESHOT,4096)
    m.require(len(raw)>=4,'Invalid one-shot boot variable')
    return raw[4:].decode('utf-16-le').rstrip('\0')


def journal(m,data):
    m.save(m.BASE/'os-transition.json',data)


def boot_id():
    return Path('/proc/sys/kernel/random/boot_id').read_text().strip()


def coordinate(m,directory,image):
    m.require(os.geteuid()==0,'Administrator authentication is required')
    source=m.identity()['VERSION_ID'];image=version(m,image)
    m.require(image>source,'Use explicit OS rollback for an older image')
    image_record(m,source);check_units(m)
    before=oneshot(m)
    m.require(not before or re.fullmatch('kde-linux_'+image+r'(?:\+[0-9]+(?:-[0-9]+)?)?\.efi',before),
              'An existing one-shot boot choice needs review')
    updates=m.module('updates');updates.trust=m.trust
    stages=updates.prepare_transition(m,directory,image)
    fallback=readiness(m,source);m.require(fallback['ready'],'Fallback is not ready: '+fallback.get('reason',''))
    transaction={'schema':1,'source':source,'target':image,'fallback':source,'release':stages[image]['release'],
                 'phase':'companion-staged','boot_id':boot_id()}
    journal(m,transaction)
    try:
        try:image_record(m,image);acquired=False
        except (m.Refused,ValueError,OSError,subprocess.SubprocessError):
            transaction['phase']='acquiring-os';journal(m,transaction)
            command([SYSUPDATE,'--verify=yes','acquire',image],timeout=1800);acquired=True
        transaction.update(phase='installing-os',acquired=acquired);journal(m,transaction)
        command([SYSUPDATE,'--verify=yes','--offline','update',image],timeout=300)
        target=readiness(m,image,prepare_origin=True)
        fallback=readiness(m,source)
        m.require(target['ready'],'Target is not ready: '+target.get('reason',''))
        m.require(fallback['ready'],'Fallback changed during update')
        m.require(oneshot(m)==before,'One-shot boot choice changed during preparation')
        transaction.update(phase='handoff-pending',entry=target['entry']);journal(m,transaction)
        command([BOOTCTL,'set-oneshot',target['entry']])
        m.require(oneshot(m)==target['entry'],'OS one-shot selection did not persist')
        transaction['phase']='ready-for-restart';journal(m,transaction)
        return {**transaction,'restart_required':True,'reboot_requested':False}
    except BaseException as error:
        transaction.update(phase='interrupted' if isinstance(error,KeyboardInterrupt) else 'failed',reason=str(error)[:1000])
        journal(m,transaction)
        raise


def rollback(m,image=None):
    previous=m.load_json((m.BASE/'os-transition.json').read_bytes())
    remember_completion(previous)
    image=version(m,image or previous['fallback'])
    m.require(image!=m.identity()['VERSION_ID'],'Already running the rollback target')
    target=readiness(m,image);m.require(target['ready'],'Rollback target is not ready: '+target.get('reason',''))
    before=oneshot(m);m.require(not before or before==target['entry'],'A different one-shot boot choice needs review')
    previous.update(phase='rollback-handoff-pending',rollback=image,entry=target['entry'],rollback_boot_id=boot_id());journal(m,previous)
    command([BOOTCTL,'set-oneshot',target['entry']]);m.require(oneshot(m)==target['entry'],'Rollback selection did not persist')
    previous['phase']='rollback-ready';journal(m,previous)
    return {**previous,'restart_required':True,'reboot_requested':False}


def remember_completion(transaction):
    # Older journals recorded confirmed completion only in their phase. Keep
    # that historical fact when a later app update changes the active release.
    if transaction.get('phase')=='target-active':
        transaction.setdefault('completed_release',transaction.get('release'))


def observe_boot(m,selected,activation=False):
    path=m.BASE/'os-transition.json'
    if not path.exists():return
    transaction=m.load_json(m.read_limited(path,16384));running=m.identity()['VERSION_ID']
    remember_completion(transaction)
    if running==transaction.get('rollback') and transaction.get('phase') in ('rollback-handoff-pending','rollback-ready','rollback-selected','rollback-not-activated','rolled-back','rollback-integration-paused'):
        phase=('rolled-back' if activation else 'rollback-selected') if selected.get('available') else 'rollback-integration-paused'
    elif running==transaction.get('target'):
        if transaction.get('phase') in ('rollback-handoff-pending','rollback-ready'):
            if transaction.get('rollback_boot_id')==boot_id():return
            transaction.update(phase='rollback-not-activated',observed_boot_id=boot_id());journal(m,transaction)
            return
        if transaction.get('phase')=='rollback-not-activated':return
        expected=transaction.get('release')
        completed=bool(expected) and transaction.get('completed_release')==expected
        matches=selected.get('available') and (selected.get('release')==expected or completed)
        phase=('target-active' if activation else 'target-selected') if matches else 'target-integration-paused'
    else:return
    if phase=='target-active':
        transaction['completed_release']=transaction['release']
    if phase in ('target-active','rolled-back'):
        transaction['active_release']=selected['release']
    else:
        transaction.pop('active_release',None)
    transaction.update(phase=phase,observed_boot_id=boot_id());journal(m,transaction)
    if not activation:enqueue(m,running)


def enqueue(m,image):
    image=version(m,image);root=m.BASE/'os-events';root.mkdir(mode=0o700,exist_ok=True)
    m.require(not root.is_symlink(),'Unsafe OS event directory')
    m.require((root/(image+'.json')).exists() or len(list(root.iterdir()))<64,'OS event limit reached')
    m.save(root/(image+'.json'),{'schema':1,'image':image})


def reconcile(m):
    events=m.BASE/'os-events';results={}
    if not events.exists():return {'images':results}
    for path in sorted(events.iterdir())[:64]:
        m.require(re.fullmatch(r'[0-9]{12}\.json',path.name),'Unexpected OS event')
        image=path.stem
        results[image]=readiness(m,image,prepare_origin=True)
        if image==m.identity()['VERSION_ID'] and (m.BASE/'os-transition.json').exists():
            selected=m.load_json((m.BASE/'selected.json').read_bytes())
            materialized=False
            if selected.get('available'):
                try:
                    actual=qualified(m,image,selected['release'])
                    manifest=m.load_json((m.BASE/'releases'/actual['release']/'manifest.json').read_bytes())
                    m.check_tree(Path('/'),manifest)
                    materialized=True
                    results[image].update(installed_payload_confirmed=True,active_release=actual['release'])
                except (m.Refused,m.trust.Refused,OSError,ValueError,KeyError) as error:
                    results[image].update(ready=False,reason='Installed payload is not active: '+str(error)[:700])
            actual=dict(selected,available=materialized)
            observe_boot(m,actual,activation=True)
    m.save(m.BASE/'os-readiness.json',{'schema':1,'running':m.identity()['VERSION_ID'],
                                    'checked_at':int(time.time()),'images':results})
    for image in results:(events/(image+'.json')).unlink()
    m.sync_dir(events)
    return {'images':results}


def serve(m):
    """Only record notifications; never make sysupdate wait for enrollment/work."""
    connection=socket.socket(fileno=os.dup(0));connection.settimeout(2)
    try:
        _,uid,_=struct.unpack('3i',connection.getsockopt(socket.SOL_SOCKET,socket.SO_PEERCRED,12))
        m.require(uid==0,'OS update notification requires root')
        message=bytearray()
        while b'\0' not in message:
            chunk=connection.recv(4096)
            m.require(chunk and len(message)+len(chunk)<=65536,'Invalid notification frame');message.extend(chunk)
        request=m.load_json(bytes(message).split(b'\0',1)[0])
        m.require(isinstance(request,dict),'Invalid notification request')
        if request.get('method')!=METHOD:
            reply={'error':'org.varlink.service.MethodNotFound','parameters':{'method':request.get('method','')}}
        else:
            parameters=request.get('parameters',{})
            if not isinstance(parameters,dict):parameters={}
            if parameters.get('component') in (None,''):
                try:enqueue(m,parameters.get('version'))
                except Exception as error:print('DwarFSctl readiness deferred: '+str(error)[:300],file=sys.stderr)
            reply={'parameters':{}}
        if not request.get('oneway',False):
            connection.sendall(json.dumps(reply).encode()+b'\0')
    finally:connection.close()


def main():
    parser=argparse.ArgumentParser();parser.add_argument('--enroll-worker');args=parser.parse_args()
    spec=importlib.util.spec_from_file_location('installed_coordinator_manager',Path(__file__).with_name('manager.py'))
    m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
    try:
        m.require(args.enroll_worker is not None,'No worker operation selected')
        print(json.dumps(enroll_worker(m,args.enroll_worker)))
        return 0
    except (m.Refused,m.trust.Refused,ValueError,OSError,KeyError,TypeError,subprocess.SubprocessError) as error:
        print(str(error),file=sys.stderr);return 2


if __name__=='__main__':sys.exit(main())
