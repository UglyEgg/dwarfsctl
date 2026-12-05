#!/usr/bin/env python3
"""Signed exact-image update delivery. Network access is never privileged."""
import argparse
import ctypes
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.parse
import urllib.request

_s = importlib.util.spec_from_file_location('update_trust', Path(__file__).with_name('trust.py'))
trust = importlib.util.module_from_spec(_s)
_s.loader.exec_module(trust)
LIMIT = 1024 * 1024
MAX_PAYLOAD = 64 * 1024 * 1024
FILES = {'manifest.json': LIMIT, 'manifest.sig': 128 * 1024,
         'payload.tar.gz': MAX_PAYLOAD, 'qualification.json': LIMIT,
         'qualification.asc': 128 * 1024}
PARTS = {'tray', 'kf6-plugin', 'manager', 'thumbnailer', 'kio-worker', 'open-image'}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def require(test, message):
    trust.require(test, message)


def is_digest(value):
    return isinstance(value, str) and re.fullmatch(r'[a-f0-9]{64}', value) is not None


def encode(value):
    return (json.dumps(value, sort_keys=True, indent=2) + '\n').encode()


def target_ok(target):
    return isinstance(target, dict) and set(target) == {'ID', 'VERSION_ID', 'ARCHITECTURE'} and \
        target['ID'] == 'kde-linux' and target['ARCHITECTURE'] == 'x86-64' and \
        isinstance(target['VERSION_ID'], str) and re.fullmatch(r'[0-9]{12}', target['VERSION_ID'])


def catalog(data, signature, key, now=None):
    trust.verify(data, signature, key)
    d = trust.json_load(data)
    now = int(time.time() if now is None else now)
    require(d.get('schema') == 1 and d.get('app') == 'dwarfsctl-companion-updates' and
            d.get('channel') == 'testing', 'Unknown update catalog')
    require(type(d.get('sequence')) is int and d['sequence'] > 0, 'Invalid catalog sequence')
    require(type(d.get('issued')) is int and type(d.get('expires')) is int and
            d['issued'] <= now + 300 and now < d['expires'] and
            0 < d['expires'] - d['issued'] <= 7 * 86400,
            'Update catalog is expired, future-dated, or exceeds its validity limit')
    require(isinstance(d.get('entries'), list) and 0 < len(d['entries']) <= 64, 'Invalid catalog entries')
    seen = set()
    for entry in d['entries']:
        require(isinstance(entry, dict) and target_ok(entry.get('target')), 'Invalid catalog target')
        image = entry['target']['VERSION_ID']
        require(image not in seen, 'Duplicate catalog target'); seen.add(image)
        require(type(entry.get('generation')) is int and entry['generation'] > 0, 'Invalid build generation')
        require(is_digest(entry.get('release')), 'Invalid release identity')
        require(isinstance(entry.get('files'), dict) and set(entry['files']) == set(FILES),
                'Incomplete update inventory')
        for name, record in entry['files'].items():
            require(isinstance(record, dict) and set(record) == {'sha256', 'size'} and
                    is_digest(record['sha256']) and type(record['size']) is int and
                    0 < record['size'] <= FILES[name], 'Invalid update file bounds')
        require(entry['release'] == entry['files']['manifest.json']['sha256'], 'Release digest mismatch')
    return d


def candidate(index, target, state):
    high = state.get('updates', {})
    prior = high.get('sequence', 0)
    require(index['sequence'] >= prior, 'Update catalog replay refused')
    raw_hash = digest(encode(index))
    require(index['sequence'] != prior or high.get('catalog') == raw_hash,
            'Catalog sequence was reused with different contents')
    entries = [e for e in index['entries'] if e['target'] == target]
    require(len(entries) == 1, 'No qualified build for this exact OS image')
    entry = entries[0]
    old = high.get('images', {}).get(target['VERSION_ID'])
    if old:
        require(entry['generation'] >= old['generation'], 'Build downgrade refused; use explicit rollback')
        require(entry['generation'] != old['generation'] or entry['release'] == old['release'],
                'Build generation was reused with different contents')
    return entry


def payload_identity(manifest):
    # This record changes for a new package generation even if executable bytes do not.
    files = {n:v for n,v in manifest['files'].items()
             if n != 'usr/share/dwarfsctl/companion-release.json'}
    return digest(encode(files))


def qualification(data, signature, key, entry, manifest):
    trust.verify(data, signature, key)
    q = trust.json_load(data)
    require(q.get('schema') == 1 and q.get('app') == 'dwarfsctl-companion-qualification' and
            q.get('channel') == 'testing' and q.get('target') == entry['target'] and
            q.get('generation') == entry['generation'] and q.get('release') == entry['release'] and
            q.get('archive_sha256') == manifest['archive_sha256'], 'Qualification is not bound to this build')
    require(is_digest(q.get('source_sha256')) and is_digest(q.get('recipe_sha256')) and
            is_digest(q.get('inputs_sha256')), 'Qualification lacks source/build provenance')
    checks = q.get('checks', {})
    require(checks.get('build') == 'pass' and checks.get('dependencies') == 'pass' and
            checks.get('cli', {}).get('status') == 'pass' and
            type(checks['cli'].get('count')) is int and checks['cli']['count'] >= 134,
            'Native build/CLI/dependency qualification is incomplete')
    parts = checks.get('ctest', {})
    require(set(parts) == PARTS and all(type(v) is int and v > 0 for v in parts.values()) and
            sum(parts.values()) >= 42, 'Desktop component test qualification is incomplete')
    desktop = checks.get('desktop', {})
    require(desktop.get('status') == 'pass' and desktop.get('payload_identity') == payload_identity(manifest)
            and is_digest(desktop.get('evidence_sha256')), 'Live desktop acceptance does not match this payload')
    return q


def verify_tree(m, directory, target, state):
    key = m.read_limited(m.CONTROL / 'release-key.asc', 128 * 1024)
    raw = m.read_limited(directory / 'catalog.json', LIMIT)
    index = catalog(raw, m.read_limited(directory / 'catalog.asc', 128 * 1024), key)
    # A single canonical encoding makes equivocation comparisons deterministic.
    require(raw == encode(index), 'Update catalog must use its canonical encoding')
    entry = candidate(index, target, state)
    for name, record in entry['files'].items():
        data = m.read_limited(directory / name, FILES[name])
        require(len(data) == record['size'] and digest(data) == record['sha256'],
                'Downloaded update differs from its signed inventory: ' + name)
    m.verify_signature(directory, m.CONTROL / 'release-key.asc')
    manifest = m.load_json(m.read_limited(directory / 'manifest.json', LIMIT))
    m.validate_manifest(manifest)
    require(manifest['target'] == target, 'Update is for another OS image')
    qualification(m.read_limited(directory/'qualification.json', LIMIT),
                  m.read_limited(directory/'qualification.asc', 128*1024), key, entry, manifest)
    return index, entry


def commit_record(catalog_state, index, entry, attestations):
    high = catalog_state.setdefault('updates', {})
    high.update(sequence=index['sequence'], catalog=digest(encode(index)))
    high.setdefault('images', {})[entry['target']['VERSION_ID']] = {
        'generation':entry['generation'], 'release':entry['release']}
    catalog_state.setdefault('qualifications', {})[entry['release']] = {
        'target':entry['target'], 'generation':entry['generation'],
        'sha256':digest(attestations['qualification.json'])}


def copy_snapshot(m, source, destination):
    destination.mkdir(mode=0o700)
    for name, limit in {**FILES, 'catalog.json':LIMIT, 'catalog.asc':128*1024}.items():
        m.atomic(destination/name, m.read_limited(source/name, limit), 0o600)


def prepare_transition(m, directory, image):
    require(os.geteuid()==0,'Administrator authentication is required')
    state=m.catalog();require(state.get('enabled') is True,'Integration is removed')
    source=m.identity();target=dict(source,VERSION_ID=image)
    require(target_ok(target) and image>source['VERSION_ID'],'Invalid future OS image')
    incoming=m.BASE/'incoming';incoming.mkdir(mode=0o700,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='transition-',dir=incoming) as tmp:
        root=Path(tmp);records=[]
        # Authenticate both inputs before publishing either new catalog preference.
        for label,requested in [('fallback',source),('target',target)]:
            snapshot=root/label;copy_snapshot(m,directory/label,snapshot)
            index,entry=verify_tree(m,snapshot,requested,state)
            attestations={n:m.read_limited(snapshot/n,FILES[n]) for n in ('qualification.json','qualification.asc')}
            records.append((snapshot,index,entry,attestations))
        require(encode(records[0][1])==encode(records[1][1]),'Transition inputs must use the same catalog')
        results={}
        for snapshot,index,entry,attestations in records:
            result=m.install(snapshot,prepared_target=entry['target'],attestations=attestations,publish=False)
            require(result['release']==entry['release'],'Prepared transition release changed')
            history=state['images'].setdefault(entry['target']['VERSION_ID'],[])
            history[:]=[entry['release']]+[r for r in history if r!=entry['release']]
            commit_record(state,index,entry,attestations);results[entry['target']['VERSION_ID']]=result
        m.save(m.BASE/'catalog.json',state)
        return results


def apply(m, directory, image=None):
    require(os.geteuid() == 0, 'Administrator authentication is required')
    state = m.catalog()
    require(state.get('enabled') is True, 'Integration is removed; reinstall explicitly before updating')
    root = m.BASE / 'incoming'
    root.mkdir(mode=0o700, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='update-', dir=root) as temp:
        snapshot = Path(temp)
        for name, limit in {**FILES, 'catalog.json':LIMIT, 'catalog.asc':128*1024}.items():
            m.atomic(snapshot/name, m.read_limited(directory/name, limit), 0o600)
        target = dict(m.identity())
        if image is not None:
            require(isinstance(image, str) and re.fullmatch(r'[0-9]{12}', image), 'Invalid requested OS image')
            target['VERSION_ID'] = image
        index, entry = verify_tree(m, snapshot, target, state)
        attestations = {name:m.read_limited(snapshot/name, FILES[name])
                        for name in ('qualification.json', 'qualification.asc')}
        def commit(catalog_state, release_id):
            require(release_id == entry['release'], 'Staged release differs from update catalog')
            commit_record(catalog_state,index,entry,attestations)
        # High-water mark and selected catalog entry share one atomic publication.
        out = m.install(snapshot, catalog_update=commit, prepared_target=target, attestations=attestations)
        out.update(update_sequence=index['sequence'], generation=entry['generation'])
        return out


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        raise ValueError('Update redirects are refused')


class Transport:
    def __init__(self, base, context=None):
        u = urllib.parse.urlsplit(base)
        require(u.scheme == 'https' and u.hostname and not u.username and not u.password and
                not u.query and not u.fragment and '%' not in u.path and '..' not in u.path.split('/'),
                'Updates require a direct HTTPS origin without credentials or query parameters')
        context=context or ssl.create_default_context()
        require(context.check_hostname and context.verify_mode==ssl.CERT_REQUIRED,
                'HTTPS certificate and hostname verification are required')
        self.base = base.rstrip('/') + '/'
        self.opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=context), NoRedirect())

    def fetch(self, relative, maximum):
        require(re.fullmatch(r'(?:objects/[a-f0-9]{64}/)?[a-z.]+', relative) is not None,
                'Unsafe update object path')
        with self.opener.open(self.base+relative, timeout=15) as response:
            require(response.status == 200 and response.headers.get('Content-Encoding', 'identity') == 'identity',
                    'Unexpected update response')
            length = response.headers.get('Content-Length')
            require(length is None or (length.isdecimal() and int(length) <= maximum), 'Update response exceeds limit')
            deadline = time.monotonic()+60
            chunks=[]; size=0
            while True:
                require(time.monotonic() < deadline, 'Update response exceeded its time limit')
                chunk=response.read1(min(64*1024, maximum+1-size))
                if not chunk: break
                size+=len(chunk); require(size <= maximum, 'Update response exceeds limit');chunks.append(chunk)
            require(length is None or size == int(length), 'Truncated update response')
            return b''.join(chunks)


def download(m, transport, output, image=None):
    require(os.geteuid() != 0, 'Download updates as your normal user')
    require(not output.exists() and not output.is_symlink(), 'Download output already exists')
    require(output.parent.is_dir(), 'Download parent does not exist')
    state=m.catalog(); require(state.get('enabled') is True, 'Integration is removed')
    raw=transport.fetch('catalog.json', LIMIT);sig=transport.fetch('catalog.asc', 128*1024)
    key=m.read_limited(m.CONTROL/'release-key.asc',128*1024)
    index=catalog(raw,sig,key); require(raw==encode(index),'Update catalog must use its canonical encoding')
    target=dict(m.identity())
    if image is not None:
        require(isinstance(image,str) and re.fullmatch(r'[0-9]{12}',image),'Invalid requested OS image')
        target['VERSION_ID']=image
    entry=candidate(index,target,state)
    with tempfile.TemporaryDirectory(prefix='.dwarfsctl-download-',dir=output.parent) as temp:
        staging=Path(temp)/'ready';staging.mkdir(mode=0o700)
        (staging/'catalog.json').write_bytes(raw);(staging/'catalog.asc').write_bytes(sig)
        for name,record in entry['files'].items():
            data=transport.fetch('objects/'+entry['release']+'/'+name,record['size'])
            require(len(data)==record['size'] and digest(data)==record['sha256'], 'Update download checksum mismatch')
            (staging/name).write_bytes(data)
        verify_tree(m,staging,target,state)
        # Do not overwrite another download, even if it appeared during the transfer.
        require(not output.exists() and not output.is_symlink(),'Download output appeared during transfer')
        libc=ctypes.CDLL(None,use_errno=True)
        rename=libc.renameat2
        rename.argtypes=(ctypes.c_int,ctypes.c_char_p,ctypes.c_int,ctypes.c_char_p,ctypes.c_uint)
        rename.restype=ctypes.c_int
        if rename(-100,os.fsencode(staging),-100,os.fsencode(output),1):
            number=ctypes.get_errno();raise OSError(number,os.strerror(number))
    return {'result':'downloaded','os':entry['target']['VERSION_ID'],'release':entry['release'],
            'directory':str(output),'activation':'administrator approval and restart required'}


def download_transition(m, transport, output, image):
    require(os.geteuid()!=0,'Download updates as your normal user')
    require(target_ok(dict(m.identity(),VERSION_ID=image)) and image>m.identity()['VERSION_ID'],
            'A qualified future OS image is required')
    require(not output.exists() and not output.is_symlink(),'Download output already exists')
    with tempfile.TemporaryDirectory(prefix='.dwarfsctl-transition-',dir=output.parent) as tmp:
        root=Path(tmp)/'ready';root.mkdir(mode=0o700)
        target=download(m,transport,root/'target',image)
        download(m,transport,root/'fallback',m.identity()['VERSION_ID'])
        require((root/'target/catalog.json').read_bytes()==(root/'fallback/catalog.json').read_bytes(),
                'Catalog changed during transition download; retry')
        libc=ctypes.CDLL(None,use_errno=True);rename=libc.renameat2
        rename.argtypes=(ctypes.c_int,ctypes.c_char_p,ctypes.c_int,ctypes.c_char_p,ctypes.c_uint);rename.restype=ctypes.c_int
        if rename(-100,os.fsencode(root),-100,os.fsencode(output),1):
            number=ctypes.get_errno();raise OSError(number,os.strerror(number))
    return {'result':'transition-downloaded','source':m.identity()['VERSION_ID'],'target':image,
            'release':target['release'],'directory':str(output),'administrator_approval_required':True}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--base-url',required=True);p.add_argument('--output',type=Path,required=True)
    p.add_argument('--image',help='Explicit qualified OS image to prepare before booting')
    p.add_argument('--with-fallback',action='store_true',help='Prepare both target and running-image fallback')
    a=p.parse_args()
    try:
        installed=Path('/var/lib/dwarfsctl-companion/control/manager.py')
        spec=importlib.util.spec_from_file_location('installed_manager',installed)
        m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
        if a.with_fallback:
            result=download_transition(m,Transport(a.base_url),a.output.resolve(),a.image)
        else:result=download(m,Transport(a.base_url),a.output.resolve(),a.image)
        print(json.dumps(result,indent=2))
        return 0
    except (ValueError,OSError,subprocess.SubprocessError) as e:
        print(str(e),file=sys.stderr);return 2


if __name__=='__main__':
    sys.exit(main())
