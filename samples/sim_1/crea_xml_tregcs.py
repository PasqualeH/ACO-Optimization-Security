#!/usr/bin/env python3
"""
Crea configuration_<N>_5_tregcs.xml partendo da configuration_<N>_5.xml.

Il file nuovo e' identico all'originale, con in piu' due rotte statiche: anche
gat2 e gat3 mandano verso la UPF attraverso il proprio collegamento con iUpf
(rete sim1TreGcs, file TreGcs.ned). Come per gat1, Ant2 legge questa rotta
all'avvio (x2ppp_address) e la GCS annuncia la UPF nella FANET.

Uso (da samples/sim_1):   python3 crea_xml_tregcs.py 5 20
"""
import sys

RIGA_GAT1 = "<route hosts='gat1' destination='upf%ppp0'"
NUOVE = [
    "    <route hosts='gat2' destination='upf%ppp0' netmask='255.255.255.255' gateway='iUpf%ppp2' interface='ppp0' metric='0'/>\n",
    "    <route hosts='gat3' destination='upf%ppp0' netmask='255.255.255.255' gateway='iUpf%ppp3' interface='ppp0' metric='0'/>\n",
]

for n in sys.argv[1:] or ["5", "20"]:
    sorgente = f"configuration_{n}_5.xml"
    destinazione = f"configuration_{n}_5_tregcs.xml"
    righe = open(sorgente).readlines()
    indici = [i for i, r in enumerate(righe) if RIGA_GAT1 in r]
    if len(indici) != 1:
        sys.exit(f"{sorgente}: attesa una sola rotta di gat1 verso la UPF, trovate {len(indici)}. Nessun file scritto.")
    if any("hosts='gat2'" in r or "hosts='gat3'" in r for r in righe):
        sys.exit(f"{sorgente}: contiene gia' rotte di gat2/gat3. Nessun file scritto.")
    i = indici[0] + 1
    righe[i:i] = NUOVE
    with open(destinazione, "w") as f:
        f.writelines(righe)
    print(f"scritto {destinazione} ({len(righe)} righe, 2 rotte aggiunte dopo quella di gat1)")
