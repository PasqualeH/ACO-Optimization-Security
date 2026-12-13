#!/bin/bash
# Confronto dei quattro scenari: tasso dei controlli e finestra necessaria.

set -u
BASE="${BASE:-risultati_energia}"
CAMPIONI="${CAMPIONI:-30}"
DELTA="${DELTA:-60}"
SCEN="${SCEN:-ScenarioS0 ScenarioS1 ScenarioS2 ScenarioS3 ScenarioS4 ScenarioS5}"
REGOLE="energia:energia posizione:posizione disponibilita:disponibilita falso_aiuto:falso_aiuto banda:banda impronta:impronta hop:hop"

durata_di() {
    case "$1" in
        ScenarioS0|ScenarioS2) echo 120 ;;
        *) echo 300 ;;
    esac
}

tasso() {
    local F
    F=$(ls "$BASE/$1"/ant2_${2}_riepilogo_*.txt 2>/dev/null | head -1)
    [ -z "$F" ] && { echo "-"; return; }
    grep -v '^#' "$F" | awk -v dur="$(durata_di "$1")" '
    NF >= 4 { tot += $2 + $3; if ($NF > 0) { oss += $NF; righe++ } }
    END {
        if (righe == 0 || oss == 0) { print "-"; exit }
        printf "%.3f", tot / righe / (oss / righe) / dur;
    }'
}

echo
printf "%16s" ""
printf "%-36s" "   controlli al secondo per coppia"
printf "   |%-36s" "      secondi per $CAMPIONI campioni"
echo
printf "  %-14s" "regola"
for S in $SCEN; do printf "%9s" "${S#Scenario}"; done
printf "   |"
for S in $SCEN; do printf "%9s" "${S#Scenario}"; done
echo
echo "  ---------------------------------------------------------------------------------------"

for RL in $REGOLE; do
    NOME=${RL%%:*}
    FILE=${RL##*:}
    printf "  %-14s" "$NOME"
    for S in $SCEN; do
        T=$(tasso "$S" "$FILE")
        if [ "$T" = "-" ]; then printf "%9s" "-"; else printf "%9s" "$T"; fi
    done
    printf "   |"
    for S in $SCEN; do
        T=$(tasso "$S" "$FILE")
        if [ "$T" = "-" ] || [ "$T" = "0.000" ]; then
            printf "%9s" "-"
        else
            printf "%9.0f" "$(awk -v t="$T" -v c="$CAMPIONI" 'BEGIN { print c / t }')"
        fi
    done
    echo
done

echo
printf "  %-36s" "istante del primo reclutamento"
for S in $SCEN; do
    F=$(ls "$BASE/$S"/ant2_scenario*_r*.log 2>/dev/null | head -1)
    if [ -z "$F" ]; then printf "%s %-7s" "${S#Scenario}" "-"; continue; fi
    printf "%s %-7s" "${S#Scenario}" "$(grep "AIUTO" "$F" 2>/dev/null | awk '$1+0 > 0 { printf "%.0f s", $1; exit }')"
done
echo

printf "  %-36s" "finestre chiuse prima (Delta $DELTA s)"
for S in $SCEN; do
    F=$(ls "$BASE/$S"/ant2_scenario*_r*.log 2>/dev/null | head -1)
    if [ -z "$F" ]; then printf "%s %-7s" "${S#Scenario}" "-"; continue; fi
    printf "%s %-7s" "${S#Scenario}" "$(grep "AIUTO" "$F" 2>/dev/null | awk -v d="$DELTA" '$1+0 > 0 { printf "%d", int($1 / d); exit }')"
done
echo

minimo_su() {
    local S="$1" ESCL="$2" MIN="" T V
    for RL in $REGOLE; do
        local FILE=${RL##*:}
        case " $ESCL " in *" $FILE "*) continue ;; esac
        T=$(tasso "$S" "$FILE")
        [ "$T" = "-" ] && continue
        V=$(awk -v t="$T" -v d="$DELTA" 'BEGIN { printf "%.1f", t * d }')
        if [ -z "$MIN" ]; then MIN=$V; else MIN=$(awk -v a="$MIN" -v b="$V" 'BEGIN { print (b < a) ? b : a }'); fi
    done
    [ -z "$MIN" ] && MIN="-"
    echo "$MIN"
}

printf "  %-36s" "campioni minimi nella finestra"
for S in $SCEN; do printf "%s %-7s" "${S#Scenario}" "$(minimo_su "$S" "falso_aiuto hop")"; done
echo

printf "  %-36s" "campioni minimi senza impronta"
for S in $SCEN; do printf "%s %-7s" "${S#Scenario}" "$(minimo_su "$S" "falso_aiuto hop impronta")"; done
echo
echo
