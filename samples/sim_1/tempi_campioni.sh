#!/bin/bash
# Secondi necessari a ogni regola per 10, 20, 30 e 40 controlli concludenti.

set -u
BASE="${BASE:-risultati_energia}"
C="${1:-ScenarioS1FinaleOnesto}"
DURATA="${DURATA:-300}"
SOGLIE="${SOGLIE:-10 20 30 40}"
REGOLE="energia posizione disponibilita banda impronta falso_aiuto hop"

if [ ! -d "$BASE/$C" ]; then
    echo "cartella $BASE/$C non trovata"
    exit 1
fi

tasso() {
    local F N=0 S=0
    for F in $(ls "$BASE/$C"/ant2_${1}_riepilogo_*.txt 2>/dev/null); do
        V=$(grep -v '^#' "$F" | awk -v dur="$DURATA" '
        NF >= 4 { tot += $2 + $3; if ($NF > 0) { oss += $NF; righe++ } }
        END { if (righe > 0 && oss > 0) printf "%.6f", tot / righe / (oss / righe) / dur }')
        [ -z "$V" ] && continue
        S=$(awk -v a="$S" -v b="$V" 'BEGIN { print a + b }')
        N=$((N+1))
    done
    [ "$N" = "0" ] && { echo "-"; return; }
    awk -v s="$S" -v n="$N" 'BEGIN { printf "%.4f", s / n }'
}

echo
echo "  $C   (secondi per raccogliere N controlli concludenti su UNA coppia)"
echo
printf "  %-14s %12s" regola "controlli/s"
for N in $SOGLIE; do printf "%12s" "N = $N"; done
echo
echo "  --------------------------------------------------------------------------------"
for R in $REGOLE; do
    T=$(tasso "$R")
    printf "  %-14s %12s" "$R" "$T"
    if [ "$T" = "-" ] || [ "$T" = "0.0000" ]; then
        for N in $SOGLIE; do printf "%12s" "-"; done
    else
        for N in $SOGLIE; do
            printf "%12s" "$(awk -v t="$T" -v n="$N" 'BEGIN {
                s = n / t
                if (s < 600) printf "%.0f s", s
                else if (s < 36000) printf "%.1f min", s / 60
                else printf "%.1f h", s / 3600
            }')"
        done
    fi
    echo
done
echo
echo "  controlli/s = per coppia osservatore-drone, media su tutte le esecuzioni della campagna"
echo "  una finestra unica va tarata sulla regola piu' lenta; una finestra per regola"
echo "  usa il valore della colonna N scelta, regola per regola"
echo
