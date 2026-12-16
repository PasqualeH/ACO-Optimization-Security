#!/usr/bin/env python3
"""
riassunto_capacita.py - consegna "da utente a server" (end-to-end) e punti in
cui si perdono i pacchetti, per una o piu' configurazioni ripetute.

Legge, per ogni configurazione e ripetizione k:
  - risultati_verifica_dati/<config>-#<k>.sca          (scalari di OMNeT++)
  - risultati_verifica_dati/dati_analisi_<config>_r<k>.txt  (se c'e')

e riporta:
  - pacchetti inviati dagli utenti (UDP degli ue1 = VoIP, degli ue2 = dati)
  - pacchetti ricevuti dai server (UDP di server1 e server2)
  - consegna end-to-end = ricevuti / inviati, separata per VoIP e dati
  - dove si perdono: prima di arrivare all'adh (radio 5G + collegamento
    gNodeB->adh), dentro la FANET (adh -> core), code piene per tipo di nodo
  - ritardo medio e MOS medio (VoIP), ritardo medio dei dati

Uso (da samples/sim_1):
    python3 riassunto_capacita.py risultati_verifica_dati Config1 Config2 ...
Solo libreria standard di Python 3.
"""
import glob
import os
import re
import statistics
import sys
from collections import defaultdict


def ultimo_run(percorso):
    """Righe dell'ultimo blocco 'run' del file (se il file e' in append)."""
    righe = open(percorso, encoding="utf-8", errors="replace").read().splitlines()
    inizi = [i for i, r in enumerate(righe) if r.startswith("run ")]
    return righe[inizi[-1]:] if inizi else righe


def leggi_sca(percorso):
    scal = {}                       # (modulo, nome) -> valore
    stat = defaultdict(dict)        # (modulo, nome) -> {campo: valore}
    corrente = None
    for r in ultimo_run(percorso):
        if r.startswith("scalar "):
            p = r.split()
            if len(p) >= 4:
                try:
                    scal[(p[1], p[2])] = float(p[3])
                except ValueError:
                    pass
            corrente = None
        elif r.startswith("statistic "):
            p = r.split()
            corrente = (p[1], p[2]) if len(p) >= 3 else None
        elif r.startswith("field ") and corrente:
            p = r.split()
            if len(p) >= 3:
                try:
                    stat[corrente][p[1]] = float(p[2])
                except ValueError:
                    pass
        elif r and not r.startswith(("attr ", "itervar ", "config ", "bin ", "par ")):
            corrente = None
    return scal, stat


def somma(scal, modulo_re, nome):
    rx = re.compile(modulo_re)
    return sum(v for (m, n), v in scal.items() if n == nome and rx.search(m))


def media_pesata(stat, modulo_re, nome):
    """Media dei 'mean' pesata con 'count' (es. ritardo di tutti i pacchetti)."""
    rx = re.compile(modulo_re)
    tot = n = 0.0
    for (m, nm), campi in stat.items():
        if nm == nome and rx.search(m) and campi.get("count", 0) > 0 and "mean" in campi:
            tot += campi["mean"] * campi["count"]
            n += campi["count"]
    return tot / n if n else None


def media_semplice(stat, modulo_re, nome):
    """Media dei 'mean' fra i moduli (es. MOS medio fra i ricevitori)."""
    rx = re.compile(modulo_re)
    v = [c["mean"] for (m, nm), c in stat.items()
         if nm == nome and rx.search(m) and c.get("count", 0) > 0 and "mean" in c]
    return statistics.mean(v) if v else None


def tipo_nodo(modulo):
    # "sim1.gnb6.ppp.queue" -> "gnb", "sim1.adh[3].wlan[0].mac..." -> "adh wlan"
    p = modulo.split(".")
    nodo = p[1] if len(p) > 1 else modulo
    base = re.sub(r"\[\d+\]|\d+$", "", nodo)
    iface = ""
    for q in p[2:]:
        if q.startswith("wlan"):
            iface = q          # wlan[0] = verso i droni, wlan[1] = verso il satellite
            break
        if q.startswith("ppp"):
            iface = "ppp"
            break
    return f"{base} {iface}".strip(), nodo


def leggi_analisi(percorso):
    if not os.path.exists(percorso):
        return None, None
    t = open(percorso, encoding="utf-8", errors="replace").read()
    m = re.search(r"TOTALE: arrivati agli adh (\d+).*?consegnati al core (\d+)", t)
    return (int(m.group(1)), int(m.group(2))) if m else (None, None)


def pct(a, b):
    return 100.0 * a / b if b else float("nan")


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    cartella = sys.argv[1]
    for cfg in sys.argv[2:]:
        file = glob.glob(os.path.join(cartella, f"{glob.escape(cfg)}-*#*.sca"))
        file = [f for f in file if re.search(rf"/{re.escape(cfg)}-[^/]*#\d+\.sca$", f)]
        file.sort(key=lambda f: int(re.search(r"#(\d+)\.sca$", f).group(1)))
        print("=" * 78)
        print(f"{cfg}: {len(file)} ripetizioni")
        acc = defaultdict(list)
        for f in file:
            k = re.search(r"#(\d+)\.sca$", f).group(1)
            scal, stat = leggi_sca(f)
            inv_v = somma(scal, r"\.ue1\[\d+\]\.udp$", "packetSent:count")
            inv_d = somma(scal, r"\.ue2\[\d+\]\.udp$", "packetSent:count")
            ric_v = somma(scal, r"\.server1\[\d+\]\.udp$", "passedUpPk:count")
            ric_d = somma(scal, r"\.server2\[\d+\]\.udp$", "passedUpPk:count")
            inv, ric = inv_v + inv_d, ric_v + ric_d
            rit_v = media_pesata(stat, r"\.server1\[\d+\]\.app\[\d+\]$", "endToEndDelay:stats")
            rit_d = media_pesata(stat, r"\.server2\[\d+\]\.app\[\d+\]$", "endToEndDelay:histogram")
            mos = media_semplice(stat, r"\.server1\[\d+\]\.app\[\d+\]$", "mos:stats")
            # code piene
            code = defaultdict(float)
            per_nodo = defaultdict(float)
            for (m, n), v in scal.items():
                if n == "droppedPacketsQueueOverflow:count" and v > 0:
                    t, nodo = tipo_nodo(m)
                    code[t] += v
                    per_nodo[f"{nodo} {t.split(' ', 1)[1] if ' ' in t else ''}".strip()] += v
            adh, core = leggi_analisi(os.path.join(cartella, f"dati_analisi_{cfg}_r{k}.txt"))

            print(f"  r{k}: inviati {inv:7.0f}  ricevuti {ric:7.0f}  CONSEGNA END-TO-END {pct(ric, inv):5.1f}%"
                  f"   (VoIP {pct(ric_v, inv_v):5.1f}%, dati {pct(ric_d, inv_d):5.1f}%)")
            if adh is not None and inv:
                print(f"       persi prima dell'adh (radio 5G + gNodeB->adh): {inv - adh:7.0f} ({pct(inv - adh, inv):5.1f}%)"
                      f"   persi nella FANET (adh->core): {adh - core:7.0f} ({pct(adh - core, inv):5.1f}%)")
            ritardi = []
            if rit_v is not None:
                ritardi.append(f"ritardo VoIP {rit_v * 1000:6.1f} ms")
            if rit_d is not None:
                ritardi.append(f"ritardo dati {rit_d * 1000:6.1f} ms")
            if mos is not None:
                ritardi.append(f"MOS {mos:4.2f}")
            if ritardi:
                print("       " + "   ".join(ritardi))
            if code:
                print("       code piene (pacchetti scartati): " +
                      ", ".join(f"{t} {v:.0f}" for t, v in sorted(code.items(), key=lambda x: -x[1])))
                print("       nodi piu' colpiti: " +
                      ", ".join(f"{n} {v:.0f}" for n, v in sorted(per_nodo.items(), key=lambda x: -x[1])[:5]))
            if inv:
                acc["e2e"].append(pct(ric, inv))
            if inv_v:
                acc["voip"].append(pct(ric_v, inv_v))
            if inv_d:
                acc["dati"].append(pct(ric_d, inv_d))
            if adh is not None and inv:
                acc["prima"].append(pct(inv - adh, inv))
                acc["fanet"].append(pct(adh - core, inv))
            if rit_v is not None:
                acc["ritv"].append(rit_v * 1000)
            if rit_d is not None:
                acc["ritd"].append(rit_d * 1000)
            if mos is not None:
                acc["mos"].append(mos)
            acc["gnb"].append(code.get("gnb ppp", 0.0))
        if acc["e2e"]:
            def m(x):
                return statistics.mean(x)

            def d(x):
                return statistics.stdev(x) if len(x) > 1 else 0.0
            print(f"  MEDIA: consegna end-to-end {m(acc['e2e']):.1f}% (dev. std {d(acc['e2e']):.1f})"
                  + (f", VoIP {m(acc['voip']):.1f}%" if acc["voip"] else "")
                  + (f", dati {m(acc['dati']):.1f}%" if acc["dati"] else ""))
            if acc["prima"]:
                print(f"         persi prima dell'adh {m(acc['prima']):.1f}%, persi nella FANET {m(acc['fanet']):.1f}%")
            extra = []
            if acc["ritv"]:
                extra.append(f"ritardo VoIP {m(acc['ritv']):.1f} ms")
            if acc["ritd"]:
                extra.append(f"ritardo dati {m(acc['ritd']):.1f} ms")
            if acc["mos"]:
                extra.append(f"MOS {m(acc['mos']):.2f}")
            extra.append(f"scarti per coda piena sul collegamento gNodeB->adh {m(acc['gnb']):.0f}")
            print("         " + ", ".join(extra))


if __name__ == "__main__":
    main()
