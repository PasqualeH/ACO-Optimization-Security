#!/bin/sh
# Lancia piu' ripetizioni (semi diversi) di una o piu' configurazioni, da
# terminale (Cmdenv), una dopo l'altra, e fa l'analisi di ognuna.
#   uso:  ./lancia_ripetizioni.sh NUMERO_RIPETIZIONI Config1 Config2 ...
#   es.:  ./lancia_ripetizioni.sh 3 RipCCluster2 RipCMisto
#   PRIMA=1 ./lancia_ripetizioni.sh 5 ...  parte dalla ripetizione 1 (salta la 0)
# Ripetizione k = seme k (seed-set = ${runnumber} nella sezione General).
# Resoconti in risultati_verifica_dati/log_<config>_r<k>.txt
cd "$(dirname "$0")" || exit 1
mkdir -p risultati_verifica_dati
N="$1"; shift
for CFG in "$@"; do
  RUN=${PRIMA:-0}
  while [ "$RUN" -lt "$N" ]; do
    echo "=== $CFG ripetizione $RUN: avvio $(date +%H:%M:%S)"
    ../../scs/out/clang-release/src/scs_run -r "$RUN" -m -u Cmdenv -c "$CFG" -n "../SatelliteSample/SC5GFusion:../SatelliteSample/SatelliteEvaluation:../SatelliteSample/SatelliteOrbit:../SatelliteVehicleSample/SCSV5GFusion:.:../../inet/examples:../../inet/showcases:../../inet/src:../../inet/tests/validation:../../inet/tests/networks:../../inet/tutorials:../../inet_leosatellites/src/inet:../../leosatellites/src/leosatellites:../../os3/src/os3:../../scs_utils/src/scs_utils:../../scs/src/scs:../../scs/src/inet:../../os3_leosatellites/src/os3:../../scs_optional/src/veins_scs:../../scs_optional/src/veins_inet_scs:../../scs_optional/src/node:../../simu5G/emulation:../../simu5G/simulations:../../simu5G/src:../../veins/examples/veins:../../veins/src/veins" -x "inet.common.selfdoc;inet.linklayer.configurator.gatescheduling.z3;inet.emulation;inet.showcases.visualizer.osg;inet.examples.emulation;inet.showcases.emulation;inet.transportlayer.tcp_lwip;inet.applications.voipstream;inet.visualizer.osg;inet.examples.voipstream;simu5g.simulations.LTE.cars;simu5g.simulations.NR.cars;simu5g.nodes.cars" --image-path="../images:../../inet/images:../../simu5G/images:../../veins/images" -l ../../inet/src/INET -l ../../inet_leosatellites/src/inet_leosatellites -l ../../leosatellites/src/leosatellites -l ../../os3/src/os3 -l ../../scs_utils/src/scs_utils -l ../../scs_optional/src/scs_optional -l ../../simu5G/src/simu5g -l ../../veins/src/veins omnetpp.ini > "risultati_verifica_dati/log_${CFG}_r${RUN}.txt" 2>&1
    if [ $? -eq 0 ]; then
      echo "=== $CFG ripetizione $RUN: finita $(date +%H:%M:%S)"
      python3 analizza_dati.py risultati_verifica_dati "$CFG" "$RUN" > /dev/null
    else
      echo "=== $CFG ripetizione $RUN: ERRORE, ultime righe del log:"
      tail -5 "risultati_verifica_dati/log_${CFG}_r${RUN}.txt"
    fi
    RUN=$((RUN + 1))
  done
done
