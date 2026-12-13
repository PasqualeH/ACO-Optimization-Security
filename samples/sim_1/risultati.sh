#!/bin/bash
set -u
D=risultati_energia
F=${1:-20}

echo
echo "CONTROLLI PER REGOLA  (TestFinaleOnesto, 120 s)"
printf "  %-14s %11s %10s %11s\n" regola "per coppia" "in ${F}s" "rete ${F}s"
for RL in hop:r6_hop banda:r5_banda energia:r1_energia posizione:r2_posizione \
          disponibilita:r3_disponib impronta:r0_impronta falso_aiuto:r4_aiuto; do
    FILE=${RL%%:*}; NOME=${RL##*:}
    R=$(ls "$D/TestFinaleOnesto"/ant2_${FILE}_riepilogo_*.txt 2>/dev/null | head -1)
    [ -z "$R" ] && continue
    grep -v '^#' "$R" | awk -v n="$NOME" -v f="$F" '
    NF >= 4 { tot += $2 + $3; oss += $NF; r++ }
    END {
        if (r == 0 || oss == 0) exit
        om = oss / r; pc = tot / r / om; w = pc * f / 120
        printf "  %-14s %11.1f %10.1f %11.1f\n", n, pc, w, w * om
    }'
done

echo
echo "SCELTA DEL DELTA  (4 ampiezze x 5 ripetizioni)"
printf "  %-7s %16s %15s %14s\n" Delta "fiducia attacc." "onesti puniti" "adh[3] vince"
TMP=$(mktemp); TMP2=$(mktemp)
for SCA in "$D/TestDeltaFinaleAttacchi"/*.sca "$D/TestDeltaFinaleOnesto"/*.sca; do
    [ -f "$SCA" ] || continue
    N=$(grep -m1 "^attr runnumber" "$SCA" | awk '{print $3}')
    DL=$(grep -m1 "^itervar delta" "$SCA" | awk '{print $3}')
    [ -n "$N" ] && [ -n "$DL" ] && echo "$(dirname "$SCA") $N $DL" >> "$TMP"
done
for C in TestDeltaFinaleAttacchi TestDeltaFinaleOnesto; do
    for R in "$D/$C"/ant2_fiducia_riepilogo*_r*.txt; do
        [ -f "$R" ] || continue
        N=$(echo "$R" | sed 's/.*_r\([0-9]*\)\.txt/\1/')
        DL=$(awk -v d="$D/$C" -v n="$N" '$1 == d && $2 == n {print $3; exit}' "$TMP")
        [ -z "$DL" ] && continue
        grep -v '^#' "$R" | awk -v dl="$DL" -v c="$C" '
        NF >= 10 {
            mal = ($1 == "adh[3]" || $1 == "adh[5]" || $1 == "adh[7]" || $1 == "adh[9]" ||
                   $1 == "adh[11]" || $1 == "adh[12]" || $1 == "adh[13]" || $1 == "adh[14]")
            printf "%s %s %d %.6f\n", dl, c, mal, $2
        }' >> "$TMP2"
    done
done
for C in TestDeltaFinaleAttacchi; do
    for L in "$D/$C"/ant2_scenario*_r*.log; do
        [ -f "$L" ] || continue
        N=$(echo "$L" | sed 's/.*_r\([0-9]*\)\.log/\1/')
        DL=$(awk -v d="$D/$C" -v n="$N" '$1 == d && $2 == n {print $3; exit}' "$TMP")
        [ -z "$DL" ] && continue
        grep "AIUTO" "$L" | awk -v dl="$DL" '
        { if (match($0, /scelto [^ ]+ \(punteggio/)) { p = substr($0, RSTART, RLENGTH); split(p, a, " ")
            n++; if (a[2] == "adh[3]") v++ } }
        END { printf "REC %s %d %d\n", dl, n + 0, v + 0 }' >> "$TMP2"
    done
done
awk '
$1 == "REC" { rn[$2] += $3; rv[$2] += $4; rc[$2]++; next }
{ dl = $1
  if ($2 == "TestDeltaFinaleAttacchi" && $3 == 1) { na[dl]++; sa[dl] += $4 }
  if ($2 == "TestDeltaFinaleOnesto" && $4 < 0.9999) pu[dl]++
  vis[dl] = 1 }
END {
    n = 0; for (d in vis) o[n++] = d
    for (i = 0; i < n; i++) for (j = i + 1; j < n; j++) {
        a = o[i]; b = o[j]; gsub(/[^0-9.]/, "", a); gsub(/[^0-9.]/, "", b)
        if (a + 0 > b + 0) { t = o[i]; o[i] = o[j]; o[j] = t } }
    for (i = 0; i < n; i++) { d = o[i]
        printf "  %-7s %16.3f %15d %14s\n", d, (na[d] ? sa[d]/na[d] : 1), pu[d] + 0,
               (rc[d] ? sprintf("%.1f / %.1f", rv[d]/rc[d], rn[d]/rc[d]) : "-") }
}' "$TMP2"
rm -f "$TMP" "$TMP2"

echo
echo "EFFETTO SUI RECLUTAMENTI  (stesso scenario, stessi attacchi)"
for C in TestAttacchiPrestoSenzaFiducia; do
    ls "$D/$C"/ant2_scenario*_r*.log >/dev/null 2>&1 || continue
    grep -h "AIUTO" "$D/$C"/ant2_scenario*_r*.log | awk '
    { if (match($0, /scelto [^ ]+ \(punteggio/)) { p = substr($0, RSTART, RLENGTH); split(p, a, " ")
        n++; if (a[2] == "adh[3]") v++ } }
    END { if (n) printf "  senza metrica      adh[3] vince %.1f%%  (%d su %d)\n", 100*v/n, v, n }'
done
ls "$D/TestDeltaFinaleAttacchi"/*.sca >/dev/null 2>&1 && {
    T=$(mktemp)
    for SCA in "$D/TestDeltaFinaleAttacchi"/*.sca; do
        N=$(grep -m1 "^attr runnumber" "$SCA" | awk '{print $3}')
        DL=$(grep -m1 "^itervar delta" "$SCA" | awk '{print $3}')
        [ "$DL" = "${F}s" ] && echo "$N" >> "$T"
    done
    for N in $(cat "$T" 2>/dev/null); do
        ls "$D/TestDeltaFinaleAttacchi"/ant2_scenario*_r"$N".log 2>/dev/null
    done | sort -u | xargs -r grep -h "AIUTO" | awk -v f="$F" '
    { if (match($0, /scelto [^ ]+ \(punteggio/)) { p = substr($0, RSTART, RLENGTH); split(p, a, " ")
        n++; if (a[2] == "adh[3]") v++ } }
    END { if (n) printf "  con metrica %-6s adh[3] vince %.1f%%  (%d su %d)\n", f "s", 100*v/n, v, n }'
    rm -f "$T"
}
echo
