#!/usr/bin/env python3
"""Private companion's unprivileged per-session registration candidate."""
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import urllib.parse
import xml.etree.ElementTree as ET
import xml.parsers.expat


def atomic(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=path.parent, prefix='.dwarfsctl-')
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(data); f.flush(); os.fsync(f.fileno())
        os.replace(tmp, path)
        directory = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
        try: os.fsync(directory)
        finally: os.close(directory)
    finally:
        if os.path.exists(tmp): os.unlink(tmp)


def update_mime(record_path, mime, source, ready):
    record = json.loads(record_path.read_text()) if record_path.exists() else None
    current = mime.read_bytes() if mime.is_file() else None
    current_hash = hashlib.sha256(current).hexdigest() if current is not None else None
    changed = False
    if record is not None and record.get('pending_sha256'):
        if current_hash not in (record['installed_sha256'], record['pending_sha256']):
            print('Preserving a user-modified MIME registration'); return False
        record['installed_sha256'] = current_hash
        record.pop('pending_sha256')
        atomic(record_path, json.dumps(record, indent=2).encode())
    if ready:
        contents = source.read_bytes()
        if record is None:
            record = {'before': base64.b64encode(current).decode() if current is not None else None,
                      'installed_sha256': current_hash}
            # Save the recovery record before touching existing user configuration.
            atomic(record_path, json.dumps(record, indent=2).encode())
        elif current_hash != record['installed_sha256']:
            print('Preserving a user-modified MIME registration')
            return False
        if current != contents:
            record['pending_sha256'] = hashlib.sha256(contents).hexdigest()
            atomic(record_path, json.dumps(record, indent=2).encode())
            atomic(mime, contents)
            record['installed_sha256'] = record.pop('pending_sha256')
            atomic(record_path, json.dumps(record, indent=2).encode())
            changed = True
    elif record is not None:
        if current_hash == record['installed_sha256']:
            if record['before'] is None:
                if mime.exists(): mime.unlink(); changed = True
            else:
                atomic(mime, base64.b64decode(record['before'])); changed = True
            record_path.unlink()
        else:
            print('Preserving a user-modified MIME registration')
    return changed


def default_entry(data):
    """Locate only our key, retaining the original bytes of every other setting."""
    if len(data) > 1024 * 1024:
        raise ValueError('MIME defaults exceed size limit')
    active, groups, found, position = False, 0, [], 0
    insertion = None
    for line in data.splitlines(keepends=True):
        stripped = line.strip()
        if stripped.startswith(b'['):
            if active: insertion = position
            active = stripped == b'[Default Applications]'
            if active: groups += 1; insertion = position + len(line)
        elif active:
            if re.match(rb'application/x-dwarfs\s*=', stripped):
                found.append((stripped.split(b'=', 1)[1].strip(), position, position + len(line)))
            insertion = position + len(line)
        position += len(line)
    if groups > 1 or len(found) > 1:
        raise ValueError('Ambiguous MIME defaults; preserving user configuration')
    return found[0] if found else None, insertion


def update_default(record_path, config_home, data_home, ready):
    path = config_home / 'mimeapps.list'
    def contents(p):
        if p.is_symlink(): raise ValueError('Preserving linked MIME defaults')
        if not p.exists(): return None
        with p.open('rb') as stream: data = stream.read(1024 * 1024 + 1)
        default_entry(data)
        return data
    before = contents(path)
    data = before or b''
    entry, insertion = default_entry(data)
    native = b'dwarfsctl-open.desktop;'
    record = json.loads(record_path.read_bytes()) if record_path.exists() else None
    current_hash = hashlib.sha256(before).hexdigest() if before is not None else None
    if not ready:
        if not record: return False
        original = base64.b64decode(record['before']) if record['before'] is not None else None
        changed = False
        if current_hash == record['installed_sha256']:
            if original is None:
                path.unlink(); changed = True
            else:
                atomic(path, original); changed = before != original
        elif entry and entry[0] == native:
            # Unrelated preferences changed since installation: delete only our line.
            atomic(path, data[:entry[1]] + data[entry[2]:]); changed = True
        record_path.unlink()
        return changed
    if record:
        original = base64.b64decode(record['before']) if record['before'] is not None else None
        if before != original:
            return False  # Installed choice or a later explicit user choice remains authoritative.
        # Resume an interruption after recording intent but before publication.
    else:
        desktops = {d.lower() for d in os.environ.get('XDG_CURRENT_DESKTOP', 'KDE').split(':')
                    if re.fullmatch(r'[A-Za-z0-9_-]+', d)}
        candidates = [config_home / (d + '-mimeapps.list') for d in desktops]
        candidates += [path, data_home / 'applications/mimeapps.list']
        candidates += [data_home / ('applications/' + d + '-mimeapps.list') for d in desktops]
        for candidate in candidates:
            if default_entry(contents(candidate) or b'')[0] is not None:
                return False  # Never replace any explicit user association.
    line = b'application/x-dwarfs=' + native + b'\n'
    if insertion is None:
        updated = data + (b'\n' if data and not data.endswith(b'\n') else b'') + b'[Default Applications]\n' + line
    else:
        updated = data[:insertion] + (b'\n' if insertion and data[insertion-1:insertion] != b'\n' else b'') + line + data[insertion:]
    record = {'before': base64.b64encode(before).decode() if before is not None else None,
              'installed_sha256': hashlib.sha256(updated).hexdigest()}
    atomic(record_path, json.dumps(record, indent=2).encode())
    if contents(path) != before: raise ValueError('MIME defaults changed concurrently; preserving them')
    atomic(path, updated)
    return True


def stale_places_bytes(data, live_points):
    """Remove only owned, disconnected root bookmarks; preserve other bytes."""
    if len(data) > 4 * 1024 * 1024:
        raise ValueError('Places file exceeds size limit')
    parser = xml.parsers.expat.ParserCreate()
    stack, spans = [], []
    beginning = None

    def deny(*args): raise ValueError('Places entities are not accepted')
    def doctype(name, system, public, internal):
        if system or public or internal: deny()
    def start(name, attrs):
        nonlocal beginning
        if not stack and name != 'xbel': raise ValueError('Unknown Places format')
        if stack == ['xbel'] and name == 'bookmark': beginning = parser.CurrentByteIndex
        stack.append(name)
    def end(name):
        if stack == ['xbel', 'bookmark']:
            at = parser.CurrentByteIndex
            finish = data.find(b'>', at) + 1 if data[at:at+10] == b'</bookmark' else None
            spans.append((beginning, finish))
        stack.pop()
    parser.StartElementHandler = start
    parser.EndElementHandler = end
    parser.StartDoctypeDeclHandler = doctype
    parser.EntityDeclHandler = deny
    parser.ExternalEntityRefHandler = lambda *args: 0
    parser.Parse(data, True)
    root = ET.fromstring(data)
    bookmarks = root.findall('bookmark')
    if len(bookmarks) != len(spans): raise ValueError('Ambiguous Places structure')
    removed = []
    for bookmark, span in zip(bookmarks, spans):
        fields, ambiguous = {}, False
        for metadata in bookmark.findall('info/metadata'):
            if metadata.get('owner') != 'http://www.kde.org': continue
            for field in metadata:
                if field.tag in ('dwarfsctl-managed', 'dwarfsctl-image', 'dwarfsctl-mountpoint'):
                    if field.tag in fields: ambiguous = True
                    fields[field.tag] = field.text or ''
        if ambiguous or fields.get('dwarfsctl-managed') != '1' or not fields.get('dwarfsctl-image'):
            continue
        point = fields.get('dwarfsctl-mountpoint', '')
        href = urllib.parse.urlsplit(bookmark.get('href', ''))
        if not (point.startswith('/') and href.scheme == 'file' and not href.netloc and
                not href.query and not href.fragment and
                urllib.parse.unquote(href.path, errors='strict') == point): continue
        if point in live_points: continue
        if span[1] is None or span[1] <= span[0]: raise ValueError('Invalid owned bookmark span')
        removed.append(span)
    output, position = [], 0
    for start_at, end_at in removed:
        output.append(data[position:start_at]); position = end_at
    output.append(data[position:])
    return b''.join(output), len(removed)


def cleanup_stale_places(places, state_dir, live_points=None):
    if not places.exists(): return 0
    if places.is_symlink(): raise ValueError('Preserving a linked Places file')
    with places.open('rb') as stream: original = stream.read(4 * 1024 * 1024 + 1)
    if live_points is None:
        live_points = set()
        for line in Path('/proc/self/mountinfo').read_text().splitlines():
            encoded = line.split()[4]
            live_points.add(re.sub(r'\\([0-7]{3})', lambda m: chr(int(m[1], 8)), encoded))
    updated, count = stale_places_bytes(original, live_points)
    if not count: return 0
    atomic(state_dir / 'places-backup.xbel', original)
    if places.read_bytes() != original:
        raise ValueError('Places changed during cleanup; preserving the newer file')
    atomic(places, updated)
    return count


def request_notice(selected, state_dir):
    if selected.get('reason') in (None, 'Integration removed'): return False
    version = selected.get('os', '') + ':' + selected['reason']
    marker = state_dir / 'notified-os'
    if marker.exists() and marker.read_text() == version: return False
    notify, runner = shutil.which('notify-send'), shutil.which('systemd-run')
    if not notify or not runner: return False
    message = ('Install a companion for this KDE Linux version, or boot the previous OS version.'
               if selected['reason'] == 'No matching companion' else
               'The companion could not be verified. Reinstall it for this KDE Linux version.')
    try:
        # Notification readiness must not delay registration or tray startup.
        # Queue it after Plasma; systemd bounds and owns the eventual process.
        result = subprocess.run([runner, '--user', '--no-block', '--collect',
            '--unit=dwarfsctl-companion-notice', '--property=After=plasma-plasmashell.service',
            '--property=RuntimeMaxSec=15s', '--property=TimeoutStartSec=15s',
            '--', notify, '--app-name=DwarFSctl', '--icon=dialog-information',
            'DwarFS integration paused', message], capture_output=True, timeout=5)
        if result.returncode != 0:
            print('Could not queue the integration notice'); return False
        atomic(marker, version.encode())
        return True
    except (OSError, subprocess.TimeoutExpired) as error:
        print('Integration notice deferred: ' + str(error))
        return False


def main(source=None, selected_file=None, binary=None):
    assert os.getuid() != 0, 'Desktop registration must run as the user'
    home = Path.home()
    state_dir = Path(os.environ.get('XDG_STATE_HOME', home / '.local/state')) / 'dwarfsctl-companion'
    record_path = state_dir / 'registration.json'
    data_home = Path(os.environ.get('XDG_DATA_HOME', home / '.local/share'))
    mime = data_home / 'mime/packages/application-x-dwarfs.xml'
    source = source or Path('/usr/share/mime/packages/application-x-dwarfs.xml')
    selected_file = selected_file or Path('/var/lib/dwarfsctl-companion/selected.json')
    binary = binary or Path('/usr/bin/dwarfsctl')
    selected = json.loads(selected_file.read_text()) if selected_file.exists() else {}
    ready = selected.get('available', False) and source.is_file() and binary.is_file()
    places_removed = 0
    if not ready:
        try: places_removed = cleanup_stale_places(data_home / 'user-places.xbel', state_dir)
        except (OSError, ValueError, ET.ParseError, xml.parsers.expat.ExpatError) as error:
            print('Preserving Places: ' + str(error))
    changed = update_mime(record_path, mime, source, ready)
    try:
        default_changed = update_default(state_dir / 'default.json',
            Path(os.environ.get('XDG_CONFIG_HOME', home / '.config')), data_home, ready)
    except (OSError, ValueError) as error:
        print('Preserving MIME defaults: ' + str(error)); default_changed = False
    # A fresh process must drop stale desktop entries even if XML was unchanged.
    for program, args in [('update-mime-database', [str(data_home / 'mime')]),
                          ('kbuildsycoca6', ['--noincremental'])]:
        executable = shutil.which(program)
        if executable and (program != 'update-mime-database' or (data_home / 'mime').is_dir()):
            subprocess.run([executable] + args, check=True, timeout=15)
    notice = request_notice(selected, state_dir) if not ready else False
    print(json.dumps({'desktop_registration_available': ready, 'mime_changed': changed,
                      'default_changed': default_changed,
                      'stale_places_removed':places_removed, 'notice_queued':notice}))


if __name__ == '__main__':
    main()
