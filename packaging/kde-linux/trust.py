#!/usr/bin/env python3
"""Offline release verification and authenticated administrator bootstrap."""
import argparse
import ctypes
import fcntl
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import time

FINGERPRINT = '60C38F37374C2B51BE7CA8CC698CE0575AED79AA'
LEGACY_FILES = {'trust.py', 'manager.py', 'session.py', 'install.sh', 'release-key.asc'}
UPDATE_FILES = LEGACY_FILES | {'updates.py'}
FILES = UPDATE_FILES | {'coordination.py'}
LIMIT = 128 * 1024
BASE = Path('/var/lib/dwarfsctl-companion')


class Refused(ValueError):
    pass


def require(test, message):
    if not test:
        raise Refused(message)


def read(path, limit=LIMIT):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, 'rb') as stream:
        info = os.fstat(stream.fileno())
        require(stat.S_ISREG(info.st_mode) and info.st_size <= limit, 'Unbounded or non-regular installer input')
        data = stream.read(limit + 1)
    require(len(data) <= limit, 'Installer input exceeds limit')
    return data


def json_load(data):
    def pairs(items):
        out = {}
        for k, v in items:
            require(k not in out, 'Duplicate signed metadata key')
            out[k] = v
        return out
    return json.loads(data, object_pairs_hook=pairs)


def verify(data, signature, public_key):
    """Use only a temporary isolated keyring; never the user's trust DB or network."""
    require(len(data) <= 1024 * 1024 and len(signature) <= LIMIT and len(public_key) <= LIMIT,
            'Signature inputs exceed limit')
    require(public_key.startswith(b'-----BEGIN PGP PUBLIC KEY BLOCK-----') and b'PRIVATE KEY' not in public_key,
            'Only an armored public release certificate is accepted')
    with tempfile.TemporaryDirectory(prefix='dwarfsctl-verify-') as tmp:
        home = Path(tmp)
        (home / 'key.asc').write_bytes(public_key)
        (home / 'data').write_bytes(data)
        (home / 'signature').write_bytes(signature)
        env = {'PATH': '/usr/bin:/bin', 'LANG': 'C', 'LC_ALL': 'C', 'HOME': tmp, 'GNUPGHOME': tmp}
        common = ['/usr/bin/gpg', '--no-options', '--homedir', tmp, '--batch', '--no-tty',
                  '--no-autostart', '--no-auto-key-retrieve', '--no-auto-key-import']
        imported = subprocess.run(common + ['--status-fd', '1', '--import', str(home / 'key.asc')],
                                  env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=15)
        require(imported.returncode == 0, 'Invalid release certificate')
        keys = subprocess.run(common + ['--with-colons', '--list-keys'], env=env,
                              stdin=subprocess.DEVNULL, capture_output=True, timeout=15, check=True)
        primary = []
        expect = False
        for line in keys.stdout.decode().splitlines():
            fields = line.split(':')
            if fields[0] == 'pub':
                require(fields[1] not in ('r', 'e', 'd', 'i'), 'Release certificate is revoked or expired')
                require(not fields[6] or int(fields[6]) > time.time(), 'Release certificate expired')
                expect = True
            elif fields[0] == 'fpr' and expect:
                primary.append(fields[9]); expect = False
        require(primary == [FINGERPRINT], 'Release certificate fingerprint does not match the pinned identity')
        result = subprocess.run(common + ['--status-fd', '1', '--verify',
                                         str(home / 'signature'), str(home / 'data')],
                                env=env, stdin=subprocess.DEVNULL, capture_output=True, timeout=15)
        statuses = [line.split()[1:] for line in result.stdout.decode().splitlines()
                    if line.startswith('[GNUPG:] ')]
        bad = {'BADSIG', 'ERRSIG', 'NO_PUBKEY', 'EXPSIG', 'EXPKEYSIG', 'REVKEYSIG',
               'KEYEXPIRED', 'SIGEXPIRED', 'FAILURE', 'ERROR'}
        require(result.returncode == 0 and not any(s[0] in bad for s in statuses),
                'Release signature is invalid, expired, revoked, or untrusted')
        valid = [s for s in statuses if s[0] == 'VALIDSIG']
        require(len(valid) == 1 and len(valid[0]) >= 11, 'Exactly one valid detached signature is required')
        s = valid[0]
        require(s[10] == FINGERPRINT and s[8] in ('8', '9', '10') and s[9] == '00',
                'Unexpected release signer, digest, or signature class')
        require(int(s[3]) <= time.time() + 300 and (int(s[4]) == 0 or int(s[4]) > time.time()),
                'Release signature is outside its valid time window')
        return {'primary_fingerprint': s[10], 'signer_fingerprint': s[1], 'signed_at': int(s[3])}


def inventory(directory, allow_legacy=False):
    # Read everything once; all later verification and execution use these exact bytes.
    data = {name: read(directory / name) for name in {'release-key.asc', 'installer.json', 'installer.asc'}}
    signer = verify(data['installer.json'], data['installer.asc'], data['release-key.asc'])
    meta = json_load(data['installer.json'])
    require(meta.get('schema') == 1 and meta.get('app') == 'dwarfsctl-companion-installer' and
            meta.get('signer') == FINGERPRINT and meta.get('revision') in (1, 2),
            'Unknown signed installer metadata')
    require(isinstance(meta.get('files'), dict) and (set(meta['files']) == FILES or
            (allow_legacy and ((set(meta['files']) == LEGACY_FILES and meta['revision'] == 1) or
                              (set(meta['files']) == UPDATE_FILES and meta['revision'] == 2)))),
            'Incomplete signed installer inventory')
    for name in meta['files']:
        if name not in data:
            data[name] = read(directory / name)
        require(meta['files'][name] == hashlib.sha256(data[name]).hexdigest(),
                'Installer file differs from its signed inventory: ' + name)
    return data, signer


def exchange(left, right):
    libc = ctypes.CDLL(None, use_errno=True)
    call = libc.renameat2
    call.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint)
    call.restype = ctypes.c_int
    if call(-100, os.fsencode(left), -100, os.fsencode(right), 2):
        number = ctypes.get_errno()
        raise OSError(number, os.strerror(number))


def fsync_directory(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def safe_registry(base=None):
    base = BASE if base is None else base
    require(not base.is_symlink() and base.is_dir() and base.stat().st_uid == 0 and
            base.stat().st_mode & 0o022 == 0, 'Unsafe root installer registry')



def root_lock(base=None):
    """Keep the administrator operation lock inaccessible to ordinary users."""
    require(os.geteuid() == 0, 'Administrator authentication is required')
    base = BASE if base is None else base
    safe_registry(base)
    fd = os.open(base / 'lock', os.O_WRONLY | os.O_APPEND | os.O_CREAT | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600)
    try:
        info = os.fstat(fd)
        require(stat.S_ISREG(info.st_mode) and info.st_uid == 0 and info.st_nlink == 1,
                'Unsafe installer lock')
        # Also tighten a lock created by a previous controller.
        os.fchmod(fd, 0o600)
        return os.fdopen(fd, 'a')
    except BaseException:
        os.close(fd)
        raise


def migrate_controls(source):
    """Explicit predecessor-bound replacement; same key, no unit/OS/payload changes."""
    require(os.geteuid() == 0, 'Administrator authentication is required')
    safe_registry()
    control = BASE / 'control'
    require(control.is_dir() and not control.is_symlink(), 'Unsafe installed controller')
    incoming, _ = inventory(source)
    meta = json_load(incoming['installer.json'])
    require(meta['revision'] == 2 and isinstance(meta.get('predecessors'), list) and
            len(meta['predecessors']) <= 16 and all(isinstance(h, str) and len(h) == 64 and
            all(c in '0123456789abcdef' for c in h) for h in meta['predecessors']),
            'Migration requires a signed predecessor policy')
    history = BASE / 'control-history'
    require(not history.is_symlink(), 'Unsafe controller history')
    history.mkdir(mode=0o700, exist_ok=True)
    with root_lock() as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        old, _ = inventory(control, allow_legacy=True)
        old_id = hashlib.sha256(old['installer.json']).hexdigest()
        new_id = hashlib.sha256(incoming['installer.json']).hexdigest()
        pending = BASE/('.control-'+new_id)
        if old['installer.json'] == incoming['installer.json'] and all(old[n] == incoming[n] for n in FILES):
            recovered=False
            if pending.exists() or pending.is_symlink():
                require(pending.is_dir() and not pending.is_symlink(), 'Interrupted migration needs inspection')
                previous, _ = inventory(pending, allow_legacy=True)
                previous_id=hashlib.sha256(previous['installer.json']).hexdigest()
                require(previous_id in meta['predecessors'] and
                        previous['release-key.asc']==incoming['release-key.asc'], 'Unrecognized interrupted predecessor')
                os.rename(pending,history/(previous_id+'-'+str(time.time_ns())))
                fsync_directory(history);fsync_directory(BASE);recovered=True
            return {'result':'controller already current','controller':new_id,'recovered_history':recovered}
        require(old_id in meta['predecessors'], 'Installed controller is not an approved predecessor')
        require(old['release-key.asc'] == incoming['release-key.asc'], 'Key replacement requires a separate reviewed migration')
        if pending.exists() or pending.is_symlink():
            require(pending.is_dir() and not pending.is_symlink() and
                    inventory(pending)[0] == incoming, 'Interrupted migration needs inspection')
        else:
            pending.mkdir(mode=0o755)
            for name, data in incoming.items():
                p=pending/name
                with p.open('xb') as f:
                    f.write(data);f.flush()
                    os.fchmod(f.fileno(),0o755 if name.endswith(('.py','.sh')) else 0o644)
                    os.fsync(f.fileno())
            fsync_directory(pending);fsync_directory(BASE)
        # Either complete controller is visible at the fixed service path.
        exchange(control,pending)
        fsync_directory(BASE)
        saved=history/(old_id+'-'+str(time.time_ns()))
        os.rename(pending,saved)
        fsync_directory(history);fsync_directory(BASE)
        return {'result':'controller migrated','from':old_id,'controller':new_id,
                'previous_controller':str(saved),'payload_changed':False}


def root_bootstrap(source, migration=False):
    require(os.geteuid() == 0, 'Administrator authentication is required')
    # A private root-owned snapshot prevents changes while the KDE prompt is open.
    # No downloaded module is imported or executed before its signature/inventory passes.
    with tempfile.TemporaryDirectory(prefix='dwarfsctl-bootstrap-') as tmp:
        root = Path(tmp)
        for name in FILES | {'installer.json', 'installer.asc'}:
            (root / name).write_bytes(read(source / name))
        inventory(root)
        if migration:
            print(json.dumps(migrate_controls(root), indent=2))
        else:
            subprocess.run(['/usr/bin/python3', '-I', str(root / 'manager.py'), 'bootstrap'],
                           cwd='/', stdin=subprocess.DEVNULL, check=True, timeout=45)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['check', 'bootstrap', 'root-bootstrap', 'migrate', 'root-migrate'])
    parser.add_argument('--source', type=Path)
    args = parser.parse_args()
    try:
        source = (args.source if args.source else Path(__file__).parent).resolve(strict=True)
        if args.action in ('root-bootstrap', 'root-migrate'):
            root_bootstrap(source, migration=args.action == 'root-migrate')
        else:
            data, signer = inventory(source)
            if args.action == 'check':
                print(json.dumps({'verified': True, 'signer': signer, 'files': sorted(FILES)}, indent=2))
            elif os.geteuid() == 0:
                root_bootstrap(source, migration=args.action == 'migrate')
            else:
                # Verified loader bytes are passed in argv, not reread after authentication.
                subprocess.run(['/usr/bin/run0', '--chdir=/', '/usr/bin/python3', '-I', '-c',
                                data['trust.py'].decode(), 'root-migrate' if args.action == 'migrate' else 'root-bootstrap', '--source', str(source)],
                               check=True)
        return 0
    except subprocess.CalledProcessError as error:
        print('Administrator operation failed or was cancelled (exit %d).' % error.returncode, file=sys.stderr)
        return 2
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(str(error), file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
