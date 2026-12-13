#!/bin/bash
# Ogni punizione registrata, con istante, regola e Delta della run.

set -u
BASE="${BASE:-risultati_energia}"
C="${1:-ScenarioS1FinaleOnesto}"

if [ ! -d "$BASE/$C" ]; then
    echo "cartella $BASE/$C non trovata"
    exit 1
fi

for SCA in "$BASE/$C"/*.sca; do
    [ -f "$SCA" ] || continue
    N=$(grep -m1 "^attr runnumber" "$SCA" 2>/dev/null | awk '{print $3}')
    D=$(grep -m1 "^itervar delta" "$SCA" 2>/dev/null | awk '{print $3}')
    [ -z "$N" ] && continue
    L=$(ls "$BASE/$C"/ant2_fiducia_*_r"$N".log 2>/dev/null | grep -v riepilogo | head -1)
    [ -z "$L" ] && continue
    NP=$(grep -vc '^#' "$L" 2>/dev/null || echo 0)
    printf "\n  === run %s  Delta %s  righe %s ===\n" "$N" "${D:-?}" "$NP"
    grep -v '^#' "$L" | head -20
done

echo
echo "  --- istanti delle punizioni, tutti i Delta ---"
for SCA in "$BASE/$C"/*.sca; do
    [ -f "$SCA" ] || continue
    N=$(grep -m1 "^attr runnumber" "$SCA" 2>/dev/null | awk '{print $3}')
    D=$(grep -m1 "^itervar delta" "$SCA" 2>/dev/null | awk '{print $3}')
    L=$(ls "$BASE/$C"/ant2_fiducia_*_r"${N:-x}".log 2>/dev/null | grep -v riepilogo | head -1)
    [ -z "$L" ] && continue
    grep -v '^#' "$L" | awk -v d="${D:-?}" '{ print "    Delta " d "   t=" $1 "   " $2 " -> " $3 }'
done | sort -u
echo
