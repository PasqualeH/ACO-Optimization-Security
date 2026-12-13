#!/bin/bash
# Throughput dichiarato dai droni nei giri di tracce, prima di una soglia.

set -u
BASE="${BASE:-risultati_energia}"
C="${1:-ScenarioS1}"
FINO="${FINO:-180}"
RUN="${RUN:-0}"

FILES=$(ls "$BASE/$C"/ant2_snapshot*_r"$RUN".log 2>/dev/null)
if [ -z "$FILES" ]; then
    echo "nessuno snapshot in $BASE/$C/"
    exit 1
fi

printf "\n  %-12s %8s %9s %9s %9s %9s %10s\n" drone campioni minimo media massimo "max_band" "ultimo (t)"
echo "  --------------------------------------------------------------------------------"

cat $FILES | awk -v fino="$FINO" '
/^=== / { t = $6; next }
/throughput/ {
    nome = $1
    tp = ""; mb = ""
    for (i = 1; i <= NF; i++) {
        if ($i == "throughput") tp = $(i+1)
        if ($i == "banda") mb = $(i+1)
    }
    if (tp == "" || t == "" || t+0 > fino+0) next
    n[nome]++
    s[nome] += tp
    if (!(nome in mn) || tp+0 < mn[nome]+0) mn[nome] = tp
    if (!(nome in mx) || tp+0 > mx[nome]+0) mx[nome] = tp
    banda[nome] = mb
    if (t+0 >= ultimo_t[nome]+0) { ultimo_t[nome] = t; ultimo[nome] = tp }
}
END {
    for (k in n) printf "  %-12s %8d %9.3f %9.3f %9.3f %9s %7.3f (%.0f)\n", k, n[k], mn[k], s[k]/n[k], mx[k], banda[k], ultimo[k], ultimo_t[k]
}' | sort

echo
echo "  soglia dell'85 per cento:"
cat $FILES | awk -v fino="$FINO" '
/^=== / { t = $6; next }
/throughput/ {
    nome = $1; tp = ""; mb = ""
    for (i = 1; i <= NF; i++) { if ($i == "throughput") tp = $(i+1); if ($i == "banda") mb = $(i+1) }
    if (tp == "" || t == "" || t+0 > fino+0 || mb+0 <= 0) next
    n[nome]++
    if (tp+0 >= 0.85 * mb+0) sopra[nome]++
}
END {
    for (k in n) printf "    %-12s %d campioni su %d sopra la soglia  (%.0f%%)\n", k, sopra[k]+0, n[k], 100*(sopra[k]+0)/n[k]
}' | sort
echo
