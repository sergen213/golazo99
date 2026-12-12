#!/usr/bin/env bash
# Reproducible Ghidra headless workflow for FIFA 99 (see docs/reverse/FUNCTION_MAP.md).
#   run.sh import     create project and auto-analyse FIFA99.EXE, EACSND.DLL, THRASH DLLs
#   run.sh names      apply function and global names to FIFA99.EXE
#   run.sh export     function list, string xrefs, decompiled named functions (+ all.c)
# Environment: GHIDRA_HOME (default /opt/ghidra), F99_ROOT (default /mnt/2nd4TB/FIFA99).
set -euo pipefail
GHIDRA_HOME=${GHIDRA_HOME:-/opt/ghidra}
F99_ROOT=${F99_ROOT:-/mnt/2nd4TB/FIFA99}
HERE=$(cd "$(dirname "$0")" && pwd)
PROJ_DIR=$F99_ROOT/ghidra
RIP=$F99_ROOT/original/rip/FIFA_99
OUT=$F99_ROOT/generated
H="$GHIDRA_HOME/support/analyzeHeadless"
PROGRAMS=(FIFA99.EXE eacsnd.dll D3DA.DLL VOODOOA.DLL VOODOO2A.DLL POWERVRA.DLL RAGEA.DLL VERITEA.DLL dxa.dll)

case "${1:-}" in
import)
    mkdir -p "$PROJ_DIR"
    "$H" "$PROJ_DIR" fifa99 -import "$RIP/FIFA99.EXE" "$RIP/eacsnd.dll" "$RIP"/thrash/*.DLL "$RIP/thrash/dxa.dll" \
        -max-cpu 16 -analysisTimeoutPerFile 7200
    ;;
names)
    "$H" "$PROJ_DIR" fifa99 -process FIFA99.EXE -noanalysis -scriptPath "$HERE" -postScript ApplyNames.java "$HERE/names.csv" "$HERE/globals.csv"
    ;;
export)
    mkdir -p "$OUT/ghidra" "$OUT/decomp"
    for p in "${PROGRAMS[@]}"; do
        "$H" "$PROJ_DIR" fifa99 -process "$p" -noanalysis -readOnly -scriptPath "$HERE" \
            -postScript ExportFunctions.java "$OUT/ghidra/$p.functions.tsv" \
            -postScript ExportStringXrefs.java "$OUT/ghidra/$p.strings.tsv" \
            -postScript ExportReferences.java "$OUT/ghidra/$p.refs.tsv" \
            -postScript ExportDecomp.java "$OUT/decomp" named \
            -postScript ExportDecomp.java "$OUT/decomp" all
    done
    ;;
*)
    echo "usage: $0 import|names|export" >&2
    exit 2
    ;;
esac
