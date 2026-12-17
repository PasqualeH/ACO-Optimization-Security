#!/usr/bin/env python3
"""
misura_canale.py - quanto del canale WiFi della FANET va ai dati utente e
quanto al traffico di controllo (Fant, Bant, hello, richieste di
reclutamento...), per ogni nodo e in totale.

Per ogni configurazione e ripetizione k legge:
  - risultati_verifica_dati/<config>-...#<k>.sca     (scalari del MAC 802.11)
  - risultati_verifica_dati/dati_hop_<config>_r<k>.csv  (ogni riga = una
    trasmissione di un pacchetto dati utente da parte di un nodo)

Per ogni interfaccia WiFi:
  frame da trasmettere  = pacchetti che il livello IP consegna al MAC
                          (packetReceivedFromUpper: dati + controllo)
  frame dati            = righe di dati_hop con quel nodo e quell'interfaccia
  frame di controllo    = differenza
  ricevuti rovinati     = packetDropIncorrectlyReceived (collisioni/segnale)
  scartati coda / tentativi esauriti

Stima anche il TEMPO DI CANALE (802.11g ERP a 54 Mbps, parametri INET:
slot 9 us, SIFS 10 us, DIFS 28 us, backoff medio 7,5 slot, preambolo 20 us
+ 6 us di estensione, ACK a 24 Mbps). I frame di controllo sono contati sia
come broadcast (senza ACK) sia come unicast (con ACK): il valore vero sta
in mezzo. Le ritrasmissioni non sono contate: e' una stima per confronto.

Uso (da samples/sim_1):
    python3 misura_canale.py risultati_verifica_dati Config r1 r2 ...
    es.: python3 misura_canale.py risultati_verifica_dati RuoliSatG54CCluster2_40 1 2 4
Solo libreria standard di Python 3.
"""
import csv
import glob
import math
import os
import re
import sys
from collections import defaultdict

SLOT, SIFS = 9e-6, 10e-6
DIFS = SIFS + 2 * SLOT
BACKOFF = 7.5 * SLOT
MAC_OVERHEAD_BYTES = 24 + 8 + 4          # intestazione MAC + LLC/SNAP + FCS


def durata_ofdm(byte, bitrate_mbps):
    bits_per_symbol = bitrate_mbps * 4   # simboli da 4 us
    simboli = math.ceil((16 + 8 * byte + 6) / bits_per_symbol)
    return 20e-6 + simboli * 4e-6 + 6e-6


ACK = durata_ofdm(14, 24)


def tempo_frame(byte_ip, con_ack):
    t = DIFS + BACKOFF + durata_ofdm(byte_ip + MAC_OVERHEAD_BYTES, 54)
    if con_ack:
        t += SIFS + ACK
    return t


def ultimo_run(percorso):
    righe = open(percorso, encoding="utf-8", errors="replace").read().splitlines()
    inizi = [i for i, r in enumerate(righe) if r.startswith("run ")]
    return righe[inizi[-1]:] if inizi else righe


def leggi_sca(percorso):
    """{(nodo, interfaccia): {nome scalare: valore}} per i MAC 802.11."""
    out = defaultdict(dict)
    rx = re.compile(r"^[^.]+\.([^.]+)\.(wlan\[\d+\])\.mac$")
    for r in ultimo_run(percorso):
        if not r.startswith("scalar "):
            continue
        p = r.split()
        if len(p) < 4:
            continue
        m = rx.match(p[1])
        if not m:
            continue
        try:
            out[(m.group(1), m.group(2))][p[2]] = float(p[3])
        except ValueError:
            pass
    return out


def leggi_hop(percorso):
    """{(nodo, interfaccia): [numero frame dati, byte totali]}"""
    out = defaultdict(lambda: [0, 0])
    with open(percorso, encoding="utf-8", errors="replace", newline="") as f:
        for riga in csv.DictReader(f, delimiter=";"):
            ifout = riga.get("ifOut", "")
            m = re.match(r"wlan(\d+)$", ifout)
            if not m:
                continue
            chiave = (riga["nodo"], f"wlan[{m.group(1)}]")
            out[chiave][0] += 1
            try:
                out[chiave][1] += int(float(riga.get("byte") or 0))
            except ValueError:
                pass
    return out


def trova_sca(cartella, cfg, k):
    cand = glob.glob(os.path.join(cartella, f"{glob.escape(cfg)}-*#{k}.sca"))
    cand = [c for c in cand if re.search(rf"/{re.escape(cfg)}-[^/]*#{k}\.sca$", c)]
    return cand[0] if cand else None


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        sys.exit(1)
    cartella, cfg, rip = sys.argv[1], sys.argv[2], sys.argv[3:]
    for k in rip:
        sca = trova_sca(cartella, cfg, k)
        hop = os.path.join(cartella, f"dati_hop_{cfg}_r{k}.csv")
        print("=" * 78)
        print(f"{cfg} r{k}")
        if not sca or not os.path.exists(hop):
            print(f"  file mancante: sca={sca} hop={hop if os.path.exists(hop) else 'NON TROVATO'}")
            continue
        mac = leggi_sca(sca)
        dati = leggi_hop(hop)
        righe = []
        tot = defaultdict(float)
        for (nodo, iface), s in mac.items():
            frame_tot = s.get("packetReceivedFromUpper:count", 0.0)
            byte_tot = s.get("packetReceivedFromUpper:sum(packetBytes)", 0.0)
            n_dati, b_dati = dati.get((nodo, iface), (0, 0))
            n_ctrl = max(frame_tot - n_dati, 0.0)
            b_ctrl = max(byte_tot - b_dati, 0.0)
            t_dati = n_dati * tempo_frame(b_dati / n_dati, True) if n_dati else 0.0
            media_ctrl = b_ctrl / n_ctrl if n_ctrl else 0.0
            t_ctrl_b = n_ctrl * tempo_frame(media_ctrl, False) if n_ctrl else 0.0
            t_ctrl_u = n_ctrl * tempo_frame(media_ctrl, True) if n_ctrl else 0.0
            rovinati = s.get("packetDropIncorrectlyReceived:count", 0.0)
            coda = s.get("packetDropQueueOverflow:count", 0.0)
            tentativi = s.get("packetDropRetryLimitReached:count", 0.0)
            righe.append((nodo, iface, frame_tot, n_dati, n_ctrl, media_ctrl,
                          t_dati, t_ctrl_b, t_ctrl_u, rovinati, coda, tentativi))
            canale = "satellite" if iface == "wlan[1]" or nodo.startswith("satellite") else "fanet"
            for nome, v in (("frame", frame_tot), ("dati", n_dati), ("ctrl", n_ctrl),
                            ("b_ctrl", b_ctrl), ("t_dati", t_dati), ("t_ctrl_b", t_ctrl_b),
                            ("t_ctrl_u", t_ctrl_u), ("rovinati", rovinati), ("coda", coda),
                            ("tentativi", tentativi)):
                tot[(canale, nome)] += v

        print("  nodo        if       frame   di cui dati  controllo (byte medi)   "
              "tempo dati  tempo controllo   rovinati  coda piena  tentativi esauriti")
        for r in sorted(righe, key=lambda x: (x[1], x[0])):
            if r[2] == 0 and r[9] == 0:
                continue
            print(f"  {r[0]:<11} {r[1]:<8} {r[2]:7.0f} {r[3]:9.0f}  {r[4]:8.0f} ({r[5]:5.0f} B)   "
                  f"{r[6]:7.2f} s   {r[7]:5.2f}-{r[8]:5.2f} s   {r[9]:8.0f}  {r[10]:8.0f}  {r[11]:6.0f}")
        for canale in ("fanet", "satellite"):
            f = tot[(canale, "frame")]
            if not f:
                continue
            td, tb, tu = tot[(canale, "t_dati")], tot[(canale, "t_ctrl_b")], tot[(canale, "t_ctrl_u")]
            print(f"  TOTALE canale {canale}: frame {f:.0f}, dati {tot[(canale, 'dati')]:.0f} "
                  f"({100 * tot[(canale, 'dati')] / f:.1f}%), controllo {tot[(canale, 'ctrl')]:.0f} "
                  f"({100 * tot[(canale, 'ctrl')] / f:.1f}%)")
            print(f"     tempo di canale stimato: dati {td:.1f} s, controllo {tb:.1f}-{tu:.1f} s "
                  f"-> controllo = {100 * tb / (td + tb):.1f}-{100 * tu / (td + tu):.1f}% del tempo usato")
            print(f"     ricevuti rovinati {tot[(canale, 'rovinati')]:.0f}, scarti per coda piena "
                  f"{tot[(canale, 'coda')]:.0f}, tentativi esauriti {tot[(canale, 'tentativi')]:.0f}")


if __name__ == "__main__":
    main()
