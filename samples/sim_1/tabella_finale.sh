#!/bin/bash
# Campioni per finestra e tasso di vittoria, quattro Delta, due formulazioni.

set -u
BASE="${BASE:-risultati_energia}"
ATTACCANTI="${ATTACCANTI:-adh[3] adh[5] adh[7] adh[11] adh[12] adh[14]}"
PRIN="${PRIN:-adh[3]}"
TASSI="${TASSI:-ScenarioS1FinaleOnesto}"
SENZA="${SENZA:-ScenarioS1NuovaSenzaFiducia}"

# Delta : configurazione onesta : configurazione con attacchi
PUNTI="
20:ScenarioS1Vecchia20Onesto:ScenarioS1Vecchia20Attacchi:ScenarioS1Nuova20Onesto:ScenarioS1Nuova20Attacchi
35:ScenarioS1VecchiaDelta35Onesto:ScenarioS1VecchiaDelta35Attacchi:ScenarioS1NuovaDelta35Onesto:ScenarioS1NuovaDelta35Attacchi
60:ScenarioS1Vecchia60Onesto:ScenarioS1Vecchia60Attacchi:ScenarioS1Nuova60Onesto:ScenarioS1Nuova60Attacchi
105:ScenarioS1VecchiaOnesto:ScenarioS1VecchiaAttacchi:ScenarioS1NuovaOnesto:ScenarioS1NuovaAttacchi
"

tasso_regola() {
    local F
    F=$(ls "$BASE/$TASSI"/ant2_${1}_riepilogo_*.txt 2>/dev/null | head -1)
    [ -z "$F" ] && { echo "0"; return; }
    grep -v '^#' "$F" | awk '
    NF >= 4 { tot += $2 + $3; if ($NF > 0) { oss += $NF; righe++ } }
    END { if (righe > 0 && oss > 0) printf "%.4f", tot / righe / (oss / righe) / 300; else print "0" }'
}

# fiducia del principale, fiducia degli altri attaccanti, coppie onesti punite
fiducia() {
    local F
    F=$(ls "$BASE/$1"/ant2_fiducia_riepilogo_*.txt 2>/dev/null)
    [ -z "$F" ] && { echo "- - -"; return; }
    local NR
    NR=$(echo "$F" | wc -l | tr -d ' ')
    cat $F | grep -v '^#' | awk -v att="$ATTACCANTI" -v prin="$PRIN" -v nr="$NR" '
    NF >= 10 {
        f = $2 + 0
        if ($1 == prin)              { sp += f; np++ }
        else if (index(att, $1) > 0) { sa += f; na++ }
        else if (f < 0.9995)         { falsi++ }
    }
    END { printf "%.4f %.4f %.1f", (np ? sp/np : -1), (na ? sa/na : -1), (falsi+0)/nr }'
}

# reclutamenti totali e vinti dal principale
recl() {
    local L
    L=$(ls "$BASE/$1"/ant2_scenario*_r*.log 2>/dev/null)
    [ -z "$L" ] && { echo "- -"; return; }
    local NR
    NR=$(echo "$L" | wc -l | tr -d ' ')
    cat $L | grep "AIUTO" | awk -v prin="$PRIN" -v nr="$NR" '
    $1+0 <= 0 { next }
    {
        n++
        i = index($0, "scelto ")
        if (i > 0) { split(substr($0, i + 7), w, /[ \t]+/); if (w[1] == prin) v++ }
    }
    END { printf "%.1f %.1f", n/nr, (v+0)/nr }'
}

TE=$(tasso_regola energia); TP=$(tasso_regola posizione); TB=$(tasso_regola banda)
TI=$(tasso_regola impronta); TH=$(tasso_regola hop)

echo
echo "  Campioni per finestra (controlli concludenti per coppia osservatore-drone)"
echo
printf "  %-14s %9s %9s %9s %9s\n" regola "D=20" "D=35" "D=60" "D=105"
echo "  ------------------------------------------------------------"
for R in "energia:$TE" "posizione:$TP" "banda:$TB" "impronta:$TI" "hop:$TH"; do
    N=${R%%:*}; T=${R##*:}
    printf "  %-14s" "$N"
    for D in 20 35 60 105; do
        printf "%9s" "$(awk -v t="$T" -v d="$D" 'BEGIN { printf "%.1f", t * d }')"
    done
    echo
done
printf "  %-14s" "finestre/300 s"
for D in 20 35 60 105; do printf "%9d" $((300 / D)); done
echo
echo
echo "  la soglia della metrica e 5 campioni: sotto quella la regola esce dal calcolo"

echo
echo "  Efficacia: tasso di vittoria dell'attaccante principale"
echo
printf "  %-7s | %-26s | %-26s\n" "" "formule moltiplicative" "formule additive"
printf "  %-7s | %7s %7s %9s | %7s %7s %9s\n" Delta "$PRIN" falsi+ tasso "$PRIN" falsi+ tasso
echo "  --------+----------------------------+---------------------------"
for P in $PUNTI; do
    D=$(echo "$P" | cut -d: -f1)
    VO=$(echo "$P" | cut -d: -f2); VA=$(echo "$P" | cut -d: -f3)
    NO=$(echo "$P" | cut -d: -f4); NA=$(echo "$P" | cut -d: -f5)
    printf "  %-7s |" "$D s"
    SEP=0
    for PAIR in "$VO:$VA" "$NO:$NA"; do
        [ "$SEP" = "1" ] && printf " |"
        SEP=1
        O=${PAIR%%:*}; A=${PAIR##*:}
        set -- $(fiducia "$A"); FP=$1
        set -- $(fiducia "$O"); FALSI=$3
        set -- $(recl "$A"); TOT=$1; VINTI=$2
        if [ "$TOT" = "-" ] || [ "$FP" = "-" ]; then
            printf " %7s %7s %9s" "-" "-" "-"
        else
            printf " %7s %7s %9s" "$FP" "$FALSI" \
                "$(awk -v v="$VINTI" -v t="$TOT" 'BEGIN { if (t > 0) printf "%.1f%%", 100*v/t; else print "-" }')"
        fi
    done
    echo
done
set -- $(recl "$SENZA")
if [ "$1" != "-" ]; then
    printf "  %-7s | %25s | %25s\n" "spenta" \
        "$(awk -v v="$2" -v t="$1" 'BEGIN { printf "%.1f reclutamenti, %.1f vinti = %.1f%%", t, v, 100*v/t }')" ""
fi
echo
echo "  falsi+ = coppie onesto-osservatore che hanno perso fiducia nello scenario onesto"
echo "  tasso = reclutamenti vinti dall'attaccante principale sul totale, scenario con attacchi"
echo
