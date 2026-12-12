#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record installed package metadata and notices for the actual library/plugin closure."""
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

stage = Path(sys.argv[1])
windows = sys.argv[2] == 'windows'
source = Path(sys.argv[3])  # MSYS2 sysroot or the Qt plugin directory
notices = Path(__file__).with_name('notices')
output = stage / 'usr/share/licenses/fifa99-native/third-party'
output.mkdir(parents=True)
libraries = defaultdict(list)


def digest(file):
    with file.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def copy_notices(package, files):
    folder = output / package
    folder.mkdir()
    for file in files:
        if file.is_file() and file.stat().st_size:
            shutil.copyfile(file, folder / file.name)
    if not any(folder.iterdir()):
        raise SystemExit(f'no licence text for {package}')


def pacman_fields(directory):
    fields = {}
    for section in (directory / 'desc').read_text().strip().split('\n\n'):
        if not section.strip():
            continue
        name, *values = section.strip().splitlines()
        fields[name.strip('%')] = ' '.join(values)
    return fields


if windows:
    # Exact owner from the local package database, not a fuzzy match on the DLL filename.
    owners = {}
    for listing in (source / 'var/lib/pacman/local').glob('*/files'):
        for line in listing.read_text().splitlines():
            if line.endswith(('.dll', '/makensis.exe')):
                owners[line] = listing.parent
    libraries[owners['ucrt64/bin/makensis.exe']] = []  # NSIS runtime embedded in Setup
    for dll in (stage / 'usr/bin').rglob('*.dll'):
        if re.fullmatch(r'(avcodec|avutil|swscale)-\d+\.dll', dll.name):
            libraries['ffmpeg'].append(dll)
            continue
        path = dll.relative_to(stage / 'usr/bin')
        prefix = 'ucrt64/bin/' if path.parent == Path('.') else 'ucrt64/share/qt6/plugins/'
        libraries[owners[prefix + str(path)]].append(dll)
else:
    host = {}
    for file in (stage / 'usr/lib').glob('*.so*'):
        path = Path('/usr/lib') / file.name
        if not path.exists():
            # linuxdeploy flattens private directories, e.g. libproxy's backend.
            matches = list(Path('/usr/lib').glob('*/' + file.name))
            if len(matches) != 1:
                raise SystemExit(f'cannot identify packaged library: {file}')
            path = matches[0]
        host[str(path)] = file
    for plugin in (stage / 'usr/plugins').rglob('*.so'):
        host[str(source / plugin.relative_to(stage / 'usr/plugins'))] = plugin
    if Path('/var/lib/pacman/local').is_dir():
        owners = subprocess.check_output(['pacman', '-Qo', *host], text=True, env={**os.environ, 'LC_ALL': 'C'})
        for line in owners.splitlines():
            filename, owner = line.rsplit(' is owned by ', 1)
            package, version = owner.split()
            libraries[Path('/var/lib/pacman/local') / f'{package}-{version}'].append(host[filename])
    else:
        owners = subprocess.check_output(['dpkg-query', '-S', *host], text=True)
        for line in owners.splitlines():
            package, filename = line.split(': ', 1)
            libraries[package].append(host[filename])
    shutil.copyfile(notices / 'AppImage.txt', output / 'AppImage.txt')

inventory = {}
for owner, files in libraries.items():
    if windows and owner == 'ffmpeg':
        ffmpeg = source / 'ffmpeg-src'
        version = (ffmpeg / 'RELEASE').read_text().strip()
        config = (ffmpeg / 'config.h').read_text()
        if '#define FFMPEG_LICENSE "LGPL version 2.1 or later"' not in config:
            raise SystemExit('review the Windows FFmpeg licence before packaging')
        package = 'ffmpeg'
        url = f'https://ffmpeg.org/releases/ffmpeg-{version}.tar.xz'
        license_id = 'LGPL-2.1-or-later'
        texts = [ffmpeg / 'COPYING.LGPLv2.1']
    elif isinstance(owner, Path):
        fields = pacman_fields(owner)
        package = fields['NAME'].removeprefix('mingw-w64-ucrt-x86_64-')
        version, url, license_id = fields['VERSION'], fields['URL'], fields['LICENSE']
        prefix = source if windows else Path('/')
        texts = [prefix / line for line in (owner / 'files').read_text().splitlines()
                 if '/share/licenses/' in line and not line.endswith('/')]
        # These notices are outside the distribution's normal package-specific directory.
        if windows and package == 'icu':
            texts.extend((source / 'ucrt64/share/icu').glob('*/LICENSE'))
        if package == 'lz4':
            texts.append(notices / 'LZ4.txt')  # BSD-2-Clause library, not the command-line tool
        if package == 'openal':
            texts.append(Path('/usr/share/licenses/spdx/LGPL-2.0-or-later.txt'))
        # Arch uses common licence texts instead of installing another copy per package.
        aliases = {'GPL2': 'GPL-2.0-only', 'LGPL3': 'LGPL-3.0-only', 'Apache': 'Apache-2.0'}
        for token in license_id.split():
            name = aliases.get(token, token)
            if name.startswith(('LGPL-', 'GPL-', 'Apache-', 'MPL-', 'CC0-')):
                texts.append(Path('/usr/share/licenses/spdx') / (name + '.txt'))
    else:
        package = owner.split(':')[0]
        version = subprocess.check_output(['dpkg-query', '-W', '-f=${Version}', owner], text=True)
        url, license_id = 'See Source in copyright', 'See copyright'
        texts = [Path('/usr/share/doc') / package / 'copyright']
    copy_notices(package, texts)
    inventory[package] = {'version': version, 'upstream': url, 'package_license': license_id,
                          'files': {str(f.relative_to(stage)): digest(f) for f in files}}

(output / 'libraries.json').write_text(json.dumps(inventory, indent=2, sort_keys=True) + '\n')
