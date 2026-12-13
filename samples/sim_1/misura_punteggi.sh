#!/bin/bash
# Medie dei punteggi di reclutamento.

set -u
BASE="risultati_energia"
CONFIGS=("$@")
if [ ${#CONFIGS[@]} -eq 0 ]; then
    CONFIGS=(TestFinaleOnesto TestFinaleAttacchi)
fi

for C in "${CONFIGS[@]}"; do
    echo "============================================================================"
    echo "  $C"
    echo "============================================================================"
    FILES=$(ls "$BASE/$C"/ant2_scenario*.log 2>/dev/null)
    if [ -z "$FILES" ]; then
        echo "  nessun diario dello scenario in $BASE/$C/"
        echo
        continue
    fi

    grep -h "AIUTO" $FILES | awk '
    {
        if (match($0, /scelto [^ ]+ \(punteggio [0-9.]+\)/)) {
            pezzo = substr($0, RSTART, RLENGTH)
            split(pezzo, a, " ")
            vinc = a[2]                      # nome del vincitore
            gsub(/[()]/, "", a[4]); gsub(/punteggio/, "", a[4])
            pv = a[4] + 0
            nrec++
            sommaVinc += pv
            if (nrec == 1 || pv > maxVinc) maxVinc = pv
            if (nrec == 1 || pv < minVinc) minVinc = pv
            vinte[vinc]++
        }

        resto = $0
        if (match(resto, /candidati [0-9]+: /)) {
            resto = substr(resto, RSTART + RLENGTH)
            if (match(resto, / \| /)) resto = substr(resto, 1, RSTART - 1)
            n = split(resto, voci, ", ")
            for (i = 1; i <= n; i++) {
                if (split(voci[i], kv, " ") < 2) continue
                nome = kv[1]; punt = kv[2] + 0
                if (punt <= 0) continue
                ncand++
                somma += punt
                if (ncand == 1 || punt > maxc) maxc = punt
                if (ncand == 1 || punt < minc) minc = punt
                nNodo[nome]++
                sommaNodo[nome] += punt
                if (!(nome in maxNodo) || punt > maxNodo[nome]) maxNodo[nome] = punt
                if (punt > 1.0) oltre1++
            }
        }
    }
    END {
        if (nrec == 0) { print "  nessun reclutamento nel diario"; print ""; exit }
        printf "  reclutamenti: %d        candidature valutate: %d\n\n", nrec, ncand
        printf "  punteggio di TUTTI i candidati   media %.3f   minimo %.3f   massimo %.3f\n", somma/ncand, minc, maxc
        printf "  punteggio dei soli VINCITORI     media %.3f   minimo %.3f   massimo %.3f\n", sommaVinc/nrec, minVinc, maxVinc
        printf "  candidature con punteggio > 1:   %d su %d", oltre1+0, ncand
        if (oltre1+0 == 0) printf "   (il punteggio resta nei limiti previsti)"
        printf "\n\n"
        print "  --- per drone: media delle proprie candidature ---"
        print "  drone        candidature   media   massimo   reclutamenti vinti"
        for (k in nNodo)
            printf "  %-12s %7d %9.3f %9.3f %12d\n", k, nNodo[k], sommaNodo[k]/nNodo[k], maxNodo[k], vinte[k]+0
    }' | awk 'NR<=8 {print; next} {print | "sort -k3,3nr"}'
    echo
done

echo "============================================================================"
echo "  Come leggerlo"
echo "============================================================================"
echo "  La riga 'candidature con punteggio > 1' verifica la correzione dei pesi:"
echo "  con i quattro pesi a 0,25 e i termini limitati, nessun punteggio puo'"
echo "  superare 1. Se ne compare qualcuno, la correzione non e' attiva."
echo
echo "  Il confronto fra la media dei candidati nello scenario onesto e in quello"
echo "  con attaccanti dice quanto la bugia sposta la scala. Nella tabella per"
echo "  drone, un attaccante si riconosce perche' la sua media e il suo massimo"
echo "  stanno sopra a quelli degli altri, e perche' vince piu' reclutamenti di"
echo "  quanti gliene spetterebbero."
