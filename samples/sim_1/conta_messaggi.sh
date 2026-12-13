#!/bin/bash
# Messaggi scambiati, contati dal diario dello scenario.

set -u
BASE="risultati_energia"
C="${1:-TestFinaleOnesto}"
SOLO_RUN="${2:-}"

FILES=$(ls "$BASE/$C"/ant2_scenario*_r*.log 2>/dev/null)
[ -n "$SOLO_RUN" ] && FILES=$(ls "$BASE/$C"/ant2_scenario*_r"$SOLO_RUN".log 2>/dev/null)
if [ -z "$FILES" ]; then
    echo "nessun diario dello scenario in $BASE/$C/"
    exit 1
fi

for F in $FILES; do
    RUN=$(echo "$F" | sed 's/.*_r\([0-9]*\)\.log/\1/')
    echo "============================================================================"
    echo "  $C — esecuzione $RUN"
    echo "============================================================================"

    awk '
    function pulisci(s) { gsub(/[|,]/, "", s); return s }

    $3 == "FANT" {
        ricevente = $2
        riga = $0
        if (!match(riga, /BANT ricevuti dal FANT precedente: [0-9]+/)) next
        pezzo = substr(riga, RSTART, RLENGTH)
        split(pezzo, q, ": ")
        bantTot[ricevente] += q[2] + 0
        bantRete += q[2] + 0

        resto = substr(riga, RSTART + RLENGTH)
        if (!match(resto, / da /)) next
        resto = substr(resto, RSTART + 4)
        if (match(resto, / \| /)) resto = substr(resto, 1, RSTART - 1)
        n = split(resto, voci, ",")
        for (i = 1; i <= n; i++) {
            gsub(/^[ \t]+|[ \t]+$/, "", voci[i])
            if (voci[i] == "") continue
            m = split(voci[i], kv, " ")
            nome = kv[1]
            quanti = 1
            if (m >= 2 && kv[2] ~ /^x[0-9]+$/) { sub(/^x/, "", kv[2]); quanti = kv[2] + 0 }
            coppia[ricevente " <- " nome] += quanti
            mittentiVisti[ricevente " " nome] = 1
        }
    }

    $3 == "FINE" {
        nodo = $2
        if (match($0, /FANT inviati [0-9]+/)) {
            p = substr($0, RSTART, RLENGTH); split(p, a, " ")
            fantInviati[nodo] = a[3] + 0; fantRete += a[3] + 0
        }
        if (match($0, /BANT ricevuti [0-9]+/)) {
            p = substr($0, RSTART, RLENGTH); split(p, a, " ")
            bantFine[nodo] = a[3] + 0; bantFineRete += a[3] + 0
        }
        nodi[nodo] = 1
    }

    END {
        print ""
        print "  --- totali di rete, dalle righe finali di ogni drone ---"
        printf "      FANT inviati in tutta la rete:   %d\n", fantRete + 0
        printf "      BANT ricevuti in tutta la rete:  %d\n", bantFineRete + 0
        nn = 0
        for (k in nodi) nn++
        if (nn > 0)
            printf "      droni che hanno concluso:        %d\n", nn

        print ""
        print "  --- per drone ---"
        printf "  %-12s %14s %16s %18s\n", "drone", "FANT inviati", "BANT ricevuti", "mittenti distinti"
        for (k in nodi) {
            md = 0
            for (c in mittentiVisti) { split(c, s, " "); if (s[1] == k) md++ }
            printf "  %-12s %14d %16d %18d\n", k, fantInviati[k] + 0, bantFine[k] + 0, md
        }

        print ""
        print "  --- BANT per COPPIA osservatore-drone, contati dal diario ---"
        np = 0; somma = 0
        for (c in coppia) { np++; somma += coppia[c]; v[np] = coppia[c] }
        if (np == 0) { print "      nessuna coppia registrata"; exit }
        for (i = 1; i <= np; i++)
            for (j = i + 1; j <= np; j++)
                if (v[j] < v[i]) { t = v[i]; v[i] = v[j]; v[j] = t }
        printf "      coppie osservate:  %d\n", np
        printf "      BANT per coppia:   media %.1f   minimo %d   mediana %d   massimo %d\n",
               somma / np, v[1], v[int((np + 1) / 2)], v[np]
        print ""
        print "      Questo e il numero che conta per le regole che si attivano su"
        print "      ogni BANT: energia, posizione, disponibilita. Il totale di rete"
        print "      e molto piu alto perche somma tutti i mittenti insieme."
    }' "$F"
    echo
done
