#!/bin/bash
# Controlli concludenti per coppia e per finestra, regola per regola, a ogni Delta.

set -u
BASE="${BASE:-risultati_energia}"
C="${1:-ScenarioS1FinaleOnesto}"
DURATA="${DURATA:-300}"
DETTAGLIO="${DETTAGLIO:-0}"
REGOLE="energia posizione disponibilita banda impronta falso_aiuto hop"

if [ ! -d "$BASE/$C" ]; then
    echo "cartella $BASE/$C non trovata"
    exit 1
fi

TMP=$(mktemp)
trap 'rm -f "$TMP"' EXIT

for SCA in "$BASE/$C"/*.sca; do
    [ -f "$SCA" ] || continue
    N=$(grep -m1 "^attr runnumber" "$SCA" 2>/dev/null | awk '{print $3}')
    D=$(grep -m1 "^itervar delta" "$SCA" 2>/dev/null | awk '{print $3}' | tr -d 's')
    [ -z "$N" ] || [ -z "$D" ] && continue
    for R in $REGOLE; do
        F=$(ls "$BASE/$C"/ant2_${R}_riepilogo_*_r"$N".txt 2>/dev/null | head -1)
        [ -z "$F" ] && continue
        grep -v '^#' "$F" | awk -v d="$D" -v dur="$DURATA" -v reg="$R" -v run="$N" '
        NF >= 4 { tot += $2 + $3; if ($NF > 0) { oss += $NF; righe++ } }
        END {
            if (righe == 0 || oss == 0) exit
            per_coppia = tot / righe / (oss / righe);
            printf "%s %s %s %.2f\n", d, reg, run, per_coppia / dur * d;
        }' >> "$TMP"
    done
done

if [ ! -s "$TMP" ]; then
    echo "nessun riepilogo con numero di run e itervar delta in $BASE/$C/"
    exit 1
fi

echo
echo "  $C   (controlli concludenti per coppia osservatore-drone in UNA finestra)"
echo

printf "  %-14s" "regola"
for D in $(awk '{print $1}' "$TMP" | sort -n -u); do printf "%12s" "Delta $D s"; done
echo
echo "  --------------------------------------------------------------------"
for R in $REGOLE; do
    printf "  %-14s" "$R"
    for D in $(awk '{print $1}' "$TMP" | sort -n -u); do
        awk -v d="$D" -v r="$R" '$1 == d && $2 == r { s += $4; n++ }
        END { if (n) printf "%12.1f", s/n; else printf "%12s", "-" }' "$TMP"
    done
    echo
done
echo
echo "  media sulle ripetizioni; la soglia della metrica e 5 campioni, 1 per il falso aiuto"

if [ "$DETTAGLIO" = "1" ]; then
    echo
    echo "  --- per singola esecuzione ---"
    printf "  %-14s %8s" "regola" "Delta"
    echo "   valori nelle 5 ripetizioni"
    for D in $(awk '{print $1}' "$TMP" | sort -n -u); do
        for R in $REGOLE; do
            V=$(awk -v d="$D" -v r="$R" '$1 == d && $2 == r { printf "%.1f ", $4 }' "$TMP")
            [ -z "$V" ] && continue
            printf "  %-14s %8s   %s\n" "$R" "$D s" "$V"
        done
    done
fi
echo
