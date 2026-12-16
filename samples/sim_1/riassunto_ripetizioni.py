#!/usr/bin/env python3
"""
Riassunto delle ripetizioni: per ogni configurazione legge i file
dati_analisi_<config>_r<k>.txt e riporta, ripetizione per ripetizione e in
media, la consegna al core e i salti medi dei pacchetti consegnati.

Uso (da samples/sim_1):
    python3 riassunto_ripetizioni.py risultati_verifica_dati RipCCluster2 RipCMisto ...
"""
import glob, os, re, sys, statistics

def leggi(percorso):
    testo = open(percorso, encoding="utf-8", errors="replace").read()
    m = re.search(r"TOTALE: arrivati agli adh (\d+).*?consegnati al core (\d+) = ([\d.]+)%", testo)
    consegna = float(m.group(3)) if m else None
    arrivati = int(m.group(1)) if m else 0
    # salti medi pesati su tutti i gNB
    tot_pkt = tot_salti = 0
    for g, media, dett in re.findall(r"^\s+(gnb\d+): medi ([\d.]+), minimo \d+, massimo \d+\s+\((.*)\)$", testo, re.M):
        n = sum(int(x) for x in re.findall(r"x(\d+)", dett))
        tot_pkt += n
        tot_salti += float(media) * n
    salti = tot_salti / tot_pkt if tot_pkt else None
    spost = re.search(r"Spostamenti di droni: (\d+)", testo)
    anelli = len(re.findall(r"HOP_LIMIT_REACHED", testo))
    return consegna, arrivati, salti, int(spost.group(1)) if spost else 0

cartella = sys.argv[1]
for cfg in sys.argv[2:]:
    file = sorted(glob.glob(os.path.join(cartella, f"dati_analisi_{cfg}_r*.txt")),
                  key=lambda f: int(re.search(r"_r(\d+)\.txt$", f).group(1)))
    print("=" * 70)
    print(f"{cfg}: {len(file)} ripetizioni")
    cons, salt = [], []
    for f in file:
        k = re.search(r"_r(\d+)\.txt$", f).group(1)
        c, a, s, sp = leggi(f)
        print(f"   r{k}: consegna {c if c is not None else '?':>6}%   pacchetti {a:6d}   "
              f"salti medi {s:.2f}   spostamenti di droni {sp}" if s else
              f"   r{k}: consegna {c}%   pacchetti {a}   spostamenti {sp}")
        if c is not None: cons.append(c)
        if s is not None: salt.append(s)
    if cons:
        dev = statistics.stdev(cons) if len(cons) > 1 else 0.0
        print(f"   MEDIA: consegna {statistics.mean(cons):.1f}% (dev. std {dev:.1f}, min {min(cons):.1f}, max {max(cons):.1f})"
              + (f", salti medi {statistics.mean(salt):.2f}" if salt else ""))
