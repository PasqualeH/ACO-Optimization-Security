#!/bin/sh
# Lancia una o piu' configurazioni da terminale (Cmdenv), una dopo l'altra,
# con lo stesso comando che usa l'IDE. Dopo ogni simulazione esegue l'analisi.
#   uso:  ./lancia.sh TreGcsTerzo TreGcsDati ...
# Il resoconto di ogni simulazione va in risultati_verifica_dati/log_<config>.txt
cd "$(dirname "$0")" || exit 1
mkdir -p risultati_verifica_dati
for CFG in "$@"; do
    echo "=== $CFG: avvio $(date +%H:%M:%S)"
    ../../scs/out/clang-release/src/scs_run -r 0 -m -u Cmdenv -c "$CFG" -n "../SatelliteSample/SC5GFusion:../SatelliteSample/SatelliteEvaluation:../SatelliteSample/SatelliteOrbit:../SatelliteVehicleSample/SCSV5GFusion:.:../../inet/examples:../../inet/showcases:../../inet/src:../../inet/tests/validation:../../inet/tests/networks:../../inet/tutorials:../../inet_leosatellites/src/inet:../../leosatellites/src/leosatellites:../../os3/src/os3:../../scs_utils/src/scs_utils:../../scs/src/scs:../../scs/src/inet:../../os3_leosatellites/src/os3:../../scs_optional/src/veins_scs:../../scs_optional/src/veins_inet_scs:../../scs_optional/src/node:../../simu5G/emulation:../../simu5G/simulations:../../simu5G/src:../../veins/examples/veins:../../veins/src/veins" -x "inet.common.selfdoc;inet.linklayer.configurator.gatescheduling.z3;inet.emulation;inet.showcases.visualizer.osg;inet.examples.emulation;inet.showcases.emulation;inet.transportlayer.tcp_lwip;inet.applications.voipstream;inet.visualizer.osg;inet.examples.voipstream;simu5g.simulations.LTE.cars;simu5g.simulations.NR.cars;simu5g.nodes.cars" --image-path="../images:../../inet/images:../../simu5G/images:../../veins/images" -l ../../inet/src/INET -l ../../inet_leosatellites/src/inet_leosatellites -l ../../leosatellites/src/leosatellites -l ../../os3/src/os3 -l ../../scs_utils/src/scs_utils -l ../../scs_optional/src/scs_optional -l ../../simu5G/src/simu5g -l ../../veins/src/veins omnetpp.ini > "risultati_verifica_dati/log_$CFG.txt" 2>&1
    if [ $? -eq 0 ]; then
        echo "=== $CFG: finita $(date +%H:%M:%S)"
        python3 analizza_dati.py risultati_verifica_dati "$CFG" 0 > /dev/null && echo "    analisi: risultati_verifica_dati/dati_analisi_${CFG}_r0.txt"
    else
        echo "=== $CFG: ERRORE, ultime righe di risultati_verifica_dati/log_$CFG.txt:"
        tail -5 "risultati_verifica_dati/log_$CFG.txt"
    fi
done
