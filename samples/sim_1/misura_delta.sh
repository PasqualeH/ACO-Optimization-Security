#!/bin/bash
# Frequenza dei controlli per regola e finestra necessaria.
set -u

C=${1:-TestFinaleOnesto}
DIR=${DIR:-risultati_energia}
DURATA=${DURATA:-120}
CAMPIONI=${CAMPIONI:-30}
FINESTRA=${FINESTRA:-20}
SOGLIA=${SOGLIA:-5}
SOGLIA_AIUTO=${SOGLIA_AIUTO:-1}

if [ ! -d "$DIR/$C" ]; then
    echo "cartella $DIR/$C non trovata"
    exit 1
fi

REGOLE="energia:r1_energia posizione:r2_posizione disponibilita:r3_disponib falso_aiuto:r4_aiuto banda:r5_banda impronta:r0_impronta hop:r6_hop"

echo "============================================================================"
echo "  $C   (durata $DURATA s, finestra scelta $FINESTRA s)"
echo "============================================================================"
echo
printf "  %-14s %10s %9s %12s %10s %10s %9s\n" regola controlli "per_copp" "Delta_per_$CAMPIONI" "loc_$FINESTRA""s" "rete_$FINESTRA""s" "nel_calcolo"
echo "  -------------------------------------------------------------------------------------------"

for RL in $REGOLE; do
    FILE=${RL%%:*}
    NOME=${RL##*:}
    F=$(ls "$DIR/$C"/ant2_${FILE}_riepilogo_*.txt 2>/dev/null | head -1)
    [ -z "$F" ] && { printf "  %-14s %10s\n" "$NOME" "(assente)"; continue; }

    SOG=$SOGLIA
    [ "$NOME" = "r4_aiuto" ] && SOG=$SOGLIA_AIUTO
    grep -v '^#' "$F" | awk -v nome="$NOME" -v dur="$DURATA" -v camp="$CAMPIONI" -v fin="$FINESTRA" -v sog="$SOG" '
    NF >= 4 {
        tot += $2 + $3;              # controlli conclusivi su questo drone
        oss = $NF;                   # quanti nodi lo hanno controllato
        if (oss > 0) { somma_oss += oss; righe++ }
    }
    END {
        if (righe == 0) { printf "  %-14s %10s\n", nome, "(vuoto)"; exit }
        oss_medi = somma_oss / righe;
        per_coppia = (oss_medi > 0) ? tot / righe / oss_medi : 0;
        al_sec = per_coppia / dur;
        if (al_sec > 0) delta = camp / al_sec; else delta = -1;
        aFinestra = al_sec * fin;
        aRete = aFinestra * oss_medi;
        printf "  %-14s %10d %9.2f ", nome, tot, per_coppia;
        if (delta < 0)        printf "%12s", "mai";
        else if (delta < 300) printf "%10.0f s", delta;
        else                  printf "%9.1f min", delta / 60;
        if (aFinestra >= sog)   esito = "si";
        else if (sog <= 1)      esito = "a evento";
        else                    esito = "NO";
        printf " %10.1f %10.1f %9s\n", aFinestra, aRete, esito;
    }'
done

echo
echo "  Legenda:"
echo "    controlli    superati + violati su tutta la rete; dubbi e non applicabili esclusi"
echo "    per_copp     controlli per coppia osservatore-drone in $DURATA s"
echo "    Delta_per_$CAMPIONI quanto dovrebbe durare la finestra per arrivare a $CAMPIONI campioni"
echo "    loc_$FINESTRA""s      campioni che UN osservatore raccoglie su UN drone nella finestra"
echo "    rete_$FINESTRA""s     interazioni complessive con quel drone nella finestra, sommando"
echo "                 tutti gli osservatori"
echo "    nel_calcolo  se la regola entra nel calcolo della fiducia: serve la soglia di"
echo "                 $SOGLIA campioni, che scende a $SOGLIA_AIUTO per il falso aiuto perche e binario"
echo "                 per costruzione; a evento significa che conta quando scatta"
echo
echo "  --- distribuzione per drone (controlli conclusivi per coppia) ---"
for RL in $REGOLE; do
    FILE=${RL%%:*}
    NOME=${RL##*:}
    F=$(ls "$DIR/$C"/ant2_${FILE}_riepilogo_*.txt 2>/dev/null | head -1)
    [ -z "$F" ] && continue
    echo -n "  $NOME: "
    grep -v '^#' "$F" | awk '
    NF >= 4 && $NF > 0 { v[n++] = ($2 + $3) / $NF }
    END {
        if (n == 0) { print "(vuoto)"; exit }
        for (i = 0; i < n; i++) for (j = i+1; j < n; j++) if (v[j] < v[i]) { t = v[i]; v[i] = v[j]; v[j] = t }
        printf "minimo %.2f   mediana %.2f   massimo %.2f   (%d droni)\n", v[0], v[int(n/2)], v[n-1], n;
    }'
done
