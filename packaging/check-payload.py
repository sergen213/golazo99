#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check an unpacked release tree, including files added after cmake --install."""
import hashlib
import json
from pathlib import Path
import re
import sys

root = Path(sys.argv[1]).resolve(strict=True)
platform = sys.argv[2]
if platform not in ('windows', 'linux'):
    raise SystemExit('expected windows or linux')

assets = {}
for line in Path(__file__).with_name('assets.sha256').read_text().splitlines():
    digest, path = line.split('  ')
    if path.startswith('assets/lighting/'):
        assets['usr/share/fifa99-native/' + path.removeprefix('assets/')] = digest
    elif path.startswith('packaging/icons/') and platform == 'linux':
        assets['usr/share/' + path.removeprefix('packaging/')] = digest

for line in Path(__file__).with_name('menus.sha256').read_text().splitlines():
    digest, path = line.split('  ')
    assets['usr/share/fifa99-native/' + path] = digest

# The Windows port shares a name with the original executable, but not its architecture.
def native_exe(path):
    with path.open('rb') as f:
        header = f.read(64)
        if len(header) != 64 or header[:2] != b'MZ':
            return False
        f.seek(int.from_bytes(header[60:], 'little'))
        return f.read(6) == b'PE\0\0\x64\x86'


def permitted(file, path):
    if path in assets:
        return not file.is_symlink() and hashlib.sha256(file.read_bytes()).hexdigest() == assets.pop(path)
    if path.startswith('usr/share/licenses/fifa99-native/'):
        return not re.search(r'\.(big|fsh|rav|viv|mad|asf|str|bnk|dbi|exe|dll|iso|ico|ffn|crd|mus|lay|vis|sch|wve|bin|sav|db|png|jpe?g|bmp|tga|wav|mp3|ogg|avi|zip|7z|rar|gltf|glb|ini)$', path, re.I)
    if path in ('usr/bin/qt.conf', 'INSTALL.md'):
        return True
    if platform == 'windows':
        if path in ('usr/bin/fifa99.exe', 'usr/bin/fifa99-launcher.exe', 'usr/bin/golazo99-setup.exe'):
            return native_exe(file)
        return path == 'README.txt' or (file.name.lower() != 'vulkan-1.dll' and
            re.fullmatch(r'usr/bin/(?:(?:platforms|styles|tls)/)?[^/]+\.dll', path, re.I))
    if path in ('usr/bin/fifa99', 'usr/bin/fifa99-launcher', 'usr/bin/golazo99-setup',
                'AppRun', 'fifa99', 'fifa99-launcher', '.DirIcon', 'io.github.fifa99native.Launcher.desktop',
                'io.github.fifa99native.Launcher.svg', 'io.github.fifa99native.Launcher.png',
                'usr/share/applications/io.github.fifa99native.Launcher.desktop',
                'usr/share/applications/io.github.fifa99native.Game.desktop',
                'usr/share/metainfo/io.github.fifa99native.Launcher.metainfo.xml'):
        return True
    return not file.name.lower().startswith('libvulkan.so') and re.fullmatch(
        r'usr/(?:lib|plugins/[^/]+)/[^/]+\.so(?:\.[0-9]+)*', path)


for file in root.rglob('*'):
    path = file.relative_to(root).as_posix()
    if file.is_symlink():
        if platform == 'windows' or not file.resolve(strict=True).is_relative_to(root) or not file.is_file():
            raise SystemExit(f'unsafe link: {path}')
    elif file.is_dir():
        continue
    if not file.is_file() or not permitted(file, path):
        raise SystemExit(f'refusing unreviewed package file: {path}')
if assets:
    raise SystemExit(f'missing reviewed assets: {sorted(assets)}')

if '--bundled' in sys.argv:
    directory = root / 'usr/share/licenses/fifa99-native/third-party'
    inventory = json.loads((directory / 'libraries.json').read_text())
    remaining = {str(p.relative_to(root)) for p in (root / 'usr').rglob('*')
                 if p.is_file() and (p.name.lower().endswith('.dll') or '.so' in p.suffixes)}
    for package, entry in inventory.items():
        if not any((directory / package).iterdir()):
            raise SystemExit(f'no notice for {package}')
        for name, digest in entry['files'].items():
            if name not in remaining:
                raise SystemExit(f'missing library: {name}')
            with (root / name).open('rb') as stream:
                if hashlib.file_digest(stream, 'sha256').hexdigest() != digest:
                    raise SystemExit(f'library does not match inventory: {name}')
            remaining.remove(name)
    if remaining:
        raise SystemExit(f'no provenance for: {sorted(remaining)}')
