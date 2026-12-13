#!/bin/bash
# Punteggio e fiducia, reclutamento per reclutamento.

set -u
BASE="risultati_energia"
C="${1:-TestDeltaFinaleAttacchi}"
SOLO_RUN="${2:-}"

FILES=$(ls "$BASE/$C"/ant2_scenario*_r*.log 2>/dev/null)
if [ -z "$FILES" ]; then
    echo "nessun diario dello scenario in $BASE/$C/"
    exit 1
fi
if [ -n "$SOLO_RUN" ]; then
    FILES=$(ls "$BASE/$C"/ant2_scenario*_r"$SOLO_RUN".log 2>/dev/null)
fi

for F in $FILES; do
    RUN=$(echo "$F" | sed 's/.*_r\([0-9]*\)\.log/\1/')
    echo "============================================================================"
    echo "  $C — esecuzione $RUN"
    echo "============================================================================"

    grep "AIUTO" "$F" | awk '
    function pulisci(s) { gsub(/[(),]/, "", s); return s }
    {
        tempo = $1
        richiedente = $2

        vinc = "?"; pvinc = 0
        if (match($0, /scelto [^ ]+ \(punteggio [0-9.]+\)/)) {
            pezzo = substr($0, RSTART, RLENGTH); split(pezzo, a, " ")
            vinc = a[2]; pvinc = pulisci(a[4]) + 0
        }
        printf "\n  t=%-10s %s chiede aiuto   ->   vince %s con %.3f\n", tempo, richiedente, vinc, pvinc

        resto = $0
        if (!match(resto, /candidati [0-9]+: /)) next
        resto = substr(resto, RSTART + RLENGTH)
        if (match(resto, / \| /)) resto = substr(resto, 1, RSTART - 1)

        n = split(resto, voci, ", ")
        conFiducia = 0
        for (i = 1; i <= n; i++) {
            m = split(voci[i], kv, " ")
            if (m < 2) continue
            nome = kv[1]; punt = kv[2] + 0
            fid = -1
            if (m >= 4 && kv[3] ~ /fiducia/) { fid = pulisci(kv[4]) + 0; conFiducia = 1 }
            if (i == 1) {
                if (fid >= 0)
                    printf "      %-10s %9s %9s %12s %s\n", "candidato", "punteggio", "fiducia", "senza fid.", "perso"
                else
                    printf "      %-10s %9s\n", "candidato", "punteggio"
            }
            if (fid > 0) {
                base = punt / fid
                printf "      %-10s %9.3f %9.4f %12.3f %8.3f%s\n", nome, punt, fid, base, base - punt,
                       (nome == vinc ? "   <-- vince" : "")
            }
            else if (fid == 0) {
                printf "      %-10s %9.3f %9.4f %12s %8s%s\n", nome, punt, fid, "-", "-",
                       (nome == vinc ? "   <-- vince" : "")
            }
            else
                printf "      %-10s %9.3f%s\n", nome, punt, (nome == vinc ? "   <-- vince" : "")

            cnt[nome]++; somma[nome] += punt
            if (fid >= 0) { nf[nome]++; sf[nome] += fid }
            if (nome == vinc) vinte[nome]++
        }
    }
    END {
        printf "\n  --- riepilogo per drone ---\n"
        printf "  %-10s %12s %10s %10s %8s\n", "drone", "candidature", "punt.medio", "fid.media", "vinte"
        for (k in cnt)
            printf "  %-10s %12d %10.3f %10s %8d\n", k, cnt[k], somma[k] / cnt[k],
                   (nf[k] ? sprintf("%.4f", sf[k] / nf[k]) : "-"), vinte[k] + 0
    }'
    echo
done

echo "============================================================================"
echo "  Come leggerlo"
echo "============================================================================"
echo "  punteggio   e' il valore finale usato per la scelta, gia' moltiplicato"
echo "              per la fiducia"
echo "  senza fid.  e' punteggio diviso fiducia, cioe' quanto avrebbe ottenuto"
echo "              lo stesso drone senza la metrica"
echo "  perso       e' la differenza fra i due: la punizione espressa in punti"
echo "              di punteggio, che e' il modo piu' diretto di vedere l'effetto"
echo "              della metrica su una singola decisione"
