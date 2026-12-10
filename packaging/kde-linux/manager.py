#!/usr/bin/env python3
"""Private KDE Linux companion installer candidate. No network downloads."""
import argparse
import fcntl
import hashlib
import importlib.util
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import types

NAME = 'dwarfsctl-companion'
BASE = Path('/var/lib/dwarfsctl-companion')
EXT = Path('/var/lib/extensions') / NAME
CONTROL = BASE / 'control'
MAX_ARCHIVE = 64 * 1024 * 1024
MAX_EXPANDED = 256 * 1024 * 1024
MAX_FILES = 4096
RETAINED_RELEASES = 2
SYSTEM_DIRECTORY = Path('/etc/systemd/system')
USER_DIRECTORY = Path('/etc/systemd/user')
EXTENSION_DIRS = tuple(Path(p) for p in ('/etc/extensions', '/run/extensions', '/var/lib/extensions'))
_spec = importlib.util.spec_from_file_location('companion_trust', Path(__file__).with_name('trust.py'))
trust = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(trust)


class Refused(Exception):
    pass


def require(condition, message):
    if not condition:
        raise Refused(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def context():
    return types.SimpleNamespace(**globals())


def module(name):
    require(name in ('updates', 'coordination'), 'Unknown controller module')
    spec = importlib.util.spec_from_file_location('companion_' + name, Path(__file__).with_name(name + '.py'))
    result = importlib.util.module_from_spec(spec); spec.loader.exec_module(result)
    return result


def load_json(data):
    def pairs(items):
        result = {}
        for key, value in items:
            require(key not in result, 'Duplicate JSON key')
            result[key] = value
        return result
    return json.loads(data, object_pairs_hook=pairs)


def read_limited(path, limit):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, 'rb') as stream:
        info = os.fstat(stream.fileno())
        require(stat.S_ISREG(info.st_mode) and info.st_size <= limit, 'Input must be a bounded regular file')
        data = stream.read(limit + 1)
    require(len(data) <= limit, 'Input exceeds size limit')
    return data


def release(path):
    result = {}
    for line in path.read_text().splitlines():
        if not line or line.startswith('#'):
            continue
        key, sep, value = line.partition('=')
        require(sep and re.fullmatch(r'[A-Z_]+', key), 'Invalid OS identity')
        words = shlex.split(value)
        require(len(words) == 1, 'Invalid OS identity value')
        result[key] = words[0]
    return result


def identity():
    path = Path('/etc/os-release')
    data = release(path if path.exists() else Path('/usr/lib/os-release'))
    require(data.get('ID') == 'kde-linux', 'This installer requires KDE Linux')
    require(data.get('VARIANT_ID') == 'testing', 'Only the qualified KDE Linux testing channel is accepted')
    require(re.fullmatch(r'[0-9]{12}', data.get('VERSION_ID', '')), 'Unknown KDE Linux image version')
    require(not data.get('SYSEXT_LEVEL'), 'Unreviewed system-extension ABI policy')
    require(platform.machine() == 'x86_64', 'Only the qualified x86-64 target is accepted')
    return {'ID': 'kde-linux', 'VERSION_ID': data['VERSION_ID'], 'ARCHITECTURE': 'x86-64'}


def atomic(path, data, mode=0o644):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix='.pending-', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
            os.fchmod(stream.fileno(), mode)
        os.replace(tmp, path)
        sync_dir(path.parent)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


def sync_dir(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def save(path, value):
    atomic(path, (json.dumps(value, sort_keys=True, indent=2) + '\n').encode())


def path_ok(name):
    p = PurePosixPath(name)
    return bool(name and not p.is_absolute() and p.as_posix() == name and
                all(part not in ('', '.', '..') for part in name.split('/')) and
                name.startswith('usr/'))


def validate_manifest(manifest):
    require(isinstance(manifest, dict) and manifest.get('schema') == 2 and
            manifest.get('app') == NAME and manifest.get('signature') == 'openpgp' and
            manifest.get('channel') == 'testing', 'Unknown companion manifest')
    target = manifest.get('target', {})
    require(target.get('ID') == 'kde-linux' and target.get('ARCHITECTURE') == 'x86-64' and
            re.fullmatch(r'[0-9]{12}', target.get('VERSION_ID', '')), 'Invalid signed target')
    require(re.fullmatch(r'[0-9a-f]{64}', manifest.get('archive_sha256', '')), 'Invalid archive digest')
    files = manifest.get('files')
    require(isinstance(files, dict) and 0 < len(files) <= MAX_FILES, 'Invalid file inventory')
    total = 0
    for name, record in files.items():
        require(path_ok(name) and isinstance(record, dict), 'Unsafe payload path')
        require(record.get('type') in ('file', 'symlink'), 'Unreviewed payload type')
        require(record.get('mode') in (0o644, 0o755, 0o777), 'Unsafe payload mode')
        if record['type'] == 'symlink':
            require(name == 'usr/lib/systemd/user/graphical-session.target.wants/dwarfsctl-tray.service'
                    and record.get('target') == '../dwarfsctl-tray.service', 'Unreviewed symlink')
        else:
            require(record['mode'] in (0o644, 0o755), 'Invalid file mode')
            require(type(record.get('size')) is int and 0 <= record['size'] <= MAX_EXPANDED,
                    'Invalid payload size')
            require(re.fullmatch(r'[0-9a-f]{64}', record.get('sha256', '')), 'Invalid file digest')
            total += record['size']
        require(not any('/'.join(PurePosixPath(name).parts[:i]) in files
                        for i in range(1, len(PurePosixPath(name).parts))), 'Payload traverses another entry')
    require(total <= MAX_EXPANDED, 'Expanded payload exceeds size limit')
    required = ['usr/bin/dwarfsctl', 'usr/bin/dwarfsctl-tray', 'usr/bin/dwarfsctl-manager',
                'usr/libexec/dwarfsctl-engine', 'usr/lib/systemd/user/dwarfsctl-tray.service',
                'usr/lib/extension-release.d/extension-release.' + NAME]
    require(all(files.get(p, {}).get('type') == 'file' for p in required), 'Incomplete native companion')


def verify_signature(directory, key):
    # Only root-owned private copies reach this function in the installer.
    try:
        return trust.verify(read_limited(directory / 'manifest.json', 1024 * 1024),
                            read_limited(directory / 'manifest.sig', 128 * 1024),
                            read_limited(key, 128 * 1024))
    except trust.Refused as error:
        raise Refused('Companion signature is not trusted: ' + str(error)) from error


def unpack(directory, output, target):
    manifest_data = read_limited(directory / 'manifest.json', 1024 * 1024)
    manifest = load_json(manifest_data)
    validate_manifest(manifest)
    require(manifest['target'] == target, 'OS version mismatch: a target-native companion is required')
    archive = read_limited(directory / 'payload.tar.gz', MAX_ARCHIVE)
    require(digest(archive) == manifest['archive_sha256'], 'Archive checksum mismatch')
    import io
    seen = set()
    with tarfile.open(fileobj=io.BytesIO(archive), mode='r:gz') as tar:
        for member in tar:
            require(len(seen) < MAX_FILES and member.name not in seen, 'Duplicate or excessive archive entries')
            require(member.name in manifest['files'], 'Archive entry is not in signed inventory')
            record = manifest['files'][member.name]
            require(member.mode == record['mode'], 'Archive mode mismatch')
            p = output / member.name
            p.parent.mkdir(parents=True, exist_ok=True)
            if record['type'] == 'symlink':
                require(member.issym() and member.linkname == record['target'], 'Archive link mismatch')
                p.symlink_to(record['target'])
            else:
                require(member.isfile() and member.size == record['size'], 'Archive file mismatch')
                data = tar.extractfile(member).read(record['size'] + 1)
                require(len(data) == record['size'] and digest(data) == record['sha256'], 'Payload checksum mismatch')
                atomic(p, data, record['mode'])
            seen.add(member.name)
    require(seen == set(manifest['files']), 'Archive is missing signed files')
    ext_release = release(output / 'usr/lib/extension-release.d' / ('extension-release.' + NAME))
    require(all(ext_release.get(k) == v for k, v in target.items()) and
            not ext_release.get('SYSEXT_LEVEL'), 'Extension identity differs from signed target')
    atomic(output / 'manifest.json', manifest_data)
    atomic(output / 'manifest.sig', read_limited(directory / 'manifest.sig', 128 * 1024))
    return digest(manifest_data), manifest


def check_tree(directory, manifest):
    for name, record in manifest['files'].items():
        p = directory / name
        if record['type'] == 'symlink':
            require(p.is_symlink() and os.readlink(p) == record['target'], 'Installed symlink changed')
        else:
            require(not p.is_symlink() and p.is_file() and
                    stat.S_IMODE(p.stat().st_mode) == record['mode'] and
                    p.stat().st_size == record['size'] and digest(p.read_bytes()) == record['sha256'],
                    'Installed payload changed: ' + name)


def catalog():
    p = BASE / 'catalog.json'
    return load_json(p.read_bytes()) if p.exists() else {'schema': 1, 'enabled': True, 'images': {}}


def record_release(state, image, release_id):
    history = state['images'].setdefault(image, [])
    # Selection order can change during rollback. Keep install order separately.
    order = state.setdefault('retention_order', {}).setdefault(image, list(history))
    if release_id not in order:
        order.insert(0, release_id)
    history[:] = [release_id] + [entry for entry in history if entry != release_id]


def pending_transition_release():
    journal = BASE / 'os-transition.json'
    if not os.path.lexists(journal):
        return None
    record = load_json(read_limited(journal, 16384))
    release_id = record.get('release')
    return release_id if release_id != record.get('completed_release') else None


def save_release_catalog(state):
    """Publish the retained choices before deleting any retired payload."""
    order_by_image = state.setdefault('retention_order', {})
    pending = set(state.get('pending_prune', []))
    transition_release = pending_transition_release()
    for image, choices in state['images'].items():
        order = order_by_image.setdefault(image, list(choices))
        require(set(order) == set(choices) and len(order) == len(set(order)),
                'Invalid companion retention order')
        retained = order[:RETAINED_RELEASES]
        # A pending boot still needs its pinned release to be a catalog choice.
        if transition_release in order and transition_release not in retained:
            retained.append(transition_release)
        pending.update(choices)
        preferred = [entry for entry in choices if entry in retained]
        state['images'][image] = preferred
        order_by_image[image] = retained
    referenced = {entry for choices in state['images'].values() for entry in choices}
    pending.difference_update(referenced)
    require(all(isinstance(entry, str) and re.fullmatch(r'[0-9a-f]{64}', entry)
                for entry in pending), 'Invalid retired companion identity')
    state['pending_prune'] = sorted(pending)
    save(BASE / 'catalog.json', state)


def prune_retired_releases():
    """Called under the administrator lock after a successful catalog commit."""
    state = catalog()
    pending = state.get('pending_prune', [])
    if not pending:
        return []
    protected = {entry for choices in state['images'].values() for entry in choices}
    for link in (EXT, EXT.parent / ('.' + NAME + '.pending')):
        if link.is_symlink():
            protected.add(Path(os.readlink(link)).name)
    selected = BASE / 'selected.json'
    if os.path.lexists(selected):
        record = load_json(read_limited(selected, 4096))
        if record.get('available'):
            protected.add(record['release'])
    protected.add(pending_transition_release())
    store = BASE / 'releases'
    require(store.is_dir() and not store.is_symlink(), 'Unsafe companion release store')
    require(all(isinstance(entry, str) and re.fullmatch(r'[0-9a-f]{64}', entry)
                for entry in pending), 'Invalid retired companion identity')
    removed = []
    for entry in pending:
        if entry in protected:
            continue
        path = store / entry
        if os.path.lexists(path):
            if path.is_symlink() or not path.is_dir():
                continue
            shutil.rmtree(path)
            sync_dir(store)
        removed.append(entry)
    if removed:
        state['pending_prune'] = sorted(set(pending).difference(removed))
        save(BASE / 'catalog.json', state)
    return removed


def owned_link():
    if EXT.is_symlink():
        target = os.readlink(EXT)
        return bool(re.fullmatch(re.escape(str(BASE / 'releases')) + r'/[0-9a-f]{64}', target))
    return False


def ensure_slot():
    require(not os.path.lexists(EXT) or owned_link(), 'An unmanaged companion occupies the extension slot')
    for root in (Path('/etc/extensions'), Path('/run/extensions')):
        require(not os.path.lexists(root / NAME) and not os.path.lexists(root / (NAME + '.raw')),
                'A higher-priority companion occupies the extension slot')
    require(not os.path.lexists(EXT.with_suffix('.raw')), 'A companion disk image occupies the extension slot')


def conflicts(manifest, previous=None, sysroot=Path('/')):
    # Check not-yet-merged directory extensions as well as the current /usr.
    # Opaque disk-image extensions require separate qualification; never guess.
    for root in EXTENSION_DIRS:
        if not root.is_dir():
            continue
        for candidate in root.iterdir():
            if candidate == EXT and owned_link():
                continue
            if candidate == EXT.parent / ('.' + NAME + '.pending') and candidate.is_symlink():
                require(re.fullmatch(re.escape(str(BASE / 'releases')) + r'/[0-9a-f]{64}',
                                     os.readlink(candidate)), 'Foreign pending extension needs inspection')
                continue
            require(candidate.is_dir() and not candidate.is_symlink(),
                    'Unreviewed extension image or link: ' + candidate.name)
            for name in manifest['files']:
                parts = PurePosixPath(name).parts
                for i in range(1, len(parts)):
                    parent = candidate.joinpath(*parts[:i])
                    require(not parent.is_symlink() and (not parent.exists() or parent.is_dir()),
                            'Extension path conflict: ' + name)
                require(not os.path.lexists(candidate / name), 'Extension path conflict: ' + name)
    for name in manifest['files']:
        target = sysroot / name
        if not os.path.lexists(target):
            continue
        # An already merged, verified companion may own this exact path.
        require(previous is not None and name in previous['files'], 'Base/extension path conflict: ' + name)
        record = previous['files'][name]
        if record['type'] == 'symlink':
            require(target.is_symlink() and os.readlink(target) == record['target'], 'Conflicting symlink: ' + name)
        else:
            require(not target.is_symlink() and target.is_file() and
                    digest(target.read_bytes()) == record['sha256'], 'Conflicting file: ' + name)


def selected_manifest():
    if not owned_link():
        return None
    p = EXT / 'manifest.json'
    return load_json(p.read_bytes()) if p.is_file() else None


def store_attestations(attestations):
    require(set(attestations) == {'qualification.json', 'qualification.asc'}, 'Unknown qualification files')
    identity = digest(attestations['qualification.json'])
    root = BASE / 'attestations'; require(not root.is_symlink(), 'Unsafe qualification store')
    root.mkdir(mode=0o755, exist_ok=True)
    destination = root / identity
    if destination.exists():
        require(destination.is_dir() and not destination.is_symlink(), 'Unsafe retained qualification')
        require(read_limited(destination / 'qualification.json', 1024 * 1024) == attestations['qualification.json'],
                'Retained qualification changed')
        trust.verify(attestations['qualification.json'], read_limited(destination / 'qualification.asc', 128 * 1024),
                     read_limited(CONTROL / 'release-key.asc', 128 * 1024))
        return
    with tempfile.TemporaryDirectory(prefix='.qualification-', dir=root) as tmp:
        staged = Path(tmp) / 'ready'; staged.mkdir()
        for name, data in attestations.items(): atomic(staged / name, data)
        sync_dir(staged); os.rename(staged, destination); sync_dir(root)


def install(bundle, catalog_update=None, prepared_target=None, attestations=None, publish=True):
    running = identity()
    target = prepared_target or running
    require(target.get('ID') == running['ID'] and target.get('ARCHITECTURE') == running['ARCHITECTURE'] and
            re.fullmatch(r'[0-9]{12}', target.get('VERSION_ID', '')), 'Invalid prepared target')
    ensure_slot()
    require((CONTROL / 'release-key.asc').is_file(), 'Bootstrap a trusted key first')
    incoming = BASE / 'incoming'
    incoming.mkdir(mode=0o700, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=incoming) as tmp:
        tmp = Path(tmp)
        for name, limit in [('manifest.json', 1024 * 1024), ('manifest.sig', 128 * 1024), ('payload.tar.gz', MAX_ARCHIVE)]:
            atomic(tmp / name, read_limited(bundle / name, limit), 0o600)
        verify_signature(tmp, CONTROL / 'release-key.asc')
        staged = tmp / 'release'
        staged.mkdir()
        release_id, manifest = unpack(tmp, staged, target)
        if attestations: store_attestations(attestations)
        previous = selected_manifest()
        if previous:
            check_tree(EXT, previous)
        if target == running:
            conflicts(manifest, previous)
        releases = BASE / 'releases'
        releases.mkdir(exist_ok=True)
        destination = releases / release_id
        if destination.exists():
            require(destination.is_dir() and not destination.is_symlink(), 'Unsafe retained release path')
            try:
                verify_signature(destination, CONTROL / 'release-key.asc')
                require(read_limited(destination / 'manifest.json', 1024 * 1024) ==
                        read_limited(tmp / 'manifest.json', 1024 * 1024), 'Retained manifest changed')
                check_tree(destination, manifest)
            except (Refused, OSError, ValueError):
                require(not owned_link() or EXT.resolve() != destination,
                        'Active companion changed; restart into the paused state before repairing it')
                # Fully verified incoming bytes exist before touching the old tree.
                # Keep the damaged tree for inspection; never replace live inodes.
                quarantine = BASE / 'quarantine'
                require(not quarantine.is_symlink(), 'Unsafe recovery directory')
                quarantine.mkdir(mode=0o700, exist_ok=True)
                saved = Path(tempfile.mkdtemp(prefix=release_id + '-', dir=quarantine))
                os.rename(destination, saved / 'release')
                sync_dir(saved); sync_dir(releases)
                os.rename(staged, destination)
                sync_dir(releases)
        else:
            os.rename(staged, destination)
            sync_dir(releases)
        if publish:
            state = catalog()
            record_release(state, target['VERSION_ID'], release_id)
            state['enabled'] = True
            if catalog_update is not None:
                catalog_update(state, release_id)
            save_release_catalog(state)
    return {'result': 'installed' if target == running else 'pre-staged', 'os': target['VERSION_ID'], 'release': release_id,
            'restart_required': not owned_link() or EXT.resolve() != destination}


def select():
    target = identity()
    ensure_slot()
    state = catalog()
    versions = state['images'].get(target['VERSION_ID'], []) if state['enabled'] else []
    if not versions:
        if owned_link():
            EXT.unlink()
            sync_dir(EXT.parent)
        out = {'available': False, 'os': target['VERSION_ID'],
               'reason': 'No matching companion' if state['enabled'] else 'Integration removed'}
    else:
        release_id = versions[0]
        require(re.fullmatch(r'[0-9a-f]{64}', release_id), 'Invalid catalog release')
        directory = BASE / 'releases' / release_id
        verify_signature(directory, CONTROL / 'release-key.asc')
        manifest = load_json((directory / 'manifest.json').read_bytes())
        validate_manifest(manifest)
        require(manifest['target'] == target and digest((directory / 'manifest.json').read_bytes()) == release_id,
                'Catalog target mismatch')
        check_tree(directory, manifest)
        if release_id in state.get('qualifications', {}):
            module('coordination').qualified(context(), target['VERSION_ID'])
        # This runs before systemd-sysext on a fresh boot, when /usr is the base.
        conflicts(manifest)
        EXT.parent.mkdir(parents=True, exist_ok=True)
        temp = EXT.parent / ('.' + NAME + '.pending')
        if os.path.lexists(temp):
            require(temp.is_symlink() and re.fullmatch(re.escape(str(BASE / 'releases')) + r'/[0-9a-f]{64}',
                                                      os.readlink(temp)), 'Foreign pending extension needs inspection')
            temp.unlink()
        temp.symlink_to(directory)
        os.replace(temp, EXT)
        sync_dir(EXT.parent)
        out = {'available': True, 'os': target['VERSION_ID'], 'release': release_id}
    save(BASE / 'selected.json', out)
    if (BASE / 'os-transition.json').exists():
        try: module('coordination').observe_boot(context(), out)
        except Exception as error: print('OS readiness observation deferred: ' + str(error)[:300], file=sys.stderr)
    return out


SYSTEM_UNIT = '''[Unit]
Description=Select the matching DwarFSctl companion
DefaultDependencies=no
After=local-fs.target
Before=systemd-sysext.service sysinit.target
RequiresMountsFor=/var/lib/dwarfsctl-companion /var/lib/extensions
Conflicts=shutdown.target
Before=shutdown.target
[Service]
Type=oneshot
ExecStart=/usr/bin/python3 -I /var/lib/dwarfsctl-companion/control/manager.py select --boot
[Install]
WantedBy=sysinit.target
'''
USER_UNIT = '''[Unit]
Description=Refresh DwarFSctl desktop registration
After=graphical-session-pre.target
Before=dwarfsctl-tray.service
PartOf=graphical-session.target
[Service]
Type=oneshot
ExecStart=/usr/bin/python3 -I /var/lib/dwarfsctl-companion/control/session.py
TimeoutStartSec=40
[Install]
WantedBy=graphical-session.target
'''


def bootstrap():
    target = identity()
    require(not BASE.is_symlink(), 'Unsafe installer state directory')
    installer, signer = trust.inventory(Path(__file__).parent)
    units = [
        (SYSTEM_DIRECTORY / 'dwarfsctl-companion-select.service', SYSTEM_UNIT, 'sysinit.target.wants'),
        (USER_DIRECTORY / 'dwarfsctl-companion-session.service', USER_UNIT, 'graphical-session.target.wants')]
    units += module('coordination').units(context())
    marker = BASE / 'bootstrap-pending.json'
    transaction = {'installer_sha256': digest(installer['installer.json'])}
    pending = marker.exists()
    enrolled = False
    if pending:
        require(load_json(read_limited(marker, 4096)) == transaction, 'Another bootstrap requires inspection')
    elif CONTROL.exists():
        existing, _ = trust.inventory(CONTROL)
        require({n:v for n,v in existing.items() if n != 'installer.asc'} ==
                {n:v for n,v in installer.items() if n != 'installer.asc'},
                'Trust or control replacement requires explicit review')
        enrolled = True
        complete = True
        for unit, text, wants in units:
            if not os.path.lexists(unit): complete = False
            require(not os.path.lexists(unit) or (unit.is_file() and not unit.is_symlink() and unit.read_bytes() == text.encode()),
                    'Existing installer unit needs inspection')
            if wants:
                link = unit.parent / wants / unit.name
                if not os.path.lexists(link): complete = False
                require(not os.path.lexists(link) or (link.is_symlink() and os.readlink(link) == '../' + unit.name),
                        'Existing installer unit link needs inspection')
        if complete:
            return {'result': 'already bootstrapped', 'os': target.get('VERSION_ID'),
                    'trusted_primary_fingerprint': signer['primary_fingerprint']}
    else:
        require(not os.path.lexists(CONTROL), 'Unsafe installer control path')
    for unit, text, wants in units:
        require(not os.path.lexists(unit) or ((pending or enrolled) and not unit.is_symlink() and
                unit.is_file() and unit.read_bytes() == text.encode()), 'Existing installer unit needs inspection')
        if wants:
            link = unit.parent / wants / unit.name
            require(not os.path.lexists(link) or ((pending or enrolled) and link.is_symlink() and
                    os.readlink(link) == '../' + unit.name), 'Existing installer unit link needs inspection')
    require(not CONTROL.is_symlink(), 'Unsafe installer control path')
    for name, data in installer.items():
        dest = CONTROL / name
        require(not os.path.lexists(dest) or ((pending or enrolled) and not dest.is_symlink() and
                read_limited(dest, trust.LIMIT) == data), 'Partial installer changed; inspection required')
    save(marker, transaction)
    CONTROL.mkdir(parents=True, mode=0o755, exist_ok=True)
    for name, data in installer.items():
        atomic(CONTROL / name, data, 0o755 if name.endswith(('.py', '.sh')) else 0o644)
    for unit, text, wants in units:
        atomic(unit, text.encode())
        if wants:
            link = unit.parent / wants / unit.name
            link.parent.mkdir(parents=True, exist_ok=True)
            if not link.is_symlink():
                link.symlink_to('../' + unit.name)
    save(BASE / 'catalog.json', catalog())
    subprocess.run(['/usr/bin/systemctl', 'daemon-reload'], check=True, timeout=20)
    subprocess.run(['/usr/bin/systemctl', 'start', 'dwarfsctl-companion-os-notify.socket',
                    'dwarfsctl-companion-os-reconcile.timer'], check=True, timeout=20)
    marker.unlink()
    sync_dir(BASE)
    return {'result': 'OS enrolled' if enrolled else 'bootstrapped', 'os': target.get('VERSION_ID'),
            'trusted_primary_fingerprint': signer['primary_fingerprint'], 'restart_required': True}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('bootstrap')
    p = commands.add_parser('install'); p.add_argument('bundle', type=Path)
    p = commands.add_parser('update'); p.add_argument('directory', type=Path)
    p = commands.add_parser('prestage'); p.add_argument('directory', type=Path); p.add_argument('--image', required=True)
    p = commands.add_parser('coordinate-os'); p.add_argument('directory', type=Path); p.add_argument('--image', required=True)
    p = commands.add_parser('os-rollback'); p.add_argument('--image')
    p = commands.add_parser('os-readiness'); p.add_argument('--image', required=True)
    commands.add_parser('notify-os'); commands.add_parser('reconcile-os')
    commands.add_parser('status')
    p = commands.add_parser('select'); p.add_argument('--boot', action='store_true')
    commands.add_parser('rollback')
    commands.add_parser('remove')
    args = parser.parse_args()
    try:
        target = identity()
        if args.command == 'status':
            out = {'target': target, 'catalog': catalog(), 'selected':
                   load_json((BASE / 'selected.json').read_bytes()) if (BASE / 'selected.json').exists() else None,
                   'active_link': os.readlink(EXT) if EXT.is_symlink() else None,
                   'os_transition': load_json((BASE / 'os-transition.json').read_bytes()) if (BASE / 'os-transition.json').exists() else None,
                   'cached_os_readiness': load_json((BASE / 'os-readiness.json').read_bytes()) if (BASE / 'os-readiness.json').exists() else None}
        else:
            require(os.geteuid() == 0, 'Administrator authentication is required')
            require(not BASE.is_symlink(), 'Unsafe installer state directory')
            BASE.mkdir(mode=0o755, parents=True, exist_ok=True)
            if args.command == 'notify-os':
                module('coordination').serve(context()); return 0
            with trust.root_lock(BASE) as lock:
                try: fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                except BlockingIOError:
                    if args.command == 'reconcile-os': return 0
                    raise
                if args.command == 'bootstrap': out = bootstrap()
                elif args.command == 'install': out = install(args.bundle)
                elif args.command in ('update', 'prestage'):
                    updates = module('updates')
                    updates.trust = trust
                    out = updates.apply(context(), args.directory, getattr(args, 'image', None))
                elif args.command == 'coordinate-os': out = module('coordination').coordinate(context(), args.directory, args.image)
                elif args.command == 'os-rollback': out = module('coordination').rollback(context(), args.image)
                elif args.command == 'os-readiness': out = module('coordination').readiness(context(), args.image)
                elif args.command == 'reconcile-os': out = module('coordination').reconcile(context())
                elif args.command == 'select': out = select()
                else:
                    state = catalog()
                    if args.command == 'rollback':
                        versions = state['images'].get(target['VERSION_ID'], [])
                        require(len(versions) >= 2, 'No previous companion for this OS image')
                        state.setdefault('retention_order', {}).setdefault(target['VERSION_ID'], list(versions))
                        versions[0], versions[1] = versions[1], versions[0]
                    else: state['enabled'] = False
                    save_release_catalog(state)
                    out = {'result': args.command + ' staged', 'restart_required': True}
                if args.command in ('install', 'update', 'prestage', 'coordinate-os', 'rollback', 'remove'):
                    try:
                        retired = prune_retired_releases()
                        if retired:
                            out['pruned_releases'] = retired
                    except (Refused, OSError, ValueError, KeyError, TypeError) as error:
                        print('Companion cleanup deferred: ' + str(error), file=sys.stderr)
        print(json.dumps(out, indent=2))
        return 0
    except KeyboardInterrupt:
        print('Operation interrupted; staged data retained for review or retry.', file=sys.stderr)
        return 130
    except (Refused, trust.Refused, OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError, tarfile.TarError) as error:
        if getattr(args, 'boot', False):
            # Fail closed for this companion without blocking the operating system.
            if owned_link(): EXT.unlink()
            save(BASE / 'selected.json', {'available': False, 'os':locals().get('target', {}).get('VERSION_ID', ''), 'reason': str(error)})
            if (BASE / 'os-transition.json').exists():
                try: module('coordination').observe_boot(context(), load_json((BASE / 'selected.json').read_bytes()))
                except Exception: pass
            print('DwarFSctl companion paused: ' + str(error), file=sys.stderr)
            return 0
        print(str(error), file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
