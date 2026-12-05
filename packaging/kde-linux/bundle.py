#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble a version-bound companion from a target-native staging tree."""
import argparse
import gzip
import hashlib
import io
import json
import re
from pathlib import Path
import subprocess
import tarfile
import manager


def pack(payload, output, key, revision, signing_home=None, *, version):
    manager.require(isinstance(version,str) and re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?",version), "An explicit application version is required")
    manager.require(not output.exists(), 'Output bundle already exists')
    target = manager.release(payload / 'usr/lib/extension-release.d/extension-release.dwarfsctl-companion')
    target = {k: target[k] for k in ('ID', 'VERSION_ID', 'ARCHITECTURE')}
    entries = {}
    for p in sorted((payload / 'usr').rglob('*')):
        relative = p.relative_to(payload).as_posix()
        if relative in {'usr/share/dwarfsctl/companion-prototype.json','usr/share/dwarfsctl/companion-staging.json'}:
            continue
        if p.is_symlink():
            entries[relative] = ({'type': 'symlink', 'target': p.readlink().as_posix(), 'mode': 0o777}, None)
        elif p.is_file():
            data = p.read_bytes()
            mode = p.stat().st_mode & 0o777
            entries[relative] = ({'type': 'file', 'size': len(data), 'sha256': manager.digest(data), 'mode': mode}, data)
    info = (json.dumps({'version': version, 'revision': revision, 'target': target},
                       sort_keys=True, indent=2) + '\n').encode()
    entries['usr/share/dwarfsctl/companion-release.json'] = (
        {'type': 'file', 'size': len(info), 'sha256': manager.digest(info), 'mode': 0o644}, info)
    raw = io.BytesIO()
    with gzip.GzipFile(fileobj=raw, mode='wb', mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode='w', format=tarfile.USTAR_FORMAT) as archive:
            for name, (record, data) in sorted(entries.items()):
                member = tarfile.TarInfo(name)
                member.mode = record['mode']
                if record['type'] == 'symlink':
                    member.type = tarfile.SYMTYPE; member.linkname = record['target']
                    archive.addfile(member)
                else:
                    member.size = len(data)
                    archive.addfile(member, io.BytesIO(data))
    archive = raw.getvalue()
    manifest = {'schema': 2, 'app': manager.NAME, 'target': target,
                'signature': 'openpgp', 'channel': 'testing',
                'version': version, 'revision': revision,
                'archive_sha256': manager.digest(archive),
                'files': {name: record for name, (record, _) in sorted(entries.items())}}
    manager.validate_manifest(manifest)
    output.mkdir(parents=True)
    (output / 'payload.tar.gz').write_bytes(archive)
    (output / 'manifest.json').write_text(json.dumps(manifest, sort_keys=True, indent=2) + '\n')
    if key:
        command = ['/usr/bin/gpg', '--no-options', '--batch', '--yes', '--armor', '--digest-algo', 'SHA256']
        if signing_home:
            command += ['--homedir', str(signing_home)]
        subprocess.run(command + ['--detach-sign', '--local-user', key,
                       '--output', str(output / 'manifest.sig'), str(output / 'manifest.json')], check=True)
    return {'bundle': str(output), 'target': target, 'files': len(entries),
            'release': manager.digest((output / 'manifest.json').read_bytes()), 'bytes': len(archive)}


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--payload', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--key', help='Release signing fingerprint; omit to prepare unsigned inputs')
    p.add_argument('--revision', required=True)
    p.add_argument('--version', required=True)
    a = p.parse_args()
    print(json.dumps(pack(a.payload, a.output, a.key, a.revision, version=a.version), indent=2))
