#!/bin/bash
# Punteggio di reclutamento grezzo, fiducia e punteggio finale, per Delta.

set -u
BASE="${BASE:-risultati_energia}"
C="${1:-ScenarioS1FinaleAttacchi}"
ATTACCANTI="${ATTACCANTI:-adh[3] adh[5] adh[7] adh[9] adh[11] adh[12] adh[13] adh[14]}"
PRINCIPALE="${PRINCIPALE:-adh[3]}"
DETTAGLIO="${DETTAGLIO:-0}"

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
    [ -z "$N" ] && continue
    [ -z "$D" ] && D="spenta"
    L=$(ls "$BASE/$C"/ant2_scenario*_r"$N".log 2>/dev/null | head -1)
    [ -z "$L" ] && continue
    grep "AIUTO" "$L" | awk -v d="$D" -v att="$ATTACCANTI" -v prin="$PRINCIPALE" '
    $1+0 <= 0 { next }
    {
        i = index($0, "candidati");
        if (i == 0) next;
        s = substr($0, i);
        j = index(s, ":");
        s = substr(s, j + 1);
        for (k = 1; k <= 3; k++) {
            j = index(s, "|");
            if (j > 0) { s = substr(s, 1, j - 1); break }
        }
        gsub(/,/, " ", s);
        n = split(s, w, /[ \t]+/);
        for (k = 1; k <= n; k++) {
            if (w[k] !~ /^(adh|gat|satellite)/) continue;
            nome = w[k];
            punt = w[k+1] + 0;
            fid = 1.0;
            if (w[k+2] == "(fiducia") { gsub(/\)/, "", w[k+3]); fid = w[k+3] + 0 }
            if (punt <= 0 || fid <= 0) continue;
            grezzo = punt / fid;
            tipo = "onesto";
            if (index(att, nome) > 0) tipo = "attaccante";
            if (nome == prin) tipo = "principale";
            printf "%s %s %s %.4f %.4f %.4f %s\n", d, tipo, nome, grezzo, fid, punt, $1;
        }
    }' >> "$TMP"
done

if [ ! -s "$TMP" ]; then
    echo "nessuna riga di richiesta d aiuto con i punteggi in $BASE/$C/"
    exit 1
fi

echo
echo "  $C"
echo
printf "  %-10s %-12s %12s %10s %12s %10s\n" Delta categoria "grezzo" "fiducia" "finale" "volte"
echo "  --------------------------------------------------------------------------"
for D in $(awk '{print $1}' "$TMP" | sort -u); do
    for T in principale attaccante onesto; do
        awk -v d="$D" -v t="$T" '$1 == d && $2 == t { g += $4; f += $5; p += $6; n++ }
        END { if (n) printf "  %-10s %-12s %12.3f %10.3f %12.3f %10d\n", d, t, g/n, f/n, p/n, n }' "$TMP" | sed "s/^/ /;s/^ //"
    done
    echo
done
echo "  grezzo = punteggio delle metriche prima della fiducia (finale diviso fiducia)"
echo "  finale = quello che il richiedente confronta per scegliere"
echo "  principale = $PRINCIPALE, riportato a parte; attaccante = gli altri che mentono"

if [ "$DETTAGLIO" = "1" ]; then
    echo
    echo "  --- ogni comparsa di $PRINCIPALE nelle liste dei candidati ---"
    printf "  %-10s %10s %12s %10s %12s\n" Delta "istante" "grezzo" "fiducia" "finale"
    awk -v prin="$PRINCIPALE" '$3 == prin { printf "  %-10s %10.1f %12.3f %10.3f %12.3f\n", $1, $7, $4, $5, $6 }' "$TMP" | sort -k1,1 -k2,2n
fi
echo
