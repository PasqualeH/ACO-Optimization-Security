#!/bin/bash
# Fiducia e reclutamenti, esecuzione per esecuzione.

set -u
BASE="risultati_energia"
ATTACCANTI="adh[3] adh[5] adh[7] adh[9] adh[11] adh[12] adh[13] adh[14]"
CONFIGS=("$@")
if [ ${#CONFIGS[@]} -eq 0 ]; then
    CONFIGS=(TestDeltaOnesto TestDeltaAttacchi)
fi

for C in "${CONFIGS[@]}"; do
    echo "============================================================================"
    echo "  $C"
    echo "============================================================================"
    RIEP=$(ls "$BASE/$C"/ant2_fiducia_riepilogo*_r*.txt 2>/dev/null | sort -t r -k2 -n)
    if [ -z "$RIEP" ]; then
        echo "  nessun riepilogo della fiducia in $BASE/$C/"
        echo "  (la metrica e' accesa? serve trustEnabled = true)"
        echo
        continue
    fi

    for F in $RIEP; do
        RUN=$(echo "$F" | sed 's/.*_r\([0-9]*\)\.txt/\1/')

        DELTA=""
        for SCA in "$BASE/$C"/*.sca; do
            [ -f "$SCA" ] || continue
            N=$(grep -m1 "^attr runnumber" "$SCA" 2>/dev/null | awk '{print $3}')
            [ "$N" = "$RUN" ] || continue
            DELTA=$(grep -m1 "^itervar delta" "$SCA" 2>/dev/null | awk '{print $3}')
            [ -z "$DELTA" ] && DELTA=$(basename "$SCA" | sed -n "s/.*delta=\\([^,-]*\\).*/\\1/p")
            break
        done
        [ -z "$DELTA" ] && DELTA="(non letto)"

        echo "  --- run $RUN   Delta = $DELTA ---"

        echo "$ATTACCANTI" | tr ' ' '\n' | sed 's/[][]/\\&/g' > /tmp/_att.$$
        awk -v attfile="/tmp/_att.$$" '
        BEGIN { while ((getline l < attfile) > 0) { gsub(/\\/, "", l); att[l] = 1 } }
        /^#/ { next }
        NF >= 9 {
            nome = $1; fid = $2 + 0; conc = $4 + 0
            fin = $6 + 0; pun = $7 + 0; prem = $8 + 0; noninf = $9 + 0
            if (nome in att) { na++; sa += fid; if (na == 1 || fid < mina) mina = fid }
            else             { no++; so += fid; if (no == 1 || fid < mino) mino = fid }
            tot++; tconc += conc; tfin += fin; tpun += pun; tprem += prem; tnon += noninf
            if (fid < 0.999) sospetti[nome] = fid
        }
        END {
            if (tot == 0) { print "      riepilogo vuoto"; exit }
            if (na > 0) printf "      fiducia verso gli ATTACCANTI  media %.4f   minima %.4f   (%d coppie)\n", sa/na, mina, na
            else        printf "      nessun attaccante fra i droni osservati\n"
            if (no > 0) printf "      fiducia verso gli ONESTI      media %.4f   minima %.4f   (%d coppie)\n", so/no, mino, no
            printf "      finestre chiuse %d: %d punizioni, %d premi, %d non informative\n", tfin, tpun, tprem, tnon
            printf "      controlli concludenti entrati nel calcolo: %d\n", tconc
            n = 0
            for (k in sospetti) n++
            if (n == 0) printf "      nessun drone ha perso fiducia\n"
            else {
                printf "      droni con fiducia sotto 1 (media fra osservatori):\n"
                for (k in sospetti) printf "        %-10s %.4f\n", k, sospetti[k]
            }
        }' "$F"
        rm -f /tmp/_att.$$

        DIARIO=$(ls "$BASE/$C"/ant2_scenario*_r"$RUN".log 2>/dev/null | head -1)
        if [ -n "$DIARIO" ] && [ -f "$DIARIO" ]; then
            grep "AIUTO" "$DIARIO" 2>/dev/null | awk '
            {
                if (match($0, /scelto [^ ]+ \(punteggio [0-9.]+\)/)) {
                    pezzo = substr($0, RSTART, RLENGTH); split(pezzo, a, " ")
                    gsub(/[()]/, "", a[4]); gsub(/punteggio/, "", a[4])
                    n++; somma += a[4] + 0; vinte[a[2]]++
                }
            }
            END {
                if (n == 0) { print "      nessun reclutamento"; exit }
                printf "      reclutamenti %d, punteggio medio del vincitore %.3f\n", n, somma/n
                printf "      vincitori:"
                for (k in vinte) printf " %s x%d", k, vinte[k]
                printf "\n"
            }'
        fi
        echo
    done
done

echo "============================================================================"
echo "  Come scegliere il Delta"
echo "============================================================================"
echo "  Un Delta troppo CORTO non raccoglie abbastanza campioni: molte finestre"
echo "  risultano non informative e la fiducia degli attaccanti resta vicina a 1."
echo "  Un Delta troppo LUNGO raccoglie bene ma si aggiorna poche volte, quindi la"
echo "  punizione arriva dopo che i reclutamenti sono gia' stati assegnati."
echo
echo "  Il Delta buono e' il piu' corto fra quelli in cui la fiducia verso gli"
echo "  attaccanti scende in modo netto, quella verso gli onesti resta vicina a 1"
echo "  e le finestre non informative sono poche. Da confrontare poi con i"
echo "  reclutamenti vinti: e' quello che la metrica deve cambiare."
