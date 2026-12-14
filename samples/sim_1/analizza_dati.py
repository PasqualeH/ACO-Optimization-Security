#!/usr/bin/env python3
"""
analizza_dati.py - legge i file prodotti da Ant2DataObserver e ricostruisce
il percorso dei pacchetti dati degli utenti.

Uso:
    python3 analizza_dati.py <cartella_risultati> <NomeConfig> [run]
Esempio:
    python3 analizza_dati.py risultati_verifica_dati VerificaDati 0

Solo libreria standard di Python 3. Scrive il rapporto a schermo e nel file
dati_analisi_<config>_r<run>.txt nella stessa cartella.
"""
import csv
import os
import sys
from collections import Counter, defaultdict

FINESTRA = 15.0      # secondi osservati dopo ogni spostamento di un drone
PASSO = 5.0          # ampiezza degli intervalli della linea del tempo


def leggi(percorso):
    with open(percorso, newline="") as f:
        return list(csv.DictReader(f, delimiter=";"))


def nodo_base(nome):
    # "gnb3%pppIf" -> "gnb3"
    return nome.split("%")[0]


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    cartella, cfg = sys.argv[1], sys.argv[2]
    run = sys.argv[3] if len(sys.argv) > 3 else "0"
    f_hop = os.path.join(cartella, f"dati_hop_{cfg}_r{run}.csv")
    f_ev = os.path.join(cartella, f"dati_eventi_{cfg}_r{run}.csv")
    hop = leggi(f_hop)
    ev = leggi(f_ev)
    out = []
    p = out.append

    for r in hop:
        r["tempo"] = float(r["tempo"])
    for r in ev:
        r["tempo"] = float(r["tempo"])

    # ---------------------------------------------------------------
    # 1. viaggio di ogni pacchetto (treeId)
    # ---------------------------------------------------------------
    viaggi = defaultdict(list)
    for r in hop:
        viaggi[r["treeId"]].append(r)
    ingresso = {}     # treeId -> riga INGRESSO
    uscita = {}       # treeId -> riga USCITA
    for tid, righe in viaggi.items():
        for r in righe:
            if r["evento"] == "INGRESSO" and tid not in ingresso:
                ingresso[tid] = r
            if r["evento"] == "USCITA":
                uscita[tid] = r

    # adh <-> gNB (dai pacchetti che entrano)
    gnb_di_adh = defaultdict(Counter)
    for r in ingresso.values():
        gnb_di_adh[r["nodo"]][nodo_base(r["srcEsterna"])] += 1

    p("=" * 70)
    p(f"ANALISI DATI UTENTE - config {cfg}, run {run}")
    p("=" * 70)
    p(f"Righe hop: {len(hop)}, pacchetti distinti: {len(viaggi)}, entrati: {len(ingresso)}, "
      f"usciti: {sum(1 for t in ingresso if t in uscita)}")
    p("")
    p("1) Quale gNB entra da quale adh (atteso: gnbK -> adh[K])")
    for a in sorted(gnb_di_adh):
        p(f"   {a}: " + ", ".join(f"{g} x{n}" for g, n in gnb_di_adh[a].most_common()))

    p("")
    p("2) Destinazione esterna e pacchetto interno (primo pacchetto di ogni gNB)")
    visti = set()
    for r in sorted(ingresso.values(), key=lambda x: x["tempo"]):
        g = nodo_base(r["srcEsterna"])
        if g in visti:
            continue
        visti.add(g)
        p(f"   {g}: esterno {r['srcEsterna']} -> {r['dstEsterna']} (GTP={r['gtp']}), "
          f"interno {r['srcInterna']} -> {r['dstInterna']}, nome {r['nome']}")

    # ---------------------------------------------------------------
    # 3. percorsi completi e numero di hop
    # ---------------------------------------------------------------
    p("")
    p("3) Percorsi completi nella FANET (dall'ingresso all'uscita)")
    percorsi = Counter()
    for tid, r0 in ingresso.items():
        nodi = [x["nodo"] for x in sorted(viaggi[tid], key=lambda x: x["tempo"])]
        fine = "OK" if tid in uscita else "PERSO"
        percorsi[(nodo_base(r0["srcEsterna"]), " > ".join(nodi), fine)] += 1
    for (g, per, fine), n in sorted(percorsi.items(), key=lambda kv: (-kv[1])):
        p(f"   {g}: {per} [{fine}] x{n}")
    # salti radio dei pacchetti consegnati (nodi attraversati - 1), per gNB
    salti = {}
    for (g, per, fine), n in percorsi.items():
        if fine != "OK":
            continue
        h = len(per.split(" > ")) - 1
        salti.setdefault(g, Counter())[h] += n
    if salti:
        p("   Salti radio dei pacchetti consegnati (per gNB di ingresso):")
        for g in sorted(salti, key=lambda x: int("".join(c for c in x if c.isdigit()) or 0)):
            c = salti[g]
            tot = sum(c.values())
            media = sum(h * n for h, n in c.items()) / tot
            dett = ", ".join(f"{h} salti x{n}" for h, n in sorted(c.items()))
            p(f"      {g}: medi {media:.2f}, minimo {min(c)}, massimo {max(c)}  ({dett})")

    # ---------------------------------------------------------------
    # 4. next hop usati da ogni adh nel tempo (cambi)
    # ---------------------------------------------------------------
    p("")
    p("4) Cambi di next hop dei pacchetti dati, per nodo")
    ultimo = {}
    for r in sorted(hop, key=lambda x: x["tempo"]):
        if not r["ifOut"].startswith("wlan"):
            continue
        n, v = r["nodo"], r["verso"]
        if ultimo.get(n) != v:
            prima = ultimo.get(n, "(primo)")
            p(f"   t={r['tempo']:8.3f}  {n}: {prima} -> {v}   (feromoni: {r['candidati']})")
            ultimo[n] = v

    # ---------------------------------------------------------------
    # 5. consegna nel tempo
    # ---------------------------------------------------------------
    p("")
    p(f"5) Consegna verso il core per intervalli di {PASSO:.0f} s (per istante di ingresso)")
    entrati_t = Counter()
    usciti_t = Counter()
    for tid, r in ingresso.items():
        k = int(r["tempo"] // PASSO)
        entrati_t[k] += 1
        if tid in uscita:
            usciti_t[k] += 1
    # Pacchetti scartati dall'adh di ingresso PRIMA di essere inoltrati (nessuna
    # rotta verso la UPF): l'osservatore non li conta fra gli "entrati",
    # quindi vanno aggiunti a mano per avere la consegna vera.
    norotta_t = Counter()
    visti = set()
    for r in ev:
        if (r["evento"] == "SCARTO" and r["campo1"] == "dati" and r["campo2"] == "NO_ROUTE_FOUND"
                and r["soggetto"].startswith("adh") and r["campo3"] not in ingresso
                and r["campo3"] not in visti):
            visti.add(r["campo3"])
            norotta_t[int(float(r["tempo"]) // PASSO)] += 1
    tot_e = tot_u = tot_n = 0
    for k in sorted(set(entrati_t) | set(norotta_t)):
        e, u, nr = entrati_t[k], usciti_t[k], norotta_t[k]
        tot_e += e; tot_u += u; tot_n += nr
        p(f"   {k*PASSO:6.0f}-{(k+1)*PASSO:<6.0f} s: entrati {e:6d}  usciti {u:6d}  "
          f"senza rotta all'ingresso {nr:6d}  consegna {100.0*u/max(1, e+nr):6.1f}%")
    p(f"   TOTALE: arrivati agli adh {tot_e+tot_n}, inoltrati {tot_e}, senza rotta all'ingresso {tot_n}, "
      f"consegnati al core {tot_u} = {100.0*tot_u/max(1, tot_e+tot_n):.1f}%")

    # ---------------------------------------------------------------
    # 6. cosa succede dopo ogni spostamento di un drone
    # ---------------------------------------------------------------
    spost = [r for r in ev if r["evento"] == "SPOSTAMENTO"]
    scarti = [r for r in ev if r["evento"] == "SCARTO" and r["campo1"] == "dati"]
    celle = [r for r in ev if r["evento"] == "CELLA"]
    p("")
    p(f"6) Spostamenti di droni: {len(spost)} (finestra osservata dopo ognuno: {FINESTRA:.0f} s)")
    for s in spost:
        t0, a = s["tempo"], s["soggetto"]
        p(f"   t={t0:8.3f}  {a}: {s['campo1']} -> {s['campo2']} (salto {float(s['campo3']):.0f} m)")
        p(f"      feromoni verso la UPF al momento del salto: {s['campo4']}")
        ing = [tid for tid, r in ingresso.items() if r["nodo"] == a and t0 <= r["tempo"] < t0 + FINESTRA]
        ok = [tid for tid in ing if tid in uscita]
        p(f"      pacchetti entrati da {a} nei {FINESTRA:.0f} s successivi: {len(ing)}, arrivati al core: {len(ok)}")
        if ok:
            primo = min(ingresso[tid]["tempo"] for tid in ok)
            p(f"      primo pacchetto consegnato dopo il salto: +{primo - t0:.3f} s")
        nh = Counter(r["verso"] for r in hop
                     if r["nodo"] == a and t0 <= r["tempo"] < t0 + FINESTRA and r["ifOut"].startswith("wlan"))
        if nh:
            p("      next hop usati da " + a + ": " + ", ".join(f"{v} x{n}" for v, n in nh.most_common()))
        sc = Counter((r["soggetto"], r["campo2"]) for r in scarti if t0 <= r["tempo"] < t0 + FINESTRA)
        if sc:
            p("      scarti di dati nella finestra: " + ", ".join(f"{d}|{m} x{n}" for (d, m), n in sc.most_common(8)))
        ho = [r for r in celle if t0 <= r["tempo"] < t0 + FINESTRA and r["campo2"] == "handover"]
        if ho:
            p(f"      handover di UE nella finestra: {len(ho)} (" +
              ", ".join(f"{r['soggetto']}->{r['campo1']}" for r in ho[:10]) + (" ..." if len(ho) > 10 else "") + ")")

    # ---------------------------------------------------------------
    # 7. scarti per tipo
    # ---------------------------------------------------------------
    p("")
    p("7) Scarti di pacchetti dati (nodo | motivo)")
    for (d, m), n in Counter((r["soggetto"], r["campo2"]) for r in scarti).most_common():
        p(f"   {d} | {m}: {n}")

    # ---------------------------------------------------------------
    # 8. feromone di ritorno
    # ---------------------------------------------------------------
    rit = [r for r in ev if r["evento"] == "FEROMONE_RITORNO"]
    p("")
    p(f"8) Voci di feromone 'di ritorno' create dai dati: {len(rit)}")
    for r in rit[:30]:
        p(f"   t={r['tempo']:8.3f} {r['soggetto']}: verso {r['campo1']} via {r['campo2']} "
          f"valore iniziale {r['campo3']} [{r['campo4']}]")
    if len(rit) > 30:
        p(f"   ... altre {len(rit) - 30}")

    # ---------------------------------------------------------------
    # 9. informazioni iniziali
    # ---------------------------------------------------------------
    p("")
    p("9) Informazioni iniziali")
    for r in ev:
        if r["evento"] == "INFO":
            p(f"   {r['soggetto']}: {r['campo1']} {r['campo2']} {r['campo3']}")

    testo = "\n".join(out)
    print(testo)
    with open(os.path.join(cartella, f"dati_analisi_{cfg}_r{run}.txt"), "w") as f:
        f.write(testo + "\n")


if __name__ == "__main__":
    main()
