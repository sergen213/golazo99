#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# clang-format check and clang-tidy subset.
#   lint.sh format             files listed in .github/clang-format-files.txt (the code formatted so far;
#                              add a file when you format it, the rest of the tree predates the check)
#   lint.sh tidy BUILD_DIR     bug-finding checks below on the modules in TIDY_DIRS, using the
#                              compile_commands.json of a finished clang build (generated headers)
set -euo pipefail
case ${1:-} in
    format)
        mapfile -t files < <(grep -vE '^\s*(#|$)' .github/clang-format-files.txt)
        for f in "${files[@]}"; do [ -f "$f" ] || { echo "listed but missing: $f" >&2; exit 1; }; done
        clang-format --dry-run --Werror "${files[@]}"
        echo "clang-format: ${#files[@]} files clean"
        ;;
    tidy)
        build=${2:?usage: lint.sh tidy BUILD_DIR}
        # Modules held to the check; simulation/gameplay/ui/presentation are exact ports of the executable
        # whose register-style dead stores and divisions the analyzer flags by design.
        dirs=${TIDY_DIRS:-core|formats|assets|audio|platform|config|input|renderer|net|launcher|app}
        checks='-*,clang-analyzer-core.*,clang-analyzer-cplusplus.*,clang-analyzer-deadcode.DeadStores,'
        checks+='bugprone-use-after-move,bugprone-dangling-handle,bugprone-infinite-loop,bugprone-undelegated-constructor,'
        checks+='bugprone-string-constructor,bugprone-suspicious-memset-usage,bugprone-sizeof-expression,'
        checks+='bugprone-assert-side-effect,bugprone-forward-declaration-namespace,bugprone-incorrect-roundings,'
        checks+='bugprone-integer-division,bugprone-move-forwarding-reference,bugprone-multiple-statement-macro,'
        checks+='bugprone-string-literal-with-embedded-nul,bugprone-suspicious-string-compare,bugprone-unused-raii,'
        checks+='performance-move-const-arg,performance-unnecessary-copy-initialization,misc-redundant-expression'
        run-clang-tidy -p "$build" -quiet -j"$(nproc)" -checks="$checks" -warnings-as-errors='*' \
            -header-filter="$PWD/($dirs)/" "$PWD/($dirs)/"
        ;;
    *) echo "usage: lint.sh format | tidy BUILD_DIR" >&2; exit 2 ;;
esac
