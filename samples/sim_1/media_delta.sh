#!/bin/bash
# Medie per Delta su una campagna con ripetizioni.

set -u
BASE="risultati_energia"
ATTACCANTI="${ATTACCANTI:-adh[3] adh[5] adh[7] adh[9] adh[11] adh[12] adh[13] adh[14]}"
PRINCIPALE="adh[3]"

CONFIGS=("$@")
if [ ${#CONFIGS[@]} -eq 0 ]; then
    CONFIGS=(TestDeltaFinaleOnesto TestDeltaFinaleAttacchi)
fi

for C in "${CONFIGS[@]}"; do
    echo "============================================================================"
    echo "  $C"
    echo "============================================================================"
    RIEP=$(ls "$BASE/$C"/ant2_fiducia_riepilogo*_r*.txt 2>/dev/null)
    SENZA_FIDUCIA=0
    if [ -z "$RIEP" ]; then
        echo "  metrica di fiducia spenta in questa configurazione: si misurano i soli reclutamenti"
        echo
        SENZA_FIDUCIA=1
        RIEP=$(ls "$BASE/$C"/ant2_scenario*_r*.log 2>/dev/null)
        if [ -z "$RIEP" ]; then
            echo "  e nemmeno il diario dello scenario: cartella vuota?"
            echo
            continue
        fi
    fi

    MAPPA=$(mktemp)
    for SCA in "$BASE/$C"/*.sca; do
        [ -f "$SCA" ] || continue
        N=$(grep -m1 "^attr runnumber" "$SCA" 2>/dev/null | awk '{print $3}')
        D=$(grep -m1 "^itervar delta" "$SCA" 2>/dev/null | awk '{print $3}')
        [ -n "$N" ] && [ -n "$D" ] && echo "$N $D" >> "$MAPPA"
    done
    if [ ! -s "$MAPPA" ] && [ "$SENZA_FIDUCIA" = "0" ]; then
        echo "  non riesco a leggere il Delta dai file .sca"
        rm -f "$MAPPA"; echo; continue
    fi

    DATI=$(mktemp)
    REC=$(mktemp)
    for F in $RIEP; do
        RUN=$(echo "$F" | sed 's/.*_r\([0-9]*\)\.\(txt\|log\)/\1/')
        D=$(awk -v n="$RUN" '$1 == n {print $2; exit}' "$MAPPA")
        [ -z "$D" ] && D="spenta"
        [ "$SENZA_FIDUCIA" = "0" ] || D="spenta"

        [ "$SENZA_FIDUCIA" = "0" ] && awk -v d="$D" -v att="$ATTACCANTI" '
        BEGIN { n = split(att, a, " "); for (i = 1; i <= n; i++) mal[a[i]] = 1 }
        /^#/ { next }
        NF >= 10 {
            tipo = ($1 in mal) ? "attaccante" : "onesto"
            printf "%s %s %s %.6f %d %d %d %d\n", d, tipo, $1, $2, $6, $7, $8, $9
        }' "$F" >> "$DATI"

        DIARIO=$(ls "$BASE/$C"/ant2_scenario*_r"$RUN".log 2>/dev/null | head -1)
        [ -n "$DIARIO" ] && grep "AIUTO" "$DIARIO" 2>/dev/null | awk -v d="$D" -v pr="$PRINCIPALE" '
        {
            if (match($0, /scelto [^ ]+ \(punteggio [0-9.]+\)/)) {
                pezzo = substr($0, RSTART, RLENGTH); split(pezzo, a, " ")
                gsub(/[()]/, "", a[4]); gsub(/punteggio/, "", a[4])
                n++; somma += a[4] + 0
                if (a[2] == pr) vinte++
            }
        }
        END { printf "%s %d %d %.6f\n", d, n + 0, vinte + 0, (n ? somma / n : 0) }' >> "$REC"
    done

    if [ "$SENZA_FIDUCIA" = "1" ]; then
        rm -f "$MAPPA" "$DATI"
        echo "  --- reclutamenti, media sulle ripetizioni ---"
        echo "  Delta   reclutamenti   vinti da $PRINCIPALE   punteggio medio del vincitore"
        awk '
        { d = $1; n[d]++; tr[d] += $2; tv[d] += $3; tp[d] += $4 }
        END { for (d in n) printf "  %-7s %12.1f %18.1f %28.3f\n", d, tr[d]/n[d], tv[d]/n[d], tp[d]/n[d] }
        ' "$REC"
        rm -f "$REC"
        echo
        continue
    fi

    echo "  --- fiducia finale, media sulle ripetizioni ---"
    echo "  Delta   attaccanti   onesti   onesti puniti   coppie punite   finestre inutili"
    awk '
    {
        d = $1; tipo = $2; nome = $3; fid = $4 + 0
        fin = $5 + 0; pun = $6 + 0; prem = $7 + 0; noninf = $8 + 0
        delta[d] = 1
        if (tipo == "attaccante") { na[d]++; sa[d] += fid }
        else { no[d]++; so[d] += fid; if (fid < 0.9999) puniti[d]++ }
        if (fid < 0.9999) tuttiPuniti[d]++
        tfin[d] += fin; tnon[d] += noninf
    }
    END {
        n = 0
        for (d in delta) ord[n++] = d
        for (i = 0; i < n; i++)
            for (j = i + 1; j < n; j++) {
                vi = ord[i]; vj = ord[j]
                gsub(/[^0-9.]/, "", vi); gsub(/[^0-9.]/, "", vj)
                if (vi + 0 > vj + 0) { t = ord[i]; ord[i] = ord[j]; ord[j] = t }
            }
        for (i = 0; i < n; i++) {
            d = ord[i]
            printf "  %-7s %10.4f %8.4f %15d %15d %16.1f%%\n", d,
                   (na[d] ? sa[d] / na[d] : 1), (no[d] ? so[d] / no[d] : 1),
                   puniti[d] + 0, tuttiPuniti[d] + 0,
                   (tfin[d] ? 100.0 * tnon[d] / tfin[d] : 0)
        }
    }' "$DATI"

    echo
    echo "  --- reclutamenti, media sulle ripetizioni ---"
    echo "  Delta   reclutamenti   vinti da $PRINCIPALE   punteggio medio del vincitore"
    awk '
    { d = $1; n[d]++; tr[d] += $2; tv[d] += $3; tp[d] += $4 }
    END {
        m = 0
        for (d in n) ord[m++] = d
        for (i = 0; i < m; i++)
            for (j = i + 1; j < m; j++) {
                vi = ord[i]; vj = ord[j]
                gsub(/[^0-9.]/, "", vi); gsub(/[^0-9.]/, "", vj)
                if (vi + 0 > vj + 0) { t = ord[i]; ord[i] = ord[j]; ord[j] = t }
            }
        for (i = 0; i < m; i++) {
            d = ord[i]
            printf "  %-7s %12.1f %18.1f %28.3f\n", d, tr[d] / n[d], tv[d] / n[d], tp[d] / n[d]
        }
    }' "$REC"

    rm -f "$MAPPA" "$DATI" "$REC"
    echo
done

echo "============================================================================"
echo "  Come leggerlo"
echo "============================================================================"
echo "  Nello scenario ONESTO nessun drone attacca, quindi vale la colonna"
echo "  'coppie punite': deve essere ZERO, perche' li' ogni punizione e' un falso"
echo "  positivo, su qualunque drone cada."
echo
echo "  La colonna 'onesti puniti' deve essere ZERO: e' il numero di coppie"
echo "  osservatore-drone in cui un drone onesto ha perso fiducia, cioe' i falsi"
echo "  positivi. Un Delta con falsi positivi non e' utilizzabile, qualunque sia"
echo "  il resto."
echo
echo "  Fra i Delta senza falsi positivi si scegli quello in cui la fiducia verso"
echo "  gli attaccanti e' piu' bassa e i reclutamenti vinti dall'attaccante"
echo "  principale sono meno. Le finestre non informative dicono quanto si spreca:"
echo "  sono finestre in cui nessuna regola aveva prove bastanti e la fiducia non"
echo "  si e' mossa."
