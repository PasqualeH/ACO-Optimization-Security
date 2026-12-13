#!/bin/bash
#
# percorsi.sh - ricostruisce il percorso dei pacchetti utente dal registro
#               ant2_percorsi_*.log scritto dal parametro pathLog.
#
# Uso:
#   bash percorsi.sh                      # usa tutti i file ant2_percorsi_*.log
#   bash percorsi.sh results/ant2_percorsi_ScenarioX-0.log
#
# Nel registro c'e' una riga per ogni nodo attraversato da ogni pacchetto, con
# l'identificatore d'albero (treeId) che resta lo stesso lungo tutto il
# cammino. Raggruppando le righe per treeId e ordinandole per istante si
# ottiene la catena dei nodi che il pacchetto ha percorso, e quindi il numero
# di salti che ha fatto.
#
# Colonne del registro:
#   1 t   2 nodo   3 mitt   4 dest   5 prec   6 succ   7 intf   8 treeId
#   9 byte  10 nome
#

set -u

if [ $# -gt 0 ]; then
    FILES=("$@")
else
    # Senza argomenti cerco in tutto l'albero dei risultati: il file viene
    # scritto nella cartella indicata da result-dir della configurazione.
    mapfile -t FILES < <(find risultati_energia results . -maxdepth 3 \
                              -name 'ant2_percorsi_*.log' 2>/dev/null | sort -u)
fi

if [ ${#FILES[@]} -eq 0 ]; then
    echo "Nessun file ant2_percorsi_*.log trovato."
    echo "Serve una simulazione lanciata con  **.routing.pathLog = true"
    echo "(configurazioni ScenarioPercorsiStretto e ScenarioPercorsiLargo)."
    exit 1
fi

for f in "${FILES[@]}"; do
    [ -f "$f" ] || continue
    echo "================================================================"
    echo "File: $f"
    echo "================================================================"

    # Ordino per treeId e, dentro ogni treeId, per istante: cosi' l'awk che
    # segue vede le righe di uno stesso pacchetto una dopo l'altra e in ordine
    # cronologico, e puo' ricostruire la catena leggendo il file una volta sola.
    grep -v '^#' "$f" \
      | awk 'NF >= 10' \
      | sort -k8,8n -k1,1g \
      | awk '
        function chiudi() {
            if (tree == "") return
            npac++
            # catena: nodi attraversati in ordine
            salti = n                    # numero di nodi attraversati
            distr[salti]++
            coppia = mitt " -> " dest
            pacCoppia[coppia]++
            saltiCoppia[coppia] += salti
            distrCoppia[coppia "|" salti]++
            cat = ""
            for (i = 1; i <= n; i++) cat = (cat == "" ? nodi[i] : cat " " nodi[i])
            catena[coppia "|" cat]++
            catenaTot[cat]++
            if (senzaRotta) noroute[coppia]++
            n = 0; senzaRotta = 0
        }
        {
            if ($8 != tree) { chiudi(); tree = $8; mitt = $3; dest = $4 }
            n++
            nodi[n] = $2
            if ($6 == "nessuna_rotta") senzaRotta = 1
            righe++
            nodoTot[$2]++
            if ($5 == "locale") ingresso[$2]++
            # adiacenza: nodo precedente -> nodo attuale, con il collegamento su
            # cui il pacchetto e arrivato (campo 11, scritto dalle versioni nuove)
            if (n > 1) {
                via = (NF >= 11 ? $NF : "?")
                adiac[nodi[n-1] " -> " $2 "  su " via "  (" $5 ")"]++
            }
        }
        END {
            chiudi()

            printf "Righe di attraversamento: %d\n", righe
            printf "Pacchetti distinti:       %d\n\n", npac

            print "---- Distribuzione del numero di nodi attraversati ----"
            print "nodi  pacchetti   quota"
            tot = 0
            for (s in distr) tot += distr[s]
            m = 0
            for (s in distr) if (s+0 > m) m = s+0
            for (s = 1; s <= m; s++)
                if (s in distr)
                    printf "%4d  %9d  %5.1f%%\n", s, distr[s], 100.0*distr[s]/tot
            somma = 0
            for (s in distr) somma += (s+0) * distr[s]
            printf "\nMedia nodi attraversati: %.3f\n\n", somma/tot

            print "---- Per coppia mittente -> destinatario ----"
            print "coppia                                pacchetti  nodi_medi  senza_rotta"
            for (c in pacCoppia)
                printf "%-36s  %9d  %9.3f  %11d\n", c, pacCoppia[c],
                       saltiCoppia[c]/pacCoppia[c], (c in noroute ? noroute[c] : 0)
            print ""

            print "---- Percorsi piu frequenti (catena dei nodi attraversati) ----"
            nc = 0
            for (k in catenaTot) { nc++; chiave[nc] = k }
            # ordinamento per frequenza decrescente (semplice selezione)
            for (i = 1; i <= nc; i++)
                for (j = i+1; j <= nc; j++)
                    if (catenaTot[chiave[j]] > catenaTot[chiave[i]]) {
                        t = chiave[i]; chiave[i] = chiave[j]; chiave[j] = t
                    }
            lim = (nc < 20 ? nc : 20)
            for (i = 1; i <= lim; i++)
                printf "%9d  %s\n", catenaTot[chiave[i]], chiave[i]
            print ""

            print "---- Nodi di ingresso nella FANET (prima riga del pacchetto) ----"
            print "(il pacchetto entra qui: non e arrivato via radio da un altro drone)"
            for (nd in ingresso) printf "%-12s %9d\n", nd, ingresso[nd]
            print ""

            print "---- Attraversamenti per nodo ----"
            for (nd in nodoTot) printf "%-12s %9d\n", nd, nodoTot[nd]
            print ""

            print "---- Adiacenze vere: chi consegna a chi, e su quale collegamento ----"
            print "(intfIn = wlan -> salto via radio;  ppp/eth -> salto via cavo)"
            na = 0
            for (k in adiac) { na++; cha[na] = k }
            for (i = 1; i <= na; i++)
                for (j = i+1; j <= na; j++)
                    if (adiac[cha[j]] > adiac[cha[i]]) { z = cha[i]; cha[i] = cha[j]; cha[j] = z }
            la = (na < 30 ? na : 30)
            for (i = 1; i <= la; i++) printf "%9d  %s\n", adiac[cha[i]], cha[i]
        }
      '
    echo ""
done
