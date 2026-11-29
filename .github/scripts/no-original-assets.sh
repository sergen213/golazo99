#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Refuses original FIFA 99 content in the repository: in the checkout and in every commit of the
# history (needs a full clone: actions/checkout fetch-depth 0). Flags original file types and names,
# images/audio/video outside packaging/icons, and any blob above 1 MiB.
set -euo pipefail
types='\.(big|fsh|rav|viv|mad|asf|str|bnk|dbi|exe|dll|iso|ico|ffn|crd|mus|lay|vis|sch|wve|bin|sav|db|png|jpe?g|bmp|tga|wav|mp3|ogg|avi|zip|7z|rar)$'
# The project's own icon: hicolor PNG renders, and the same renders packed as the Windows executables' icon.
allowed='^packaging/(icons/hicolor/[0-9x]+/apps/io\.github\.fifa99native\.Launcher\.png|windows/golazo99\.ico)$'
bad=0
report() { echo "$1"; bad=1; }

while read -r f; do
    if [[ ${f,,} =~ $types ]] && ! [[ $f =~ $allowed ]]; then report "checkout: $f (original/binary file type)"; fi
done < <(git ls-files)

# Every blob ever committed: path + size.
while read -r size path; do
    [ -n "$path" ] || continue
    if [[ ${path,,} =~ $types ]] && ! [[ $path =~ $allowed ]]; then report "history: $path ($size bytes, file type)"
    elif [ "$size" -gt 1048576 ]; then report "history: $path ($size bytes, > 1 MiB)"; fi
done < <(git rev-list --objects --all | git cat-file --batch-check='%(objecttype) %(objectsize) %(rest)' |
         awk '$1 == "blob" { $1 = ""; print }' | sort -u)

if [ "$bad" = 1 ]; then
    echo "Original game files (or renders of them) must not be committed; see docs/LEGAL.md." >&2
    exit 1
fi
echo "no original assets in the checkout or the history ($(git rev-list --all | wc -l) commits)"
