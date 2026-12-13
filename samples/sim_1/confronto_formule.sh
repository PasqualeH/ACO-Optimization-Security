#!/bin/bash
# Fiducia e reclutamenti con le due formulazioni, affiancate.

set -u
BASE="${BASE:-risultati_energia}"
ATT="${ATT:-adh[3] adh[5] adh[7] adh[11] adh[12] adh[14]}"
PRIN="${PRIN:-adh[3]}"

riga() {
    local C="$1" ETICHETTA="$2"
    local F FID_ATT=0 N_ATT=0 FID_ON=0 N_ON=0 FID_PRIN="-" PUN=0 PREM=0 BASSE=0
    F=$(ls "$BASE/$C"/ant2_fiducia_riepilogo_*.txt 2>/dev/null | head -1)
    if [ -z "$F" ]; then
        printf "  %-26s %10s %10s %10s %10s %10s\n" "$ETICHETTA" "-" "-" "-" "-" "-"
        return
    fi
    read -r FID_PRIN FID_ATT FID_ON BASSE PUN PREM <<EOF
$(grep -v '^#' "$F" | awk -v att="$ATT" -v prin="$PRIN" '
NF >= 8 {
    if ($1 == prin) { sp += $2; np++ }
    if (index(att, $1) > 0) { sa += $2; na++ } else { so += $2; no++ }
    if ($2 < 0.999) basse++
    pun += $7; prem += $8
}
END {
    printf "%.4f %.4f %.4f %d %d %d",
           (np ? sp/np : -1), (na ? sa/na : -1), (no ? so/no : -1), basse, pun, prem
}')
EOF
    printf "  %-26s %10s %10s %10s %10s %10s\n" "$ETICHETTA" "$FID_PRIN" "$FID_ATT" "$FID_ON" "$BASSE" "$PUN"
}

reclutamenti() {
    local C="$1" ETICHETTA="$2" L
    L=$(ls "$BASE/$C"/ant2_scenario*_r*.log 2>/dev/null | head -1)
    if [ -z "$L" ]; then
        printf "  %-26s %12s %12s %12s\n" "$ETICHETTA" "-" "-" "-"
        return
    fi
    grep "AIUTO" "$L" | awk -v e="$ETICHETTA" -v prin="$PRIN" '
    $1+0 <= 0 { next }
    {
        n++
        i = index($0, "scelto ");
        if (i > 0) {
            resto = substr($0, i + 7);
            split(resto, w, /[ \t]+/);
            if (w[1] == prin) vinti++
            j = index(resto, "punteggio ");
            if (j > 0) { split(substr(resto, j + 10), q, /[) \t]+/); pt += q[1]; np++ }
        }
    }
    END { printf "  %-26s %12d %12d %12.3f\n", e, n, vinti+0, (np ? pt/np : 0) }'
}

echo
printf "  %-26s %10s %10s %10s %10s %10s\n" "configurazione" "$PRIN" "attacc." "onesti" "coppie<1" "punizioni"
echo "  ------------------------------------------------------------------------------------"
riga ScenarioS1VecchiaOnesto   "vecchia, onesto"
riga ScenarioS1NuovaOnesto     "nuova, onesto"
echo
riga ScenarioS1VecchiaAttacchi "vecchia, attacchi"
riga ScenarioS1NuovaAttacchi   "nuova, attacchi"
echo
echo "  fiducia media sulle coppie osservatore-drone; coppie<1 = quante hanno perso fiducia"
echo
printf "  %-26s %12s %12s %12s\n" "configurazione" "reclutam." "vinti $PRIN" "punt. medio"
echo "  --------------------------------------------------------------------"
reclutamenti ScenarioS1VecchiaAttacchi "vecchia, attacchi"
reclutamenti ScenarioS1NuovaAttacchi   "nuova, attacchi"
reclutamenti ScenarioS1NuovaSenzaFiducia "senza fiducia"
echo
echo "  una sola esecuzione per configurazione: la fiducia e stabile, i reclutamenti no"
echo
