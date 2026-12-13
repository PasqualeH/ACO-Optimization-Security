#!/bin/bash
# Fiducia e reclutamenti di una campagna a Delta fisso, media sulle ripetizioni.

set -u
BASE="${BASE:-risultati_energia}"
ATTACCANTI="${ATTACCANTI:-adh[3] adh[5] adh[7] adh[11] adh[12] adh[14]}"
PRINCIPALE="${PRINCIPALE:-adh[3]}"

if [ $# -eq 0 ]; then
    echo "uso: bash riepilogo_campagne.sh <configurazione> [altre...]"
    exit 1
fi

echo
printf "  %-32s %8s %8s %8s %9s %9s %8s %8s\n" \
       configurazione "$PRINCIPALE" attacc. onesti "falsi+" punizioni premi finestre
echo "  --------------------------------------------------------------------------------------------------"

for C in "$@"; do
    D="$BASE/$C"
    if [ ! -d "$D" ]; then
        printf "  %-32s %8s\n" "$C" "(cartella assente)"
        continue
    fi
    F=$(ls "$D"/ant2_fiducia_riepilogo_*.txt 2>/dev/null)
    if [ -z "$F" ]; then
        printf "  %-32s %8s\n" "$C" "(metrica spenta)"
        continue
    fi
    N=$(echo "$F" | wc -l | tr -d ' ')
    cat $F | grep -v '^#' | awk -v c="$C" -v att="$ATTACCANTI" -v prin="$PRINCIPALE" -v nr="$N" '
    NF >= 10 {
        f = $2 + 0
        if ($1 == prin)              { sp += f; np++ }
        else if (index(att, $1) > 0) { sa += f; na++ }
        else                         { so += f; no++; if (f < 0.9995) falsi++ }
        pun += $7; prem += $8; fin += $6; righe++
    }
    END {
        if (righe == 0) { printf "  %-32s %8s\n", c, "(vuoto)"; exit }
        printf "  %-32s %8.4f %8.4f %8.4f %9.1f %9.1f %8.1f %8.1f\n", c,
               (np ? sp/np : -1), (na ? sa/na : -1), (no ? so/no : -1),
               (falsi+0)/nr, pun/nr, prem/nr, fin/righe
    }'
done

echo
echo "  fiducia media sulle coppie osservatore-drone; falsi+ = coppie onesto-osservatore che"
echo "  hanno perso fiducia, per esecuzione; punizioni e premi sono per esecuzione"
echo

printf "  %-32s %12s %12s %14s\n" configurazione reclutam. "vinti $PRINCIPALE" "punt. vincitore"
echo "  ----------------------------------------------------------------------------"
for C in "$@"; do
    D="$BASE/$C"
    L=$(ls "$D"/ant2_scenario*_r*.log 2>/dev/null)
    if [ -z "$L" ]; then
        printf "  %-32s %12s\n" "$C" "-"
        continue
    fi
    N=$(echo "$L" | wc -l | tr -d ' ')
    cat $L | grep "AIUTO" | awk -v c="$C" -v prin="$PRINCIPALE" -v nr="$N" '
    $1+0 <= 0 { next }
    {
        n++
        i = index($0, "scelto ")
        if (i > 0) {
            resto = substr($0, i + 7)
            split(resto, w, /[ \t]+/)
            if (w[1] == prin) vinti++
            j = index(resto, "punteggio ")
            if (j > 0) { split(substr(resto, j + 10), q, /[) \t]+/); pt += q[1]; np++ }
        }
    }
    END { printf "  %-32s %12.1f %12.1f %14.3f\n", c, n/nr, (vinti+0)/nr, (np ? pt/np : 0) }'
done
echo
echo "  medie su $# configurazioni, ogni valore diviso per il numero di esecuzioni trovate"
echo
