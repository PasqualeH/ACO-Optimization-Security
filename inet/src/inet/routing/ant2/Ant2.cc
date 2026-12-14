// General libraries
#include "inet/routing/ant2/Ant2.h"
#include "inet/linklayer/ieee80211/mac/Ieee80211Frame_m.h"
#include "inet/common/IProtocolRegistrationListener.h"
#include "inet/common/ModuleAccess.h"
#include "inet/common/ProtocolTag_m.h"
#include "inet/linklayer/common/InterfaceTag_m.h"
#include "inet/networklayer/common/L3AddressTag_m.h"
#include "inet/networklayer/common/NextHopAddressTag_m.h"
#include "inet/networklayer/contract/ipv4/Ipv4Address.h"
#include "inet/linklayer/common/MacAddressTag_m.h"
#include "inet/common/packet/Packet.h"
#include "inet/networklayer/common/L3AddressResolver.h"
#include "inet/networklayer/common/L3Tools.h"
#include "inet/common/IProtocolRegistrationListener.h"
#include "inet/common/ModuleAccess.h"
#include "inet/common/ProtocolTag_m.h"
#include "inet/common/packet/Packet.h"
#include "inet/common/stlutils.h"
#include "inet/linklayer/common/InterfaceTag_m.h"
#include "inet/networklayer/common/HopLimitTag_m.h"
#include "inet/networklayer/ipv4/IcmpHeader.h"
#include "inet/networklayer/ipv4/Ipv4Header_m.h"
#include "inet/networklayer/ipv4/Ipv4Route.h"
#include "inet/transportlayer/common/L4PortTag_m.h"
#include "inet/transportlayer/contract/udp/UdpControlInfo.h"

// Libraries added for energy measurement
#include "inet/power/management/SimpleEpEnergyManagement.h"
#include "inet/common/StringFormat.h"
#include "inet/common/lifecycle/ModuleOperations.h"

// Libraries added to store vectors and process mathematical operations
#include <unordered_map>
#include <utility>
#include <numeric>


// Libraries added to monitor packets incoming to ipv4 module
#include "inet/networklayer/ipv4/Ipv4.h"
#include "inet/physicallayer/wireless/common/contract/packetlevel/IRadio.h"
#include "inet/common/packet/Packet.h"


// Libraries added to track the packet passing through a node in order to increase the pheromone values
#include "inet/networklayer/arp/ipv4/GlobalArp.h"
#include "inet/common/ModuleAccess.h"
#include "inet/networklayer/common/L3Address.h"
#include <iostream>
#include <fstream>   // aggiunto per il riepilogo di sicurezza scritto su file in finish()


// Libraries added to enable dynamic moblity of UAVs while simulation is running
#include <sstream>   // per comporre i nomi dei file di output per run
#include <sys/stat.h>   // mkdir(), per creare la cartella dei risultati se manca
#include <cerrno>
#include <cstring>   // strcmp/memcpy/memset usati dal livello di sicurezza
#include <cstdlib>
#include <ctime>
#include <cmath>
#include <chrono>
#include <thread>


namespace inet {
namespace ant2 {

Define_Module(Ant2);

/**
 * Riporta un valore nell'intervallo [0,1].
 *
 * Serve ai quattro termini del punteggio di reclutamento. I valori da cui sono
 * calcolati arrivano dai BANT, quindi li dichiara il drone osservato: senza un
 * limite, un termine puo' uscire dall'intervallo previsto sia per come e'
 * costruita la formula sia perche' qualcuno mente, e il punteggio supera il
 * massimo di 1.
 */
static inline double limita01(double v)
{
    if (!(v > 0))   // copre anche il caso NaN
        return 0;
    return v > 1 ? 1 : v;
}

// Definizione dei membri statici usati dalle intestazioni dei file di output.
std::string Ant2::secDescrizione;
std::string Ant2::secTagFile;

const std::string& Ant2::descrizioneSicurezza()
{
    static const std::string nonInizializzata = "configurazione non ancora nota";
    return secDescrizione.empty() ? nonInizializzata : secDescrizione;
}

enum PacketType {
    FANT_PACKET,
    BANT_PACKET,
    REQ_PACKET,
    TRACE_PACKET,  // traceroute delle GCS (snapshot della rete)
    SNAP_PACKET,   // snapshot di un cluster scambiato tra le GCS
    DIGEST_PACKET  // bollettino delle impronte, dalla GCS ai droni del cluster
};

Ant2::ForwardEntry::~ForwardEntry()
{
    if (this->event != nullptr) delete this->event;
    if (this->hello != nullptr) delete this->hello;
}

Ant2::Ant2()
{
}

Ant2::~Ant2()
{
    stop();
    // Dispose of dynamically allocated the objects
    delete event;
    delete forwardList;
    cancelAndDelete(chargeDepartTimer);
    cancelAndDelete(trustWindowTimer);
    cancelAndDelete(traceRoundTimer);
    cancelAndDelete(traceCloseTimer);
    cancelAndDelete(traceRetryTimer);

//    delete Hello;
}

void Ant2::initialize(int stage)
{
    RoutingProtocolBase::initialize(stage);

    // added for energy monitoring
    arrivalSignal = registerSignal("arrival");
    arrivalSignal1 = registerSignal("arrival1");
    arrivalSignal2 = registerSignal("arrival2");
    arrivalSignal3 = registerSignal("arrival3");

    // reads from omnetpp.ini
    if (stage == INITSTAGE_LOCAL) {
        sequencenumber = 0;
        sequencenumber_bant = 0;
        host = getContainingNode(this);
        ift.reference(this, "interfaceTableModule", true);
        rt.reference(this, "routingTableModule", true);

        // added for track the data rate of lower layers
        li = host->getSubmodule("li");
        ipv4_module = host->getSubmodule("ipv4");

        //added for energy measurement
        energyManagement = check_and_cast<inet::power::SimpleEpEnergyManagement *>(getContainingNode(this)->getSubmodule("energyManagement"));

        routeLifetime = par("routeLifetime").doubleValue();
        // Correzioni del routing dei dati utente (P1-P5)
        fixRouteInterface = par("fixRouteInterface").boolValue();
        dataReversePheromone = par("dataReversePheromone").boolValue();
        linkFeedback = par("linkFeedback").boolValue();
        linkBanTime = par("linkBanTime").doubleValueInUnit("s");
        linkBanMax = par("linkBanMax").doubleValueInUnit("s");
        linkFailFactor = par("linkFailFactor").doubleValue();
        linkFailThreshold = par("linkFailThreshold").intValue();
        linkFailWindow = par("linkFailWindow").doubleValueInUnit("s");
        linkBanKeepLast = par("linkBanKeepLast").boolValue();
        gcsAnycast = par("gcsAnycast").boolValue();
        dataProtection = par("dataProtection").boolValue();
        dataCoreNode = par("dataCoreNode").boolValue();
        dataRequireProtection = par("dataRequireProtection").boolValue();
        dataGtpPort = par("dataGtpPort").intValue();
        dataProtocolId = par("dataProtocolId").intValue();
        dataSnoop = par("dataSnoop").boolValue();
        dataTamperProbability = par("dataTamperProbability").doubleValue();
        immediateRouteUpdate = par("immediateRouteUpdate").boolValue();
        moveResetPheromone = par("moveResetPheromone").boolValue();
        moveDecay = par("moveDecay").doubleValue();
        helloInterval = par("helloInterval");

        // NOTA per il livello di sicurezza: il caricamento delle chiavi NON puo'
        // stare qui. A questo punto di initialize(), interface80211ptr e' ancora
        // nullptr (viene assegnato solo dentro Ant2::start(), eseguito dopo).
        // Vedi il blocco spostato in Ant2::start(), subito dopo l'assegnazione
        // di interface80211ptr.
        forwardList = new std::list<ForwardEntry *>();
        event = new cMessage("event");

        // added for Ant
        alpha = par("alpha").doubleValue();
        betaa = par("betaa").doubleValue();
        pheromoneDecayRate = par("pheromoneDecayRate").doubleValue();
        initialPheromoneValue = par("initialPheromoneValue").doubleValue();
        pheromoneIncrement = par("pheromoneIncrement").doubleValue();

        // added to track data rate
        update_throughput_Interval = par("update_throughput_Interval");
        throughputUpdateTimer = new cMessage("throughputUpdateTimer");
        double waitTime = uniform(0, 2);
        update_throughput_Interval = update_throughput_Interval + waitTime;

        //scheduleAfter(update_throughput_Interval, throughputUpdateTimer); // Schedule the timer to trigger every second
        scheduleAfter(waitTime, throughputUpdateTimer); // Schedule the timer to trigger every second

        // added for pheromone update
        double start_pheromone_update = 4 + uniform(0, 2);
        update_pheromone_Interval = par("update_pheromone_Interval");
        pheromoneUpdateTimer = new cMessage("pheromoneUpdateTimer");
        //scheduleAfter(update_throughput_Interval , pheromoneUpdateTimer); // Schedule the timer to trigger every second
        scheduleAfter(start_pheromone_update , pheromoneUpdateTimer); // Schedule the timer to trigger every second

        // added for ipv4 module monitoring
        networkProtocol.reference(this, "networkProtocolModule", true);

        // added for recruiting logic
        allowed_accept_request = par("allowed_accept_request");
        allowed_send_request = par("allowed_send_request");

        //  added for energy
        nominalCapacity = par("nominalCapacity");

        // Correzioni sull'energia (vedi Ant2Energy.h e il parametro legacyEnergy).
        legacyEnergy = par("legacyEnergy").boolValue();
        chargingLogic.setSoglie(par("chargeThreshold").doubleValue(), par("chargeFullThreshold").doubleValue());
        chargingStation = Coord(par("chargingStationX").doubleValueInUnit("m"),
                                par("chargingStationY").doubleValueInUnit("m"),
                                par("chargingStationZ").doubleValueInUnit("m"));
        // Capacita' reale della batteria: si legge il PARAMETRO del modulo
        // energyStorage (e non getNominalEnergyCapacity(), perche' in questo
        // stadio di inizializzazione la batteria potrebbe non essere ancora
        // inizializzata). Se manca, si ricade su nominalCapacity.
        batteryCapacityJ = nominalCapacity;
        if (cModule *storage = host->getSubmodule("energyStorage"))
            if (storage->hasPar("nominalCapacity"))
                batteryCapacityJ = storage->par("nominalCapacity").doubleValueInUnit("J");
        // Generatore della stazione di ricarica: facoltativo. Se il nodo non lo
        // ha (GCS, satellite, oppure ini senza energyGenerator) la ricarica non
        // avviene e il nodo non si sposta alla stazione.
        chargingGenerator = dynamic_cast<power::ChargingStationEpEnergyGenerator *>(host->getSubmodule("energyGenerator"));
        chargeDepartureDelay = par("chargeDepartureDelay").doubleValueInUnit("s");
        chargeDepartTimer = new cMessage("chargeDepartTimer");

        // Registrazione traffico/consumo (solo misura)
        trafficEnergyLogEnabled = par("trafficEnergyLog").boolValue();

        // Registrazione del percorso dei pacchetti utente (solo misura)
        pathLogEnabled = par("pathLog").boolValue();
        {
            // L'elenco dei mittenti da registrare arriva come stringa unica:
            // lo spezzo sugli spazi e sulle virgole e tengo i pezzi non vuoti.
            std::string elenco = par("pathLogSources").stdstringValue();
            std::string pezzo;
            for (char c : elenco + " ") {
                if (c == ' ' || c == ',' || c == '\t') {
                    if (!pezzo.empty()) pathLogSources.push_back(pezzo);
                    pezzo.clear();
                }
                else pezzo += c;
            }
        }

        // Traceroute delle GCS (snapshot della rete)
        traceEnabled = par("traceEnabled").boolValue();
        traceStartTime = par("traceStartTime").doubleValueInUnit("s");
        traceIntervalMin = par("traceIntervalMin").doubleValueInUnit("s");
        traceIntervalMax = par("traceIntervalMax").doubleValueInUnit("s");
        traceTimeout = par("traceTimeout").doubleValueInUnit("s");
        traceStagger = par("traceStagger").doubleValueInUnit("s");
        traceRetryDelay = par("traceRetryDelay").doubleValueInUnit("s");
        traceUnicastMaxDistance = par("traceUnicastMaxDistance").doubleValueInUnit("m");
        traceBroadcastCopies = par("traceBroadcastCopies").intValue();
        traceNeighborTimeout = par("traceNeighborTimeout").doubleValueInUnit("s");
        snapshotRelay = par("snapshotRelay").boolValue();
        snapshotCopies = std::max(1, (int)par("snapshotCopies").intValue());
        if (traceBroadcastCopies < 1)
            traceBroadcastCopies = 1;
        traceMaxHops = par("traceMaxHops").intValue();
        if (traceIntervalMax < traceIntervalMin)
            throw cRuntimeError("Ant2: traceIntervalMax minore di traceIntervalMin");
        if (traceEnabled) {
            traceRoundTimer = new cMessage("traceRoundTimer");
            traceCloseTimer = new cMessage("traceCloseTimer");
            traceRetryTimer = new cMessage("traceRetryTimer");
        }
        if (trafficEnergyLogEnabled)
            trafficEnergyInit();

        // Regola 1: controllo sull'energia dichiarata nei BANT.
        energyCheckEnabled = par("energyCheckEnabled").boolValue();
        energyCheckWindow = par("energyCheckWindow").doubleValueInUnit("s");
        maxNetworkDelay = par("maxNetworkDelay").doubleValueInUnit("s");
        measureMaxInterval = par("measureMaxInterval").doubleValueInUnit("s");
        energyCheckTolerance = par("energyCheckTolerance").doubleValue();
        energyCheckUseInitial = par("energyCheckUseInitialCapacity").boolValue();
        energyCheckLogAll = par("energyCheckLogAll").boolValue();
        energyMinTrafficMargin = par("energyMinTrafficMargin").doubleValue();
        positionCheckEnabled = par("positionCheckEnabled").boolValue();
        positionCheckLogAll = par("positionCheckLogAll").boolValue();
        positionParams.tolPosM = par("positionCheckTolerance").doubleValueInUnit("m");
        positionParams.tolFermoM = par("positionStillTolerance").doubleValueInUnit("m");
        positionEventMaxAge = par("positionEventMaxAge").doubleValueInUnit("s");
        recruitOffset = par("recruitOffset").doubleValueInUnit("m");
        recruitRadius = par("recruitRadius").doubleValueInUnit("m");
        recruitAltitude = par("recruitAltitude").doubleValueInUnit("m");
        recruitMoveDelay = par("recruitMoveDelay").doubleValueInUnit("s");
        attackWrongRecruitMove = par("attackWrongRecruitMove").boolValue();
        attackFakePosition = par("attackFakePosition").boolValue();
        attackFakePositionOnlyBant = par("attackFakePositionOnlyBant").boolValue();
        availabilityCheckEnabled = par("availabilityCheckEnabled").boolValue();
        availabilityCheckLogAll = par("availabilityCheckLogAll").boolValue();
        attackFalseAvailability = par("attackFalseAvailability").boolValue();
        helpCheckEnabled = par("helpCheckEnabled").boolValue();
        helpCheckLogAll = par("helpCheckLogAll").boolValue();
        helpParams.attesaMaxS = par("helpCheckMaxWait").doubleValueInUnit("s");
        attackFalseHelp = par("attackFalseHelp").boolValue();
        attackIgnoreRecruit = par("attackIgnoreRecruit").boolValue();
        attackStart = par("attackStart").doubleValueInUnit("s");
        bandCheckEnabled = par("bandCheckEnabled").boolValue();
        bandCheckLogAll = par("bandCheckLogAll").boolValue();
        // Regola 0: coerenza fra canali
        hopCheckEnabled = par("hopCheckEnabled").boolValue();
        traceAllClusters = par("traceAllClusters").boolValue();
        hopCheckLogAll = par("hopCheckLogAll").boolValue();
        hopParams.minCoppieSospette = par("hopMinCoppieSospette").intValue();
        hopParams.sogliaRapporto = par("hopSogliaRapporto").doubleValue();
        hopParams.minPartnerDistinti = (size_t)par("hopMinPartnerDistinti").intValue();
        digestCheckEnabled = par("digestCheckEnabled").boolValue();
        digestCheckLogAll = par("digestCheckLogAll").boolValue();
        digestPublish = par("digestPublish").boolValue();
        digestEveryRounds = std::max(1, (int)par("digestEveryRounds").intValue());
        digestMeasuresPerNode = std::max(1, (int)par("digestMeasuresPerNode").intValue());
        digestCopies = std::max(1, (int)par("digestCopies").intValue());
        digestMaxRows = std::max(1, (int)par("digestMaxRows").intValue());
        digestMaxReqRows = std::max(1, (int)par("digestMaxReqRows").intValue());
        digestClusterFirst = par("digestClusterFirst").boolValue();

        // Metrica di fiducia
        scoreHopReal = par("scoreHopReal").boolValue();
        newPheromoneFormula = par("newPheromoneFormula").boolValue();
        pheromoneC1 = par("pheromoneC1").doubleValue();
        pheromoneC2 = par("pheromoneC2").doubleValue();
        pheromoneC3 = par("pheromoneC3").doubleValue();
        pheromoneUnknownEnergy = par("pheromoneUnknownEnergy").doubleValue();
        newRecruitFormula = par("newRecruitFormula").boolValue();
        recruitC1 = par("recruitC1").doubleValue();
        recruitC2 = par("recruitC2").doubleValue();
        recruitC3 = par("recruitC3").doubleValue();
        coreViaSatellite = par("coreViaSatellite").boolValue();
        coreSatelliteFallback = par("coreSatelliteFallback").boolValue();
        loopAvoidance = par("loopAvoidance").boolValue();
        loopFactor = par("loopFactor").doubleValue();
        nodoSatellite = std::string(getContainingNode(this)->getName()) == "satellite";
        indirizziCore().clear();   // stadio 0: tutti i moduli lo eseguono prima di qualunque start()
        trustEnabled = par("trustEnabled").boolValue();
        trustLogAll = par("trustLogAll").boolValue();
        trustWindowS = par("trustWindowS").doubleValue();
        trustParams.fiduciaIniziale = par("trustInitial").doubleValue();
        trustParams.minCampioni = std::max(1, (int)par("trustMinSamples").intValue());
        trustParams.minCampioniRegola[ant2trust::R_BANDA] =
                std::max(1, (int)par("trustMinSamplesBanda").intValue());
        trustParams.minCampioniRegola[ant2trust::R_AIUTO] =
                std::max(1, (int)par("trustMinSamplesAiuto").intValue());
        trustParams.gravitaMinima = par("trustMinSeverity").doubleValue();
        {
            std::string comb = par("trustCombine").stdstringValue();
            if (comb == "media")
                trustParams.combinazione = ant2trust::Combinazione::MEDIA;
            else if (comb == "massimo")
                trustParams.combinazione = ant2trust::Combinazione::MASSIMO;
            else if (comb == "indipendenti")
                trustParams.combinazione = ant2trust::Combinazione::INDIPENDENTI;
            else if (comb == "pesata")
                trustParams.combinazione = ant2trust::Combinazione::PESATA;
            else
                throw cRuntimeError("Ant2: trustCombine deve essere indipendenti, media,"
                                    " massimo o pesata");
        }
        {
            std::string agg = par("trustUpdate").stdstringValue();
            if (agg == "moltiplicativa")
                trustParams.aggiornamento = ant2trust::Aggiornamento::MOLTIPLICATIVA;
            else if (agg == "additiva")
                trustParams.aggiornamento = ant2trust::Aggiornamento::ADDITIVA;
            else
                throw cRuntimeError("Ant2: trustUpdate deve essere moltiplicativa o additiva");
        }
        trustParams.zeroAssorbente = par("trustZeroAbsorbing").boolValue();
        trustParams.rhoPunizione = par("trustRhoPunish").doubleValue();
        trustParams.rhoPremio = par("trustRhoReward").doubleValue();
        // Finestra propria di ogni regola: zero significa usare trustWindowS.
        trustWindowRegolaS[ant2trust::R_ENERGIA] = par("trustWindowEnergia").doubleValue();
        trustWindowRegolaS[ant2trust::R_POSIZIONE] = par("trustWindowPosizione").doubleValue();
        trustWindowRegolaS[ant2trust::R_DISPONIBILITA] = par("trustWindowDisponibilita").doubleValue();
        trustWindowRegolaS[ant2trust::R_AIUTO] = par("trustWindowAiuto").doubleValue();
        trustWindowRegolaS[ant2trust::R_BANDA] = par("trustWindowBanda").doubleValue();
        trustWindowRegolaS[ant2trust::R_IMPRONTA] = par("trustWindowImpronta").doubleValue();
        trustWindowRegolaS[ant2trust::R_HOP] = par("trustWindowHop").doubleValue();
        // I pesi delle sette regole, nell'ordine energia, posizione,
        // disponibilita', aiuto, banda, impronta, hop.
        trustParams.peso[ant2trust::R_ENERGIA] = par("trustWeightEnergia").doubleValue();
        trustParams.peso[ant2trust::R_POSIZIONE] = par("trustWeightPosizione").doubleValue();
        trustParams.peso[ant2trust::R_DISPONIBILITA] = par("trustWeightDisponibilita").doubleValue();
        trustParams.peso[ant2trust::R_AIUTO] = par("trustWeightAiuto").doubleValue();
        trustParams.peso[ant2trust::R_BANDA] = par("trustWeightBanda").doubleValue();
        trustParams.peso[ant2trust::R_IMPRONTA] = par("trustWeightImpronta").doubleValue();
        trustParams.peso[ant2trust::R_HOP] = par("trustWeightHop").doubleValue();
        if (trustEnabled && trustWindowS > 0)
            trustWindowTimer = new cMessage("trustWindowTimer");
        digestUnicast = par("digestUnicast").boolValue();
        digestMaxRowsCluster = std::max(1, (int)par("digestMaxRowsCluster").intValue());
        digestFullEveryRounds = std::max(1, (int)par("digestFullEveryRounds").intValue());
        digestIncludeReq = par("digestIncludeReq").boolValue();
        digestRelay = par("digestRelay").boolValue();
        trustPunishEnabled = par("trustPunishEnabled").boolValue();
        helpRequestEnergyThreshold = par("helpRequestEnergyThreshold").doubleValue();
        attackFakePositionOffset = par("attackFakePositionOffset").doubleValueInUnit("m");
        attackFakePositionStart = par("attackFakePositionStart").doubleValueInUnit("s");
        energyTraceMaxAge = par("energyTraceMaxAge").doubleValueInUnit("s");

        // Diario dello scenario (solo osservazione, vedi Ant2Scenario.cc)
        scenarioLogEnabled = par("scenarioLog").boolValue();

        // added for name
        name = par("name");

        // added bandwidth
        max_band = par("max_band");

        // added cluster if
        cluster_id = par("cluster_id");
        clusterIdOriginale = cluster_id;
        if (cluster_id == 1 || cluster_id == 2 || cluster_id == 3){
            // added to get position
            mobility = check_and_cast<LinearMobility *>(host->getSubmodule("mobility"));
        }
        else if (cluster_id == 4){
            // added to get position
            mobility = nullptr;
        }

    }
    else if (stage == INITSTAGE_ROUTING_PROTOCOLS) {
        registerProtocol(Protocol::manet, gate("ipOut"), gate("ipIn"));
        networkProtocol->registerHook(0, this);
    }

}

void Ant2::start()
{
    /* Search the 80211 interface */
    //int num_80211 = 0;
    NetworkInterface* ie;

    broadcastDelay = &par("broadcastDelay");

    for (int i = 0; i < ift->getNumInterfaces(); i++) {
        ie = ift->getInterface(i);
        if (ie->isWireless()) {
            wirelessInterfaces.push_back(ie);
            num_80211++;
            interfaceId = i; // Save last wireless interface's ID for reference
        }
    }

    // Print the name of each wireless interface
    for (auto iface : wirelessInterfaces) {
        EV << "Found wireless interface: " << iface->getFullName() << "\n"; // OMNeT++ logging
        std::cout << "Found wireless interface: " << iface->getFullName() << std::endl; // Console output
    }

    // Handle cases based on the number of interfaces
    if (num_80211 == 1) {
        interface80211ptr = wirelessInterfaces[0];
    } else if (num_80211 == 2) {
        interface80211ptr = wirelessInterfaces[0];
    } else {
        throw cRuntimeError("DSDV has found %i 80211 interfaces", num_80211);
    }

    // P2-P3: per sapere quando un invio unicast verso un vicino fallisce
    // (il MAC esaurisce i tentativi) ci si iscrive agli scarti delle schede
    // WiFi di questo nodo. Il segnale risale da wlan[i].mac.dcf a wlan[i].
    if (linkFeedback) {
        for (int i = 0; i < 8; i++) {
            cModule *wlan = host->getSubmodule("wlan", i);
            if (wlan == nullptr)
                break;
            if (!wlan->isSubscribed(packetDroppedSignal, this))
                wlan->subscribe(packetDroppedSignal, this);
        }
    }

    // Aggiunto per il livello di sicurezza: caricamento chiavi (una tantum per nodo).
    // Va fatto QUI (in start(), non in initialize()) perche' e' il primo punto in
    // cui interface80211ptr e' garantito assegnato (vedi sopra) e quindi possiamo
    // leggere il vero indirizzo IP del nodo. Due approcci alternativi, scelti col
    // parametro useCentralAuthority:
    // - false (default): provisioning OFFLINE da file, generati prima della run
    //   con gli strumenti in tools/ (vedi Ant2Crypto::loadGroupKey/loadOwnKeypair/loadFleetRoster).
    // - true: autorita' centrale "in-simulazione" (Ant2KeyAuthority), che genera
    //   le chiavi al volo la prima volta che un nodo le richiede.
    // Se un file manca, una chiave e' corrotta, o l'autorita' non si trova,
    // il nodo si ferma subito con un errore chiaro: e' preferibile a farlo
    // partire "silenziosamente insicuro".
    consoleVerbose = par("securityConsoleVerbose").boolValue();
    securityEnabled = par("securityEnabled").boolValue();

    // Descrizione della configurazione, usata nelle intestazioni dei file di
    // output. Va valorizzata QUI, prima di qualunque scrittura su file.
    if (secDescrizione.empty()) {
        if (!securityEnabled) {
            secDescrizione = "livello di sicurezza DISATTIVATO (baseline senza crittografia)";
            secTagFile = "nosec";
        }
        else {
            const std::string nomeParAead = par("aeadAlgorithm").stdstringValue();
            const std::string nomeParFirma = par("signatureAlgorithm").stdstringValue();

            // Etichetta per i nomi dei file. L'algoritmo di firma compare solo
            // se non e' quello predefinito, cosi' i file delle campagne gia'
            // svolte con Ed25519 mantengono lo stesso schema di nome.
            secTagFile = nomeParAead;
            if (nomeParFirma != "ed25519")
                secTagFile += "_" + nomeParFirma;

            ant2aead::Algorithm a;
            const char *nomeAead = ant2aead::parseName(nomeParAead, a)
                                   ? ant2aead::name(a) : nomeParAead.c_str();
            ant2sign::Algorithm f;
            const char *nomeFirma = ant2sign::parseName(nomeParFirma, f)
                                    ? ant2sign::name(f) : nomeParFirma.c_str();
            secDescrizione = std::string(nomeAead) + " (confidenzialita' + integrita')"
                             + " + " + nomeFirma + " (autenticazione)";
        }
    }

    // Attacchi interni: a differenza di isAttacker (che invalida l'identita'
    // crittografica), questi restano attivi anche con la sicurezza disattivata,
    // perche' agiscono sul CONTENUTO e non sulle chiavi. Sono quindi
    // indipendenti dal livello crittografico, ed e' proprio questo il punto.
    attackFalseMetrics = par("attackFalseMetrics").boolValue();
    attackHopDistance = par("attackHopDistance").boolValue();

    if (attackFalseMetrics || attackHopDistance) {
        std::cout << "\n[SEC][ATTACCANTE INTERNO] *** " << getFullPath() << " ***\n";
        if (attackFalseMetrics)
            std::cout << "    dichiara metriche FALSE (energia 100, throughput 0, banda doppia)\n"
                      << "    nel payload cifrato: firma e tag restano validi.\n";
        if (attackHopDistance)
            std::cout << "    non incrementa hopdistance inoltrando: appare adiacente a tutti.\n";
        std::cout << "    Nessuno dei due e' rilevabile dal livello crittografico.\n" << std::endl;
    }

    // Baseline: con la sicurezza disattivata non si carica alcuna chiave e non
    // si esegue alcuna operazione crittografica. Il protocollo si comporta
    // esattamente come prima delle modifiche.
    if (!securityEnabled) {
        static bool avvisoStampato = false;
        if (!avvisoStampato) {
            avvisoStampato = true;
            std::cout << "\n[SEC] *** LIVELLO DI SICUREZZA DISATTIVATO (securityEnabled=false) ***\n"
                      << "      Nessuna firma, nessuna cifratura, messaggi alle dimensioni originali.\n"
                      << "      Configurazione di BASELINE per le misure di overhead.\n" << std::endl;
        }
    }
    else
    try {
        if (par("useCentralAuthority").boolValue()) {
            auto authorityModule = getSimulation()->getSystemModule()->getSubmodule(par("keyAuthorityName").stringValue());
            if (authorityModule == nullptr)
                throw cRuntimeError("Ant2KeyAuthority non trovata nella rete (nome cercato: %s)",
                                    par("keyAuthorityName").stringValue());
            auto authority = check_and_cast<ant2::Ant2KeyAuthority *>(authorityModule);

            // La scelta dell'AEAD va fatta PRIMA di chiedere le chiavi:
            // determina quanti byte di chiave di gruppo servono.
            crypto.setAeadAlgorithm(par("aeadAlgorithm").stdstringValue());
            crypto.setSignatureAlgorithm(par("signatureAlgorithm").stdstringValue());

            Ipv4Address myAddress = interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
            crypto.useCentralAuthority(authority, myAddress.getInt());
            // Banner esplicativo, stampato una sola volta dal primo nodo che si avvia.
            static bool bannerStampato = false;
            if (!bannerStampato) {
                bannerStampato = true;
                std::cout << "\n"
                          << "============================================================\n"
                          << " LIVELLO DI SICUREZZA Ant2 attivo\n"
                          << "   - AEAD          : " << crypto.aeadName()
                          << "  (chiave " << crypto.groupKeyLen() << " B, nonce "
                          << crypto.nonceLen() << " B, tag " << crypto.tagLen() << " B)\n"
                          << "                     cifra e protegge il contenuto dei messaggi\n"
                          << "                     (coordinate, energia, throughput, cluster)\n"
                          << "   - Firma         : " << crypto.signatureName()
                          << "  (pubblica " << crypto.pubKeyLen() << " B, privata "
                          << crypto.privKeyLen() << " B, firma 64 B)\n"
                          << "                     firma digitale individuale di ogni nodo,\n"
                          << "                     verificata prima di accettare un pacchetto\n"
                          << " Provisioning chiavi: autorita' centrale in-simulazione\n"
                          << " File prodotti a fine run (nella cartella della simulazione):\n"
                          << "   ant2_security_events_rN.log   -> ogni singolo evento, con motivo\n"
                          << "   ant2_security_summary_rN.txt  -> riepilogo per nodo\n"
                          << "   ant2_security_totals_rN.txt   -> totali di rete (N = numero di run)\n"
                          << " (in console solo l'essenziale; per il dettaglio completo a\n"
                          << "  schermo: **.routing.securityConsoleVerbose = true)\n"
                          << "============================================================\n"
                          << std::endl;
            }
            securityEventLog() << simTime() << "  " << getFullPath()
                               << "  AVVIO   identita' ricevuta (chiave privata Ed25519 + chiave di gruppo Ascon), indirizzo="
                               << myAddress << "\n";
            std::cout << "[SEC][AVVIO] " << getFullPath() << " -> identita' ok, indirizzo=" << myAddress << std::endl;
            EV_INFO << "Ant2/security: chiavi ottenute dall'autorita' centrale per " << myAddress << endl;
        }
        else {
            crypto.setAeadAlgorithm(par("aeadAlgorithm").stdstringValue());
            crypto.setSignatureAlgorithm(par("signatureAlgorithm").stdstringValue());
            crypto.loadGroupKey(par("groupKeyFile").stdstringValue());
            crypto.loadOwnKeypair(par("ownPubKeyFile").stdstringValue(), par("ownPrivKeyFile").stdstringValue());
            crypto.loadFleetRoster(par("fleetRosterFile").stdstringValue());
            EV_INFO << "Ant2/security: chiavi caricate da file (provisioning offline)" << endl;
        }
    } catch (const std::exception& e) {
        throw cRuntimeError("Ant2: errore nel caricamento delle chiavi di sicurezza: %s", e.what());
    }
    // UNCOMMENT AFTER
    // if (par("manetPurgeRoutingTables").boolValue()) {
    Ipv4Route *entry;
        // clean the route table wlan interface entry
    for (int i = rt->getNumRoutes() - 1; i >= 0; i--) {
        entry = rt->getRoute(i);
        x2ppp_address = entry->getDestination();
        EV << "Existing route " << x2ppp_address << endl;
    //        if (entry->getInterface()->isWireless())
    //            rt->deleteRoute(entry);
      }

    // GCS collegata al core (due schede e una rotta statica verso la UPF):
    // l'indirizzo che annuncia a nome del core va registrato, per il filtro
    // del satellite (coreViaSatellite).
    if (wirelessInterfaces.size() == 2 && x2ppp_address != Ipv4Address::UNSPECIFIED_ADDRESS)
        indirizziCore().insert(x2ppp_address.getInt());

    // Sicurezza: questo nodo puo' inviare FANT usando come srcAddress anche
    // x2ppp_address (l'interfaccia X2/PPP verso il proprio gNodeB) invece
    // dell'indirizzo wlan con cui si e' registrato. Lo dichiariamo come alias
    // della stessa identita', altrimenti quei pacchetti - pur autentici -
    // verrebbero scartati dagli altri nodi come "mittente sconosciuto".
    if (securityEnabled && x2ppp_address != Ipv4Address::UNSPECIFIED_ADDRESS) {
        crypto.registerOwnAlias(x2ppp_address.getInt());
        securityEventLog() << simTime() << "  " << getFullPath()
                           << "  AVVIO   secondo indirizzo (interfaccia X2 verso il gNodeB): "
                           << x2ppp_address << " registrato come stessa identita'\n";
    }

    // TEST NEGATIVO: se configurato come attaccante, il nodo scarta la propria
    // identita' legittima e ne genera una non riconosciuta da nessuno.
    // Da qui in avanti continuera' a inviare FANT/BANT/REQ regolarmente, ma
    // ogni ricevente ne rifiutera' la firma. Si fa DOPO il provisioning proprio
    // per simulare una compromissione avvenuta dopo il rilascio in campo.
    if (securityEnabled && par("isAttacker").boolValue()) {
        crypto.useRogueIdentity();
        std::cout << "\n[SEC][ATTACCANTE] *** " << getFullPath() << " e' stato COMPROMESSO ***\n"
                  << "                  Da ora firma i propri messaggi con una chiave NON riconosciuta.\n"
                  << "                  Conserva pero' la chiave di gruppo Ascon: con la sola cifratura\n"
                  << "                  di gruppo sarebbe indistinguibile da un nodo onesto.\n"
                  << "                  Ci aspettiamo che tutti i suoi vicini ne rifiutino i pacchetti.\n"
                  << std::endl;
    }
    //}

    //CHK(interface80211ptr->getProtocolDataForUpdate<Ipv4InterfaceData>())->joinMulticastGroup(Ipv4Address::LL_MANET_ROUTERS);
    //if (name == 0){
    //    scheduleAfter(uniform(0.0, 2.0), event);
    //}
    // Nomi dei nodi per i file di log (diario e snapshot): registrati sempre,
    // anche con scenarioLog = false.
    for (auto ie : wirelessInterfaces)
        scenRegistroNomi()[ie->getProtocolData<Ipv4InterfaceData>()->getIPAddress().getInt()] = host->getFullName();
    if (x2ppp_address != Ipv4Address::UNSPECIFIED_ADDRESS)
        scenRegistroNomi()[x2ppp_address.getInt()] = host->getFullName();

    inizializzaProtezioneDati();   // protezione dei pacchetti dati (spenta di default)

    scenAvvio();   // diario dello scenario: solo scrittura su file
    scheduleAfter(uniform(0.0, 2.0), event);

    // Traceroute delle GCS: primo giro a traceStartTime
    if (traceEnabled && traceRoundTimer != nullptr && !traceRoundTimer->isScheduled())
        scheduleAt(std::max(simTime(), SimTime(traceStartTime)), traceRoundTimer);

    // Metrica di fiducia: ogni regola ha la propria scadenza, la prima chiusura
    // e' quella della regola piu' veloce.
    if (trustWindowTimer != nullptr && !trustWindowTimer->isScheduled()) {
        for (int i = 0; i < ant2trust::R_NUMERO; i++) {
            const double d = trustWindowRegolaS[i] > 0 ? trustWindowRegolaS[i] : trustWindowS;
            trustProssimaChiusura[i] = simTime() + d;
        }
        pianificaFinestraFiducia();
    }
}

// Mette il timer sulla prima scadenza fra le sette regole.
void Ant2::pianificaFinestraFiducia()
{
    if (trustWindowTimer == nullptr)
        return;
    simtime_t prossima = trustProssimaChiusura[0];
    for (int i = 1; i < ant2trust::R_NUMERO; i++)
        if (trustProssimaChiusura[i] < prossima)
            prossima = trustProssimaChiusura[i];
    if (prossima <= simTime())
        prossima = simTime() + SimTime(1, SIMTIME_US);
    if (trustWindowTimer->isScheduled())
        cancelEvent(trustWindowTimer);
    scheduleAt(prossima, trustWindowTimer);
}

void Ant2::finish()
{
    scenFine();    // diario dello scenario: riepilogo del drone
    // Correzioni sull'energia: scalari per verificare il funzionamento della
    // ricarica dai risultati (.sca) della simulazione.
    recordScalar("energiaFinalePercento", node_energy);
    recordScalar("ricaricheIniziate", ricaricheIniziate);
    recordScalar("ricaricheCompletate", ricaricheCompletate);
    // Correzioni del routing dei dati utente
    recordScalar("datiGuastiCollegamento", guastiCollegamento);
    recordScalar("datiEsclusioniVicini", esclusioniVicini);
    recordScalar("datiAggiornamentiImmediati", aggiornamentiImmediati);
    recordScalar("datiResetDopoSpostamento", resetDopoSpostamento);
    registraScalariDati();
    if (!coreViaSatellite)
        recordScalar("controlliCoreBloccati", controlliCoreBloccati);
    if (loopAvoidance) {
        recordScalar("anelliEvitati", anelliEvitati);
        recordScalar("anelliSenzaAlternativa", anelliSenzaAlternativa);
        recordScalar("anelliLunghi", anelliLunghi);
    }

    // Regola 1: esiti dei controlli sull'energia eseguiti da questo nodo
    // (scalari) e riepilogo di rete per drone osservato (file di testo).
    // Traceroute delle GCS
    recordScalar("tracePacchettiTrasmessi", ctrl_trace_pkt);
    recordScalar("traceByteTrasmessi", ctrl_trace_byte);
    recordScalar("tracePassaggiUnicast", traceHopUnicast);
    recordScalar("tracePassaggiBroadcast", traceHopBroadcast);
    if (traceEnabled) {
        closeTraceRound(false);
        recordScalar("traceGiri", traceRound);
        recordScalar("traceInviate", traceSent);
        recordScalar("traceComplete", traceComplete);
        recordScalar("traceRottaMancante", traceNoRoute);
        recordScalar("traceSenzaRisposta", traceMissing);
        recordScalar("traceManomesse", traceTampered);
        recordScalar("traceSecondiTentativi", traceRetried);
        recordScalar("traceSecondiTentativiRiusciti", traceRetryOk);
        recordScalar("snapshotInviati", snapSent);
        recordScalar("snapshotRicevuti", snapReceived);
        recordScalar("snapshotRifiutati", snapRejected);
        std::ofstream& log = snapshotLogFile();
        log << "### " << host->getFullName() << " fine simulazione: giri " << traceRound << ", tracce inviate " << traceSent
            << ", complete " << traceComplete << ", rotta mancante " << traceNoRoute << ", senza risposta " << traceMissing
            << ", manomesse " << traceTampered << ", risposte in ritardo " << traceLate
            << " | secondi tentativi " << traceRetried << ", riusciti " << traceRetryOk
            << " | snapshot inviati " << snapSent << ", ricevuti dalle altre GCS " << snapReceived
            << ", rifiutati " << snapRejected << "\n";
        log.flush();
    }
    positionCheckFinish();
    availabilityCheckFinish();
    helpCheckFinish();
    bandCheckFinish();
    digestCheckFinish();
    trustFinish();
    hopCheckFinish();
    if (energyCheckEnabled && !legacyEnergy)
        energyCheckLogFile();   // vedi la nota in positionCheckFinish()
    recordScalar("controlliEnergiaSuperati", energyCheckSuperati);
    recordScalar("controlliEnergiaViolati", energyCheckViolati);
    // Misure prese in esame, divise per messaggio di provenienza: serve a
    // vedere quante arrivano dalle voci di traccia raccolte dalle GCS.
    recordScalar("misureEnergiaDaBant", energyCheckDaBant);
    recordScalar("misureEnergiaDaTracce", energyCheckDaTracce);
    if (energyCheckEnabled && !legacyEnergy) {
        struct Tot { long superati = 0, violati = 0, nonApplicabili = 0, violatiGcs = 0; std::set<std::string> controllori; };
        static std::map<std::string, Tot> totali;
        static int runTotali = -1;
        int runCorr = getEnvir()->getConfigEx()->getActiveRunNumber();
        if (runTotali != runCorr) {
            runTotali = runCorr;
            totali.clear();
        }
        std::string io = getContainingNode(this)->getFullName();
        for (auto& kv : energyObserved) {
            const EnergyObserved& o = kv.second;
            if (!o.valido)
                continue;
            Tot& t = totali[o.nome];
            t.superati += o.superati;
            t.violati += o.violati;
            t.nonApplicabili += o.nonApplicabili;
            // "di cui dalla GCS": si riconosce dal nome del nodo che controlla.
            // Prima si usava energyCheckUseInitialCapacity, che era vero solo
            // per le GCS: ora quel controllo e' disattivato e la colonna
            // risultava sempre zero anche quando le GCS rilevavano violazioni.
            if (io.rfind("gat", 0) == 0)
                t.violatiGcs += o.violati;
            if (o.superati + o.violati > 0)
                t.controllori.insert(io);
        }
        std::ofstream r(nomeFileRun("ant2_energia_riepilogo", ".txt"), std::ios::trunc);
        r << "# Regola 1 (controllo sull'energia): totali di rete per drone osservato\n";
        r << "# drone  superati  violati  (di cui dalla GCS)  non_applicabili  nodi_che_lo_hanno_controllato\n";
        for (auto& kv : totali)
            r << kv.first << "  " << kv.second.superati << "  " << kv.second.violati << "  ("
              << kv.second.violatiGcs << ")  " << kv.second.nonApplicabili << "  " << kv.second.controllori.size() << "\n";
    }
    // Riepilogo del livello di sicurezza, a fine run, per OGNI nodo.
    //
    // Scritto su file dedicati (nella working directory della simulazione) e non
    // solo con EV_*/std::cout, perche' le stampe EV_* vengono soppresse in
    // "express mode" e std::cout non finisce nel file di cmdenv-output-file.
    static bool firstCall = true;
    static long tot_bant_ok = 0, tot_bant_fail = 0;
    static long tot_req_ok = 0, tot_req_fail = 0;
    static long tot_fant_ok = 0, tot_fant_fail = 0;
    static long tot_unknown = 0, tot_signature = 0, tot_aead = 0;
    static long tot_cf_pkt = 0, tot_cb_pkt = 0, tot_cr_pkt = 0;
    static long tot_cf_byte = 0, tot_cb_byte = 0, tot_cr_byte = 0;
    static int nodiConteggiati = 0;
    static int runAccumulata = -1;

    // Gli accumulatori sono static, quindi condivisi da tutti i nodi: e' cosi'
    // che si ottengono i totali di rete. Ma sopravvivono anche fra una run e
    // l'altra all'interno dello stesso processo: senza azzerarli, i totali
    // della seconda run comprenderebbero quelli della prima.
    int runCorrente = getEnvir()->getConfigEx()->getActiveRunNumber();
    if (runAccumulata != runCorrente) {
        runAccumulata = runCorrente;
        firstCall = true;
        nodiConteggiati = 0;
        tot_bant_ok = tot_bant_fail = 0;
        tot_req_ok = tot_req_fail = 0;
        tot_fant_ok = tot_fant_fail = 0;
        tot_unknown = tot_signature = tot_aead = 0;
        tot_cf_pkt = tot_cb_pkt = tot_cr_pkt = 0;
        tot_cf_byte = tot_cb_byte = tot_cr_byte = 0;
    }

    tot_bant_ok += sec_bant_ok;   tot_bant_fail += sec_bant_fail;
    tot_req_ok  += sec_req_ok;    tot_req_fail  += sec_req_fail;
    tot_fant_ok += sec_fant_ok;   tot_fant_fail += sec_fant_fail;
    tot_unknown += sec_fail_unknown;
    tot_signature += sec_fail_signature;
    tot_aead += sec_fail_aead;
    tot_cf_pkt += ctrl_fant_pkt;   tot_cf_byte += ctrl_fant_byte;
    tot_cb_pkt += ctrl_bant_pkt;   tot_cb_byte += ctrl_bant_byte;
    tot_cr_pkt += ctrl_req_pkt;    tot_cr_byte += ctrl_req_byte;
    nodiConteggiati++;

    std::ofstream out;
    if (firstCall) {
        out.open(nomeFileRun("ant2_security_summary", ".txt"), std::ios::trunc);
        out << "# ================================================================\n";
        out << "# Riepilogo livello di sicurezza Ant2\n";
        out << "# Configurazione: " << descrizioneSicurezza() << "\n";
        // Riga in formato macchina, pensata per analizza_risultati.py:
        out << "# config: aead=" << (securityEnabled ? par("aeadAlgorithm").stringValue() : "nessuno")
            << " firma=" << (securityEnabled ? par("signatureAlgorithm").stringValue() : "nessuna")
            << " securityEnabled=" << (securityEnabled ? "true" : "false") << "\n";
        out << "# ================================================================\n";
        out << "# Una riga per nodo. Per ogni tipo di messaggio del protocollo:\n";
        out << "#   FANT = scoperta di rotta       (solo firmato)\n";
        out << "#   BANT = risposta con stato nodo (firmato + cifrato)\n";
        out << "#   REQ  = richiesta di recruiting (firmato + cifrato)\n";
        out << "#\n";
        out << "#   ok        = firma verificata e payload decifrato correttamente\n";
        out << "#   scartati  = pacchetto rifiutato PRIMA di aggiornare qualsiasi tabella\n";
        out << "# ================================================================\n";
        firstCall = false;
    }
    else
        out.open(nomeFileRun("ant2_security_summary", ".txt"), std::ios::app);

    if (out) {
        out << getFullPath()
            << "  [traffico controllo: " << (ctrl_fant_pkt + ctrl_bant_pkt + ctrl_req_pkt)
            << " msg, " << (ctrl_fant_byte + ctrl_bant_byte + ctrl_req_byte) << " byte]"
            << "  FANT: ok=" << sec_fant_ok << " scartati=" << sec_fant_fail
            << " | BANT: ok=" << sec_bant_ok << " scartati=" << sec_bant_fail
            << " | REQ: ok=" << sec_req_ok << " scartati=" << sec_req_fail;
        if (sec_fail_unknown || sec_fail_signature || sec_fail_aead) {
            out << "   [motivi scarti -> identita' sconosciuta: " << sec_fail_unknown
                << ", firma non valida: " << sec_fail_signature
                << ", payload manomesso: " << sec_fail_aead << "]";
        }
        out << "\n";
    }

    // File separato con i TOTALI di rete: viene riscritto ad ogni finish(),
    // quindi al termine contiene l'aggregato completo di tutti i nodi.
    std::ofstream tot(nomeFileRun("ant2_security_totals", ".txt"), std::ios::trunc);
    if (tot) {
        long okTot = tot_fant_ok + tot_bant_ok + tot_req_ok;
        long failTot = tot_fant_fail + tot_bant_fail + tot_req_fail;
        tot << "=====================================================\n";
        tot << " TOTALI DI RETE - livello di sicurezza Ant2\n";
        tot << " Configurazione: " << descrizioneSicurezza() << "\n";
        tot << " (nodi conteggiati finora: " << nodiConteggiati << ")\n";
        tot << "=====================================================\n";
        // Riga in formato macchina per analizza_risultati.py
        tot << " config: aead=" << (securityEnabled ? par("aeadAlgorithm").stringValue() : "nessuno")
            << " firma=" << (securityEnabled ? par("signatureAlgorithm").stringValue() : "nessuna")
            << " securityEnabled=" << (securityEnabled ? "true" : "false") << "\n";
        tot << "=====================================================\n";
        tot << " FANT   verificati: " << tot_fant_ok  << "   scartati: " << tot_fant_fail << "\n";
        tot << " BANT   verificati: " << tot_bant_ok  << "   scartati: " << tot_bant_fail << "\n";
        tot << " REQ    verificati: " << tot_req_ok   << "   scartati: " << tot_req_fail << "\n";
        tot << "-----------------------------------------------------\n";
        tot << " TOTALE verificati: " << okTot << "   scartati: " << failTot << "\n";
        if (okTot + failTot > 0)
            tot << " Percentuale pacchetti rifiutati: "
                << (100.0 * failTot / (okTot + failTot)) << "%\n";
        tot << "-----------------------------------------------------\n";
        tot << " Motivi degli scarti:\n";
        tot << "   identita' sconosciuta (non nel registro): " << tot_unknown << "\n";
        tot << "   firma Ed25519 non valida:                 " << tot_signature << "\n";
        tot << "   payload manomesso (tag AEAD errato):      " << tot_aead << "\n";
        tot << "=====================================================\n";
        tot << " TRAFFICO DI CONTROLLO immesso sul canale\n";
        tot << " (messaggi originati + inoltrati, da tutti i nodi)\n";
        tot << "-----------------------------------------------------\n";
        long pkt_tot = tot_cf_pkt + tot_cb_pkt + tot_cr_pkt;
        long byte_tot = tot_cf_byte + tot_cb_byte + tot_cr_byte;
        tot << " FANT : " << tot_cf_pkt << " messaggi, " << tot_cf_byte << " byte\n";
        tot << " BANT : " << tot_cb_pkt << " messaggi, " << tot_cb_byte << " byte\n";
        tot << " REQ  : " << tot_cr_pkt << " messaggi, " << tot_cr_byte << " byte\n";
        tot << "-----------------------------------------------------\n";
        tot << " TOTALE: " << pkt_tot << " messaggi, " << byte_tot << " byte\n";
        if (pkt_tot > 0)
            tot << " Dimensione media: " << (double)byte_tot / pkt_tot << " byte/messaggio\n";
        tot << "=====================================================\n";
    }

    std::cout << "[SEC][RIEPILOGO] " << getFullPath()
              << "  FANT ok=" << sec_fant_ok << "/scartati=" << sec_fant_fail
              << "  BANT ok=" << sec_bant_ok << "/scartati=" << sec_bant_fail
              << "  REQ ok=" << sec_req_ok << "/scartati=" << sec_req_fail
              << std::endl;
}

void Ant2::stop()
{
    scenStop();   // diario dello scenario
    cancelEvent(event);
    if (trustWindowTimer != nullptr)
        cancelEvent(trustWindowTimer);
    if (traceRoundTimer != nullptr)
        cancelEvent(traceRoundTimer);
    if (traceCloseTimer != nullptr)
        cancelEvent(traceCloseTimer);
    if (traceRetryTimer != nullptr)
        cancelEvent(traceRetryTimer);
    while (!forwardList->empty()) {
        ForwardEntry *fh = forwardList->front();
        if (fh->event)
            cancelAndDelete(fh->event);
        if (fh->hello)
            cancelAndDelete(fh->hello);
        fh->event = nullptr;
        fh->hello = nullptr;
        forwardList->pop_front();
        delete fh;
    }
}

void Ant2::handleSelfMessage(cMessage *msg)
{

    //////////// ADDED FOR ENERGY MEASUREMENT /////////////////////////

    double residualEnergy;
    double charge_status = readChargePercent(residualEnergy);
    EV_DETAIL << "Energy level is: " << charge_status << "%" << endl;

    // legacyEnergy: con le correzioni sull'energia questo blocco non si usa
    // piu' (avviso e ricarica sono gestiti da manageCharging()).
    if (legacyEnergy && charge_status <= 15.0 && allowed_send_request == true) {
        allowed_accept_request = false;
        scenSos(charge_status);   // diario dello scenario
        int counter = 1;
        for (auto& interface80211ptr : wirelessInterfaces) {
            // MODIFICATO per sicurezza: cifratura + firma centralizzate in buildSecureReq().
            Ipv4Address source = (interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress());
            sequencenumber += 1;
            Coord selfPosition = mobility->getCurrentPosition();
            node_position = selfPosition;
            auto packet = buildSecureReq(source, sequencenumber, source, node_position, false);
            auto addressReq = packet->addTag<L3AddressReq>();
            addressReq->setDestAddress(L3Address(broadcast_addr));
            addressReq->setSrcAddress(L3Address(source));

            packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
            packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
            packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

            // Broadcast the ReqM2 to other nodes
            send(packet, "ipOut");
            total_manet_packets++;
            counter++;

            // Clean up
            packet = nullptr;

            allowed_send_request = false;
        }
    }

    if (legacyEnergy && charge_status <= 15.0) {
        return;
    }

    if (legacyEnergy && charge_status <= 10.0) {
        moveUav_charge();
        EV << "Energy is depleted, not sending Hello message" << endl;
        if (event -> isScheduled()) {
            cancelEvent(event);
        }
        if (pheromoneUpdateTimer -> isScheduled()) {
            cancelEvent(pheromoneUpdateTimer);
        }
        if (throughputUpdateTimer -> isScheduled()) {
            cancelEvent(throughputUpdateTimer);
        }
        return;
    }

    ///////////////////////////////////////////////////////////////////

    ///////////// Ant packet generation and forwarding ////////////////

    if (msg == event) {

        double random = uniform(0.0, 1.0);
        double range_limit = 0.8;

        EV_INFO << "Prueba " << random << endl;
        Ipv4Address selectedDestination;
        if (random < range_limit) {
            // If the random number is in the first range, send a broadcast message
            // Collect all valid routes in a vector
            std::vector<Ipv4Route*> validRoutes;

            for (int i = 0; i < rt->getNumRoutes(); ++i) {
                Ipv4Route* route = rt->getRoute(i);
                if (route) { // Ensure the route is valid
                    // Get the network interface associated with the route
                    NetworkInterface* interfaceEntry = route->getInterface();
                    if (interfaceEntry) {
                        // Check if the interface name contains "ppp" (or adjust the logic based on your needs)
                        std::string interfaceName = interfaceEntry->getInterfaceName();
                        if (interfaceName.find("ppp") == std::string::npos) {
                            validRoutes.push_back(route); // Add the route only if the interface is PPP
                        }
                    }
                }
            }

            // Select a random valid route and set its destination as the Fant message destination
            if (!validRoutes.empty()) {
                // Generate a random index between 0 and validRoutes.size() - 1
                int randomIndex = rand() % validRoutes.size();
                selectedDestination = validRoutes[randomIndex]->getDestination();;
            }
            else {
                selectedDestination = Ipv4Address(255,255,255,255);
            }
        } else { // Remaining range
            selectedDestination = Ipv4Address(255,255,255,255);
        }

        Ipv4Address source_a;
        Ipv4Address source_b;
        Ipv4Address source;
        source = (wirelessInterfaces[0]->getProtocolData<Ipv4InterfaceData>()->getIPAddress());

        if (wirelessInterfaces.size() == 1) {
            source_a = (wirelessInterfaces[0]->getProtocolData<Ipv4InterfaceData>()->getIPAddress());
        }
        else if (wirelessInterfaces.size() == 2) {
            source_b = (wirelessInterfaces[1]->getProtocolData<Ipv4InterfaceData>()->getIPAddress());
        }

        auto fant_message = makeShared<FantM2>();
        fant_message->setChunkLength(b(128));
        fant_message->setSrcAddress(source);
        fant_message->setDstAddress(selectedDestination);
        sequencenumber += 1;
        fant_message->setSequencenumber(sequencenumber);
        fant_message->setNextAddress(source);
        fant_message->setHopdistance(1);
        fant_message->appendHopAddresses(source);

        // firma Ed25519 del FANT prima dell'invio
        signFant(fant_message);
        auto packet = new Packet("Fant", fant_message);
        auto addressReq = packet->addTag<L3AddressReq>();
        packet->setKind(FANT_PACKET);
        addressReq->setDestAddress(L3Address(broadcast_addr));
        addressReq->setSrcAddress(L3Address(source_a));

        packet->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
        packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
        packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

        double waitTime1 = intuniform(1, 100);
        waitTime1 = waitTime1 / 10000;
        sendDelayed(packet, waitTime1, "ipOut");
        total_manet_packets++;

        packet = nullptr;
        fant_message = nullptr;

        if (wirelessInterfaces.size() == 2) {

            auto fant_message2 = makeShared<FantM2>();

            fant_message2->setChunkLength(b(128));
            fant_message2->setSrcAddress(source);
            fant_message2->setDstAddress(selectedDestination);
            //sequencenumber += 1;
            fant_message2->setSequencenumber(sequencenumber);
            fant_message2->setNextAddress(source_b);
            fant_message2->setHopdistance(1);
            fant_message2->appendHopAddresses(source_b);

            // Creating fant packet
            // firma Ed25519 del FANT prima dell'invio
            signFant(fant_message2);
            auto packet2 = new Packet("Fant", fant_message2);
            auto addressReq2 = packet2->addTag<L3AddressReq>();
            packet2->setKind(FANT_PACKET);
            addressReq2->setDestAddress(L3Address(broadcast_addr));
            addressReq2->setSrcAddress(L3Address(source_b));

            packet2->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[1]->getInterfaceId());
            packet2->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
            packet2->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

            double waitTime2 = intuniform(1, 100);
            waitTime2 = waitTime2 / 10000;
            sendDelayed(packet2, waitTime2, "ipOut");
            total_manet_packets++;

            packet2 = nullptr;
            fant_message2 = nullptr;
        }

        /////////////////////////////// send other packet ///////////////////////
        if (x2ppp_address != Ipv4Address::UNSPECIFIED_ADDRESS) {
            auto fant_message3 = makeShared<FantM2>();
            Ipv4Address source_x2 = x2ppp_address;
            fant_message3->setChunkLength(b(128));
            fant_message3->setSrcAddress(source_x2);
            fant_message3->setDstAddress(selectedDestination);
            sequencenumber += 1;
            fant_message3->setSequencenumber(sequencenumber);
            fant_message3->setNextAddress(source);
            fant_message3->setHopdistance(1);
            fant_message3->appendHopAddresses(source);

            // Creating fant packet
            // firma Ed25519 del FANT prima dell'invio
            signFant(fant_message3);
            auto packet3 = new Packet("Fant", fant_message3);
            auto addressReq3 = packet3->addTag<L3AddressReq>();
            packet3->setKind(FANT_PACKET);
            addressReq3->setDestAddress(L3Address(broadcast_addr));
            addressReq3->setSrcAddress(source_a);

            packet3->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
            packet3->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
            packet3->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

            double waitTime3 = intuniform(1, 100);
            waitTime3 = waitTime3 / 10000;
            sendDelayed(packet3, waitTime3, "ipOut");
            total_manet_packets++;

            packet3 = nullptr;
            fant_message3 = nullptr;

            if (wirelessInterfaces.size() == 2) {
                auto fant_message4 = makeShared<FantM2>();
                fant_message4->setChunkLength(b(128));
                fant_message4->setSrcAddress(source_x2);
                fant_message4->setDstAddress(selectedDestination);
                //sequencenumber += 1;
                fant_message4->setSequencenumber(sequencenumber);
                fant_message4->setNextAddress(source_b);
                fant_message4->setHopdistance(1);
                fant_message4->appendHopAddresses(source_b);

                // Creating fant packet
                // firma Ed25519 del FANT prima dell'invio
                signFant(fant_message4);
                auto packet4 = new Packet("Fant", fant_message4);
                auto addressReq4 = packet4->addTag<L3AddressReq>();
                packet4->setKind(FANT_PACKET);
                addressReq4->setDestAddress(L3Address(broadcast_addr));
                addressReq4->setSrcAddress(source_b);

                packet4->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[1]->getInterfaceId());
                packet4->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                packet4->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                double waitTime4 = intuniform(1, 100);
                waitTime4 = waitTime4 / 10000;
                sendDelayed(packet4, waitTime4, "ipOut");
                total_manet_packets++;

                packet4 = nullptr;
                fant_message4 = nullptr;
            }

        }
        scheduleAfter(helloInterval, event);
        scenFant(charge_status, residualEnergy);   // diario dello scenario
    }


    ///////////////////////////////////////////////////////////////////
}

void Ant2::handleMessageWhenUp(cMessage *msg)
{

    //////////// ADDED FOR ENERGY MEASUREMENT /////////////////////////

    double residualEnergy;
    double charge_status = readChargePercent(residualEnergy);
    //EV_DETAIL << "Energy level is: " << charge_status << "%" << endl;
    scenEnergia(charge_status);   // diario dello scenario: registra le soglie



    if (msg == pheromoneUpdateTimer) {
        // Update pheromone values
        updatePheromoneValues();

        // Reschedule the timer for the next second
        scheduleAfter(update_pheromone_Interval, pheromoneUpdateTimer);
    }

    if (msg == throughputUpdateTimer) {
        // Update amount of data processed on physical interface
        updateThroughput();

        // Reschedule the timer for the next second
        scheduleAfter(update_throughput_Interval, throughputUpdateTimer);
    }

    if (msg == moveTimer) {
        // Update amount of data processed on physical interface
        moveUav();
    }

    if (msg == chargeDepartTimer) {
        // avviso gia' inviato: ora il drone va alla stazione
        departToChargingStation();
    }

    // Metrica di fiducia: chiusura periodica della finestra
    if (msg == trustWindowTimer) {
        // Chiudono le regole la cui finestra e' scaduta adesso; le altre
        // continuano ad accumulare verso la propria scadenza.
        bool chiude[ant2trust::R_NUMERO];
        const simtime_t ora = simTime();
        for (int i = 0; i < ant2trust::R_NUMERO; i++) {
            chiude[i] = trustProssimaChiusura[i] <= ora;
            if (chiude[i]) {
                const double d = trustWindowRegolaS[i] > 0 ? trustWindowRegolaS[i] : trustWindowS;
                trustProssimaChiusura[i] = ora + d;
            }
        }
        chiudiFinestreFiducia(chiude);
        pianificaFinestraFiducia();
        return;
    }

    // Traceroute delle GCS
    if (msg == traceRoundTimer) {
        startTraceRound();
        return;
    }
    if (msg == traceCloseTimer) {
        closeTraceRound();
        return;
    }
    if (msg == traceRetryTimer) {
        retryMissingTraces();
        return;
    }

    ///////////////////////////////////////////////////////////////////

    // legacyEnergy: con le correzioni sull'energia questo blocco non si usa
    // piu' (avviso e ricarica sono gestiti da manageCharging()).
    if (legacyEnergy && charge_status <= 15.0 && allowed_send_request == true) {
        allowed_accept_request = false;
        scenSos(charge_status);   // diario dello scenario
        int counter = 1;
        for (auto& interface80211ptr : wirelessInterfaces) {
            // MODIFICATO per sicurezza: cifratura + firma centralizzate in buildSecureReq().
            Ipv4Address source = (interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress());
            sequencenumber += 1;
            Coord selfPosition = mobility->getCurrentPosition();
            node_position = selfPosition;
            auto packet = buildSecureReq(source, sequencenumber, source, node_position, false);
            auto addressReq = packet->addTag<L3AddressReq>();
            addressReq->setDestAddress(Ipv4Address(255,255,255,255));
            addressReq->setSrcAddress(source);

            packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
            packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
            packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

            // Broadcast the ReqM2 to other nodes
            send(packet, "ipOut");
            total_manet_packets++;

            // Clean up
            packet = nullptr;
            counter++;
            allowed_send_request = false;
        }
    }

    if (legacyEnergy && charge_status <= 15.0) {
        if (charge_status <= 10.0) {
            moveUav_charge();
            EV << "Energy is depleted, not sending Hello message" << endl;
            if (event -> isScheduled()) {
                cancelEvent(event);
            }
            if (pheromoneUpdateTimer -> isScheduled()) {
                cancelEvent(pheromoneUpdateTimer);
            }
            if (throughputUpdateTimer -> isScheduled()) {
                cancelEvent(throughputUpdateTimer);
            }
            return;
        }
        else {
            return;
        }
    }



    ///////////////////////////////////////////////////////////////////
    /////////////////// CONTROL FOR FIRST SCHEDULED MESSAGE ///////////
    if (msg->isSelfMessage()) {
        handleSelfMessage(msg);
    }

    /////////////// FORWARD FANT /////////////////////////////////////

    else if (check_and_cast<Packet *>(msg)->getTag<PacketProtocolTag>()->getProtocol() == &Protocol::manet) {
        total_manet_packets++;

        // Traceroute delle GCS: ogni nodo ricorda su quale interfaccia ha
        // sentito ogni vicino, per poter trasmettere le tracce in unicast.
        noteNeighborInterface(check_and_cast<Packet *>(msg));

        // Smistamento dei messaggi di servizio (traccia, snapshot, bollettino).
        //
        // Non ci si puo' fidare del solo 'kind' del messaggio: lungo la catena
        // di consegna puo' andare perso, e siccome FANT_PACKET vale zero un
        // pacchetto che arriva con il kind azzerato finisce nel ramo dei FANT,
        // che prova a reinterpretarne il contenuto e fa abortire la simulazione
        // ("Implicit data reinterpretation ... DigestM2 -> FantM2"). Si guarda
        // quindi il tipo effettivo del contenuto, che e' l'informazione vera, e
        // il kind resta solo come scorciatoia.
        Packet *pacchetto = check_and_cast<Packet *>(msg);
        const auto& contenuto = pacchetto->peekData<Chunk>();

        // Regola 6: il numero di hop dichiarato. Si controlla qui, prima dello
        // smistamento, perche' vale allo stesso modo per FANT e BANT e cosi'
        // c'e' un solo punto da mantenere invece dei sei in cui il protocollo
        // legge hopdistance.
        checkHopRule(pacchetto, contenuto);
        // Chi ha messo questo messaggio sul canale e' anche chi lo ha firmato?
        // Serve alla regola 1: su un messaggio inoltrato l'istante di arrivo
        // misura il ritardo delle code della rete, non la vecchiaia della
        // lettura. Si calcola una volta qui, prima dello smistamento.
        msgDiretto = messaggioDalCreatore(pacchetto, contenuto);
        if (msg->getKind() == TRACE_PACKET || dynamicPtrCast<const TraceM2>(contenuto) != nullptr) {
            handleTrace(pacchetto);
            return;
        }
        if (msg->getKind() == SNAP_PACKET || dynamicPtrCast<const SnapM2>(contenuto) != nullptr) {
            handleSnapshot(pacchetto);
            return;
        }
        if (msg->getKind() == DIGEST_PACKET || dynamicPtrCast<const DigestM2>(contenuto) != nullptr) {
            handleDigest(pacchetto);
            return;
        }

        // Difesa: sotto ci sono i rami di FANT, BANT e REQ, che leggono il
        // contenuto del pacchetto dando per scontato il proprio tipo. Se il
        // contenuto non e' nessuno dei tre, scartarlo qui e' l'unica cosa sicura
        // da fare: proseguire significherebbe reinterpretare byte di un
        // messaggio diverso.
        if (dynamicPtrCast<const FantM2>(contenuto) == nullptr
            && dynamicPtrCast<const BantM2>(contenuto) == nullptr
            && dynamicPtrCast<const ReqM2>(contenuto) == nullptr) {
            EV_WARN << "Ant2: messaggio di tipo inatteso scartato invece di reinterpretarlo" << endl;
            delete msg;
            return;
        }

        if (num_80211 == 1) {
            // Differentiating between FANT and BANT
            if (msg->getKind() == FANT_PACKET) {

                // --- Sicurezza: verifica firma del FANT come primo passo,
                // prima di allocare fhp, toccare tabelle o inoltrare.
                if (!verifyFant(check_and_cast<Packet *>(msg)->peekData<FantM2>())) {
                    delete msg;
                    return;
                }

                ForwardEntry *fhp = nullptr;
                auto recHello = staticPtrCast<FantM2>(check_and_cast<Packet *>(msg)->peekData<FantM2>()->dupShared());
                fhp = new ForwardEntry();
                fhp->hello = check_and_cast<Packet *>(msg->dup());

                if (msg->arrivedOn("ipIn")) {

                    Ipv4Address source = wirelessInterfaces[0]->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    std::string source_string = source.str();

                    // Reading Fant fields
                    Ipv4Address src;
                    Ipv4Address dst;
                    unsigned int msgsequencenumber;
                    int numHops;
                    Ipv4Address next;

                    src = recHello->getSrcAddress();
                    dst = recHello->getDstAddress();
                    msgsequencenumber = recHello->getSequencenumber();
                    next = recHello->getNextAddress();
                    numHops = recHello->getHopdistance();

                    EV_DETAIL << "========================================== new processing ====================================================" << endl;
                    EV_DETAIL << "FANT arrives, Source: " << src << " Destination: " << dst << " Sequence number: " << msgsequencenumber << " Hops number: " << numHops << endl;

                    std::string src_string = recHello->getSrcAddress().str();
                    std::string dst_string = recHello->getNextAddress().str();
                    std::string nxt_string = recHello->getNextAddress().str();

                    //////////////////////////////////////////////////////////////////////
                    // Create the key for the map

                    std::string key = src_string;
                    // Piu' GCS annunciano la stessa sorgente (la UPF): il numero di
                    // sequenza va distinto anche per la GCS che ha generato il FANT.
                    if (gcsAnycast && recHello->getHopAddressesArraySize() > 0) {
                        // nome del nodo (una GCS invia lo stesso FANT da entrambe le schede)
                        Ipv4Address origine = recHello->getHopAddresses(0);
                        auto& registro = scenRegistroNomi();
                        auto nomeOrigine = registro.find(origine.getInt());
                        key += "@" + (nomeOrigine != registro.end() ? nomeOrigine->second : origine.str());
                    }

                    if ((src == source) || (src == x2ppp_address)) {
                        EV_INFO << "Fant msg dropped. This message returned to the original creator.\n";
                        delete fhp;
                        delete msg;
                        return;

                    }

                    ///////////// Check if this packet has already been received with the same sequence number
                    if (receivedPackets[key].find(msgsequencenumber) != receivedPackets[key].end()) {
                        EV_INFO << "Duplicate Fant msg detected (Source: " << src_string << ", Destination: " << dst_string << ", Sequence number: " << msgsequencenumber << "). Dropping packet.\n";
                        delete fhp;
                        delete msg;
                        return;
                    }
                    // Store the source-destination pair and sequence number
                    receivedPackets[key].insert(msgsequencenumber);

                    ///// added learn all possible routes avoiding duplicate messages that generate loops ////
                    size_t size = recHello->getHopAddressesArraySize();
                    //Ipv4Address hopAddresses[size];
                    bool repeated = false;
                    for (int i = 0; i < recHello->getHopAddressesArraySize(); ++i) {
                        Ipv4Address address = recHello->getHopAddresses(i);
                        if (address == source) {
                            repeated = true;
                            break;
                        }
                    }

                    if (repeated == false) {
                        // added to save the destination (source of Fant), its next hop, and its number of hops
                        double pheromoneValue = depositoFeromone(nxt_string, numHops);   // 100/H oppure formula nuova
                        // CubeSat come riserva: FANT del core passato dal satellite
                        const bool viaSat = coreSatelliteFallback
                                && indirizziCore().count(src.getInt()) > 0
                                && passatoDalSatellite(recHello.get());

                        // update table
                        bool entryExists = false;
                        for (auto &entry : routingTable) {
                            if (entry.destinationAddress == src_string && entry.nextHop == nxt_string) {
                                if (viaSat)
                                    entry.pheromoneSat += pheromoneValue;
                                else
                                    entry.pheromone += pheromoneValue; // Update pheromone value
                                if (immediateRouteUpdate) aggiornaRottaPer(entry.destinationAddress);   // P4
                                EV_INFO << "Updated pheromone value for destination: " << entry.destinationAddress
                                        << ", Next Hop: " << entry.nextHop
                                        << ", New Pheromone: " << entry.pheromone << "\n";
                                entryExists = true;
                                break;
                            }
                        }
                        if (!entryExists) {
                            // Add the new entry to the table
                            RoutingTableEntry newEntry = {src_string, nxt_string, viaSat ? 0.0 : pheromoneValue};
                            newEntry.pheromoneSat = viaSat ? pheromoneValue : 0.0;
                            routingTable.push_back(newEntry);
                            if (immediateRouteUpdate) aggiornaRottaPer(src_string);   // P4
                            EV_INFO << "Added new entry to routing table: Destination: " << src_string << ", Next Hop: " << nxt_string << ", Pheromone: " << pheromoneValue << "\n";
                        }
                    }
                    else {
                        delete fhp;
                        delete msg;
                        return;
                    }

                    ////////////////// Add the new entry to the routing table (destination, gateway, sequence number)
                    ////////////////// Used to route the Bant when comes back to the originator

                    RoutingTableAntEntry newEntry = {src_string, dst_string, msgsequencenumber};
                    routingTableAnt.push_back(newEntry);

                    ///////////////// Processing when Unicast Fant arrives to destination ///////////////
                    if (dst == source || dst == x2ppp_address) {

                        EV_INFO << "Fant arrives to destination" << endl;
                        //////// get gateway for bant //////////////////
                        Ipv4Address gateway;
                        bool entryExists = false;
                        for (auto &entry : routingTableAnt) {
                            if (entry.destinationAddress == src_string && entry.sequenceNumber == msgsequencenumber) {
                                gateway = Ipv4Address(entry.gateway.c_str());
                                entryExists = true;
                                // entryExists = true;
                                break;
                            }
                        }
                        /////////////////////////////////////////////////

                        if (entryExists == false){
                            return;
                        }
                        else {
                            // MODIFICATO per sicurezza: cifratura + firma centralizzate in
                            // buildSecureBant() (vedi Ant2Crypto). Nessun campo sensibile
                            // (energia, throughput, coordinate, cluster_id, disponibilita')
                            // viene piu' impostato in chiaro qui.
                            auto bant_packet = buildSecureBant(src, gateway, msgsequencenumber, source);
                            auto bantAddressReq = bant_packet->addTag<L3AddressReq>();
                            bantAddressReq->setDestAddress(L3Address(broadcast_addr));
                            bantAddressReq->setSrcAddress(L3Address(source));
                            bant_packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
                            bant_packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                            bant_packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                            // Send the Bant packet
                            double waitTime3 = intuniform(1, 100);
                            waitTime3 = waitTime3 / 10000;
                            sendDelayed(bant_packet, waitTime3, "ipOut");
                            total_manet_packets++;

                            // Clean up
                            bant_packet = nullptr;
                            //packet = nullptr;
                            fhp = nullptr;
                        }

                    }

                    else {

                        auto packet = new Packet("Fant");
                        auto addressReq = packet->addTag<L3AddressReq>();
                        addressReq->setDestAddress(L3Address(broadcast_addr));
                        //addressReq->setSrcAddress(interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress());
                        addressReq->setSrcAddress(L3Address(source));
                        packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
                        packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        recHello->setNextAddress(source);
                        // ATTACCO (solo test): non incrementando il conteggio dei salti, i nodi
                        // a valle credono che il mittente sia adiacente. hopdistance e' un campo
                        // in chiaro non coperto dalla firma, quindi la manomissione e' invisibile
                        // al livello crittografico.
                        if (!attackHopDistance)
                            numHops++;

                        recHello->setHopdistance(numHops);
                        recHello->setSrcAddress(src);
                        recHello->setDstAddress(dst);
                        recHello->setSequencenumber(msgsequencenumber);
                        recHello->appendHopAddresses(source);
                        double waitTime = intuniform(1, 100);
                        waitTime = waitTime / 10000;
                        EV_DETAIL << "Forwarding Fant " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("FANT", B(recHello->getChunkLength()).get());
                        packet->insertAtBack(recHello);
                        packet->setKind(FANT_PACKET); // Set the packet type
                        sendDelayed(packet, waitTime, "ipOut");
                        total_manet_packets++;

                        //////// get gateway for bant //////////////////
                        Ipv4Address gateway;
                        bool entryExists = false;
                        for (auto &entry : routingTableAnt) {
                            if (entry.destinationAddress == src_string && entry.sequenceNumber == msgsequencenumber) {
                                gateway = Ipv4Address(entry.gateway.c_str());
                                entryExists = true;
                                // entryExists = true;
                                break;
                            }
                        }
                        /////////////////////////////////////////////////

                        if (entryExists==false){
                            return;
                        }
                        else {
                            // MODIFICATO per sicurezza: cifratura + firma centralizzate in
                            // buildSecureBant() (vedi Ant2Crypto). Stesso identico schema
                            // usato nel blocco "caso destinazione" poco sopra.
                            auto bant_packet = buildSecureBant(src, gateway, msgsequencenumber, source);
                            auto bantAddressReq = bant_packet->addTag<L3AddressReq>();
                            bantAddressReq->setDestAddress(L3Address(broadcast_addr));
                            bantAddressReq->setSrcAddress(L3Address(source));

                            bant_packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
                            bant_packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                            bant_packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                            // Send the Bant packet
                            double waitTime1 = intuniform(1, 100);
                            waitTime1 = waitTime1 / 10000;
                            sendDelayed(bant_packet, waitTime1, "ipOut");
                            total_manet_packets++;

                            // Clean up
                            bant_packet = nullptr;

                        }
                        //////////////////////////////////////////

                        packet = nullptr;
                        fhp = nullptr;

                        //////////////////////////////////////////
                    }
                }
            }

            else if (msg->getKind() == BANT_PACKET) {

                auto recHello = check_and_cast<Packet *>(msg)->peekData<BantM2>();

                // --- Aggiunto per sicurezza: verifica firma + decifratura, come PRIMA
                // cosa in assoluto, prima di allocare fhp, prima di toccare
                // routingTableAnt/statusTable, prima di un eventuale inoltro. Un
                // pacchetto che non supera questo controllo viene scartato subito,
                // senza propagarsi oltre: e' questo a chiudere il problema
                // dell'"amplificazione" da parte dei gateway di cui avevamo parlato.
                double energy, throughput, max_throughput;
                Coord node_position_neighbor;
                int cluster_id_;
                bool allowed_accept_request_node;
                double measure_time_node;
                if (!verifyAndDecryptBant(recHello, energy, throughput, node_position_neighbor,
                                           max_throughput, cluster_id_, allowed_accept_request_node,
                                           measure_time_node)) {
                    delete msg;
                    return;
                }

                // Regola 1: controllo sull'energia dichiarata (firma gia' verificata).
                // Regola 0: impronta della lettura dichiarata in questo BANT. Va
                // registrata PRIMA delle altre regole, perche' se la GCS ha gia'
                // pubblicato l'impronta di questa lettura il confronto scatta qui
                // e le regole 1-5 lavorano su una lettura gia' verificata.
                digestNotaMisura(recHello->getSrcAddress(), measure_time_node, throughput, energy,
                                 node_position_neighbor, max_throughput, ant2digest::Fonte::BANT);
                TotaliRegole primaDelleRegole = totaliRegole();

                checkEnergyRule(recHello->getSrcAddress(), energy, node_position_neighbor, measure_time_node,
                                "BANT", -1, -1, msgDiretto);
                checkPositionRule(recHello->getSrcAddress(), node_position_neighbor, measure_time_node, energy);
                checkAvailabilityRule(recHello->getSrcAddress(), allowed_accept_request_node, measure_time_node);
                checkHelpRule(recHello->getSrcAddress(), allowed_accept_request_node, node_position_neighbor, measure_time_node);
                checkBandRule(recHello->getSrcAddress(), max_throughput, throughput, energy, measure_time_node);

                // Quanti esiti hanno prodotto le cinque regole su questa lettura:
                // serve per poterli annullare se piu' tardi la GCS la smentisce.
                digestAttribuisciEsiti(recHello->getSrcAddress(), measure_time_node, primaDelleRegole);

                ForwardEntry *fhp = nullptr;
                fhp = new ForwardEntry();
                fhp->hello = check_and_cast<Packet *>(msg->dup());

                if (msg->arrivedOn("ipIn")) {

                    Ipv4Address source = interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    std::string source_string = source.str();

                    // Reading Fant fields
                    Ipv4Address src;
                    Ipv4Address dst;
                    unsigned int msgsequencenumber;
                    int numHops;
                    Ipv4Address next;
                    Ipv4Address gateway;

                    src = recHello->getSrcAddress();
                    dst = recHello->getDstAddress();
                    msgsequencenumber = recHello->getSequencenumber();
                    next = recHello->getNextAddress();
                    numHops = recHello->getHopdistance();
                    gateway = recHello->getGateway();
                    // NOTA: allowed_accept_request_node arriva gia' decifrato qui sopra,
                    // non si rilegge piu' un campo in chiaro dal pacchetto.
                    // "hops" resta concettualmente uguale a hopdistance (il numero di
                    // salti attraversati): e' un campo in chiaro, mutabile ad ogni hop,
                    // quindi lo prendiamo da qui e non dal payload cifrato.
                    double hops = static_cast<double>(numHops);

                    std::string src_string = recHello->getSrcAddress().str();
                    std::string dst_string = recHello->getNextAddress().str();
                    std::string nxt_string = recHello->getNextAddress().str();
                    std::string gateway_string = recHello->getGateway().str();
                    std::string destination_string = recHello->getDstAddress().str();

                    EV_DETAIL << "========================================== new processing ====================================================" << endl;
                    EV_DETAIL << "BANT arrives, Source: " << src << " Destination: " << dst << "Gateway: " << gateway_string << " Sequence number: " << msgsequencenumber << " Hops number: " << numHops << endl;

                    ////////////// Ant CONTROL FOR BANT (RETURN TO ORIGINATOR ADDRESS) /////////////////
                    Ipv4Address next_gateway;
                    bool entryExists1 = false;

                    if (gateway_string == source_string) {
                        for (auto &entry : routingTableAnt) {
                            if (entry.destinationAddress == destination_string && entry.sequenceNumber == msgsequencenumber) {
                                next_gateway = Ipv4Address(entry.gateway.c_str());
                                entryExists1 = true;
                                break;
                            }
                        }
                    }

                    ///////////////////////////////////////////////////////////////////////////////////

                    //if ((entryExists1 == true && gateway == source) || (dst == source &&  gateway == source )) {
                    if ((gateway == source) || (dst == source) || (dst == x2ppp_address)) {

                        /////// Add the status of the Bant generateor address to monitor table ///////////////
                        // MODIFICATO: energy/throughput/node_position_neighbor/hops/max_throughput/
                        // cluster_id_/allowed_accept_request_node arrivano gia' decifrati da
                        // verifyAndDecryptBant() in cima al blocco: non si rileggono piu' dal pacchetto.

                        double distance = calculateEuclideanDistance(node_position_neighbor, node_position);

                        // Check if the src_string already exists in the statusTable
                        auto it = std::find_if(statusTable.begin(), statusTable.end(),
                                               [&src_string](const StatusEntry& entry) {
                                                   return entry.destinationAddress == src_string;
                                               });

                        if (it != statusTable.end()) {
                            // Update existing entry
                            it->energy = energy;
                            it->throughput = throughput;
                            it->distance = distance;
                            it->hops = hops;
                            it->max_throughput = max_throughput;
                            it->cluster_id = cluster_id_;
                            it->allowed_accept_request = allowed_accept_request_node;
                            it->measure_time = measure_time_node;
                            EV_INFO << "Updated entry in monitor table: Host: " << src_string
                                    << ", Energy: " << energy << ", Throughput: " << throughput
                                    << ", Distance: " << distance << ", Hops: " << hops << "\n";
                        } else {
                            // Add new entry
                            StatusEntry newEntry = {src_string, energy, throughput, distance, hops, max_throughput, cluster_id_, allowed_accept_request_node, measure_time_node};
                            statusTable.push_back(newEntry);
                            EV_INFO << "Added new entry to monitor table: Host: " << src_string
                                    << ", Energy: " << energy << ", Throughput: " << throughput
                                    << ", Distance: " << distance << ", Hops: " << hops << "\n";
                        }
                        scenBant(src_string, energy, allowed_accept_request_node);   // diario dello scenario

                        /////////////////////////////////////////////////////////////////////////////////////
                        ///////// Save routing table Ant ////////////////////////////////////
                        double pheromoneValue = depositoFeromone(nxt_string, numHops);   // 100/H oppure formula nuova

                        /////////// routing table update /////////////
                        bool entryExists = false;

                        for (auto &entry : routingTable) {
                            if (entry.destinationAddress == src_string && entry.nextHop == nxt_string) {
                                entry.pheromone += pheromoneValue; // Update pheromone value
                                if (immediateRouteUpdate) aggiornaRottaPer(entry.destinationAddress);   // P4
                                EV_INFO << " Updated pheromone value for destination: " << entry.destinationAddress
                                        << ", Next Hop: " << entry.nextHop
                                        << ", New Pheromone: " << entry.pheromone << "\n";
                                entryExists = true;
                                break;
                            }
                        }

                        if (!entryExists) {
                            // Add the new entry to the routing table
                            RoutingTableEntry newEntry = {src_string, nxt_string, pheromoneValue};
                            routingTable.push_back(newEntry);
                            if (immediateRouteUpdate) aggiornaRottaPer(src_string);   // P4
                            EV_INFO << "Added new entry to routing table: Destination: " << src_string << ", Next Hop: " << nxt_string << ", Pheromone: " << pheromoneValue << "\n";
                        }

                        /////////////////////////////////////////////////////////

                    }

                    /////////////////////////// forward message ////////////////////

                    if (entryExists1 && gateway == source && ((dst != source) || (dst != x2ppp_address))){

                        auto packet = new Packet("Bant");
                        auto addressReq = packet->addTag<L3AddressReq>();
                        addressReq->setDestAddress(L3Address(broadcast_addr));
                        addressReq->setSrcAddress(source);
                        packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
                        packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        // MODIFICATO per sicurezza: recHello e' ora un puntatore a un
                        // BantM2 IMMUTABILE (const). Per inoltrarlo serve una copia
                        // mutabile, e su quella copia si toccano SOLO i campi di
                        // routing in chiaro (nextAddress, hopdistance, gateway).
                        // srcAddress/dstAddress/sequencenumber/ciphertext/authTag/
                        // signature restano byte-per-byte identici a come li ha
                        // prodotti il mittente originale: e' proprio questo che
                        // permette a chiunque, a qualunque hop, di continuare a
                        // verificarne la firma. Non si riscrive piu' qui dentro
                        // ne' "hops" ne' "allowed_accept_request": sono dati che
                        // riguardano il mittente originale, non il nodo che inoltra,
                        // e vivono cifrati dentro il payload sigillato dalla sua firma.
                        auto forwardedBant = staticPtrCast<BantM2>(recHello->dupShared());
                        // ATTACCO (solo test): non incrementando il conteggio dei salti, i nodi
                        // a valle credono che il mittente sia adiacente. hopdistance e' un campo
                        // in chiaro non coperto dalla firma, quindi la manomissione e' invisibile
                        // al livello crittografico.
                        if (!attackHopDistance)
                            numHops++;
                        forwardedBant->setNextAddress(source);
                        forwardedBant->setHopdistance(numHops);
                        forwardedBant->setGateway(next_gateway);

                        double waitTime = intuniform(1, 100);
                        waitTime = waitTime / 10000;
                        EV_DETAIL << "Forwarding Bant " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("BANT", B(forwardedBant->getChunkLength()).get());
                        packet->insertAtBack(forwardedBant);
                        packet->setKind(BANT_PACKET);  // Set the correct packet type
                        sendDelayed(packet, waitTime, "ipOut");
                        total_manet_packets++;
                        packet = nullptr;
                        fhp = nullptr;
                    }
                    else {
                        delete msg;
                        return;
                    }

                }
            }
            else if (msg->getKind() == REQ_PACKET) {
                total_req_packets++;

                auto recHelloConst = check_and_cast<Packet *>(msg)->peekData<ReqM2>();

                // --- Aggiunto per sicurezza: stesso schema del BANT. Verifica
                // firma + decifratura come primissimo passo, prima di allocare
                // fhp e prima di toccare qualunque tabella.
                Coord coordenates_to_be_recruited_coord;
                bool allowed_accept_request_sender;
                lastReqCluster = -1;
                if (!verifyAndDecryptReq(recHelloConst, coordenates_to_be_recruited_coord,
                                          allowed_accept_request_sender, &lastReqCluster)) {
                    delete msg;
                    return;
                }

                // Regola 2 (posizione): il REQ e' l'evento che giustifica uno
                // spostamento. Viene annotato qui, dopo la verifica della firma
                // e la decifratura, perche' solo ora mittente, destinatario,
                // numero di sequenza e posizione di chi chiede aiuto sono
                // affidabili.
                noteMoveEvent(recHelloConst->getSrcAddress(), recHelloConst->getDstAddress(),
                              coordenates_to_be_recruited_coord, recHelloConst->getSequencenumber());
                // Regola 0: una GCS annota il REQ anche per ripubblicarlo nel
                // bollettino. E' un fatto che i droni non possono procurarsi da
                // soli, perche' un REQ raggiunge solo una parte degli osservatori:
                // nelle misure fatte uno e' arrivato a 6 osservatori su 18, mentre
                // le GCS ne hanno visti 7 o 8 su 8. E' cio' che trasforma in
                // certezze i dubbi delle regole 2 e 4.
                digestRaccogliReq(recHelloConst->getSrcAddress(), recHelloConst->getDstAddress(),
                                  coordenates_to_be_recruited_coord, recHelloConst->getSequencenumber());

                ForwardEntry *fhp = nullptr;
                auto recHello = staticPtrCast<ReqM2>(recHelloConst->dupShared());
                fhp = new ForwardEntry();
                fhp->hello = check_and_cast<Packet *>(msg->dup());

                if (msg->arrivedOn("ipIn")) {

                    Ipv4Address source = interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    std::string source_string = source.str();

                    // Reading Fant fields
                    Ipv4Address src;
                    Ipv4Address dst;
                    unsigned int msgsequencenumber;
                    int numHops;
                    Ipv4Address next;

                    src = recHello->getSrcAddress();
                    dst = recHello->getDstAddress();
                    msgsequencenumber = recHello->getSequencenumber();
                    next = recHello->getNextAddress();
                    numHops = recHello->getHopdistance();

                    EV_DETAIL << "========================================== new processing ====================================================" << endl;
                    EV_DETAIL << "REQ arrives, Source: " << src << " Destination: " << dst << " Sequence number: " << msgsequencenumber << " Hops number: " << numHops << endl;

                    std::string src_string = recHello->getSrcAddress().str();
                    std::string dst_string = recHello->getNextAddress().str();
                    std::string nxt_string = recHello->getNextAddress().str();
                    // NOTA: le coordinate arrivano gia' decifrate in
                    // coordenates_to_be_recruited_coord (calcolato sopra da
                    // verifyAndDecryptReq()), non si rilegge piu' un campo in
                    // chiaro dal pacchetto.

                    //////////////////////////////////////////////////////////////////////
                    // Create the key for the m/p

                    std::string key = src_string;

                    if ((src == source) || (src == x2ppp_address)) {
                        EV_INFO << "Req msg dropped. This message returned to the original creator.\n";

                        //delete packet;
                        delete fhp;
                        delete msg;
                        return;

                    }

                    ///////////// Check if this packet has already been received with the same sequence number
                    if (receivedPackets[key].find(msgsequencenumber) != receivedPackets[key].end()) {
                        EV_INFO << "Duplicate Req msg detected Source: " << src_string << ", Destination: " << dst_string << ", Sequence number: " << msgsequencenumber << "). Dropping packet.\n";
                        //delete packet;
                        delete fhp;
                        delete msg;
                        return;
                    }

                    // Store the source-destination pair and sequence number
                    receivedPackets[key].insert(msgsequencenumber);


                    ///// added learn all possible routes avoiding duplicate messages that generate loops ////
                    size_t size = recHello->getHopAddressesArraySize();
                    Ipv4Address hopAddresses[size];
                    bool repeated = false;
                    for (int i = 0; i < recHello->getHopAddressesArraySize(); ++i) {
                        Ipv4Address address = recHello->getHopAddresses(i);
                        if (address == source) {
                            repeated = true;
                            break;
                        }
                    }

                    if (repeated == false) {
                        // added to save the destination (source of Fant), its next hop, and its number of hops
                        double pheromoneValue = 0.0;

                        // update table
                        bool entryExists = false;
                        for (auto &entry : routingTable) {
                            if (entry.destinationAddress == src_string && entry.nextHop == nxt_string) {
                                entry.pheromone += pheromoneValue; // Update pheromone value
                                if (immediateRouteUpdate) aggiornaRottaPer(entry.destinationAddress);   // P4
                                EV_INFO << "Updated pheromone value for destination: " << entry.destinationAddress
                                        << ", Next Hop: " << entry.nextHop
                                        << ", New Pheromone: " << entry.pheromone << "\n";
                                entryExists = true;
                                break;
                            }
                        }

                        if (!entryExists) {
                            // Add the new entry to the table
                            RoutingTableEntry newEntry = {src_string, nxt_string, pheromoneValue};
                            routingTable.push_back(newEntry);
                            if (immediateRouteUpdate) aggiornaRottaPer(src_string);   // P4
                            EV_INFO << "Added new entry to routing table: Destination: " << src_string << ", Next Hop: " << nxt_string << ", Pheromone: " << pheromoneValue << "\n";
                        }
                    }

                    ///////////// Update the Status table to deactivate recruited UAV //////////////////

                    std::string dst_req_string = recHello->getDstAddress().str();
                    // Check if the src_string already exists in the statusTable
                    auto it = std::find_if(statusTable.begin(), statusTable.end(),
                                           [&dst_req_string](const StatusEntry& entry) {
                                               return entry.destinationAddress == dst_req_string;
                                           });

                    if (it != statusTable.end()) {
                        // Update existing entry
                        it->allowed_accept_request = false;
                        EV_INFO << "Updated entry in status table: Host: " << src_string << "\n";
                    }

                    ////////////////// Add the new entry to the routing table (destination, gateway, sequence number)
                    ////////////////// Used to route the Bant when comes back to the originator

                    RoutingTableAntEntry newEntry = {src_string, dst_string, msgsequencenumber};
                    routingTableAnt.push_back(newEntry);



                    //////////////////////////////////////////

                    // diario dello scenario: esito di una richiesta d'aiuto (prima che cambi lo stato)
                    scenRichiestaRicevuta(src, dst, (dst == source) || (dst == x2ppp_address),
                                          allowed_accept_request, coordenates_to_be_recruited_coord);
                    // ATTACCO (solo test) attackIgnoreRecruit: il drone ignora del
                    // tutto i REQ a lui destinati. Non accetta, non cambia la propria
                    // disponibilita' e non si sposta, quindi chi ha chiesto aiuto resta
                    // senza aiuto senza che nulla nei suoi messaggi lo tradisca.
                    if ((allowed_accept_request == true) && !attackIgnoreRecruit
                        && ((dst == source) || (dst == x2ppp_address))) {
                        EV_INFO << "PETICION" << endl;
                        // Snapshot per cluster: il drone reclutato entra nel cluster di
                        // chi ha chiesto aiuto, dichiarato da quest'ultimo nel REQ
                        // (payload cifrato e firmato). Il cambio avviene in moveUav(),
                        // quando il drone si sposta davvero.
                        pendingRecruitCluster = lastReqCluster;
                        // ATTACCO (solo test) attackFalseHelp: il drone accetta, quindi
                        // mette la disponibilita' a falsa come farebbe un drone onesto,
                        // ma non programma lo spostamento: si comporta come se stesse
                        // aiutando e non aiuta nessuno.
                        if (!attackFalseHelp) {
                            double timer = recruitMoveDelay;
                            moveTimer = new cMessage("moveTimer");
                            scheduleAfter(timer , moveTimer); // Schedule the timer to trigger every second
                        }
                        allowed_accept_request = false;
                        // MODIFICATO per sicurezza: la coordinata arriva gia' decifrata
                        // come oggetto Coord (coordenates_to_be_recruited_coord); la
                        // riconvertiamo nello stesso formato stringa "(x, y, z)" che
                        // moveUav() si aspetta gia', cosi' non serve toccare moveUav().
                        std::stringstream ssCoord;
                        ssCoord << "(" << coordenates_to_be_recruited_coord.x << ", "
                                << coordenates_to_be_recruited_coord.y << ", "
                                << coordenates_to_be_recruited_coord.z << ")";
                        coordenates_to_be_recruited = ssCoord.str();

                        //////// code to update the energy /////

                        auto it = std::find_if(statusTable.begin(), statusTable.end(),
                                               [&src_string](const StatusEntry& entry) {
                                                   return entry.destinationAddress == src_string;
                                               });

                        if (it != statusTable.end()) {
                            double D = it->distance;
                            double E = node_energy;
                            double T_eff;
                            double Energy_consumption;

                            if (E>70) {
                                T_eff = D/17;
                                Energy_consumption = 720;
                            }
                            else if (E>40) {
                                T_eff = D/10;
                                Energy_consumption = 840;
                            }
                            else {
                                T_eff = D/3;
                                Energy_consumption = 1200;
                            }

                            int total_energy = T_eff * Energy_consumption;
                            emit(arrivalSignal3, static_cast<long>(total_energy));

                        }

                        //////////


                        //////////

                    }
                    else {

                        auto packet = new Packet("Request");
                        auto addressReq = packet->addTag<L3AddressReq>();
                        addressReq->setDestAddress(L3Address(broadcast_addr));
                        addressReq->setSrcAddress(interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress());
                        packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
                        packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        recHello->setNextAddress(source);
                        // ATTACCO (solo test): non incrementando il conteggio dei salti, i nodi
                        // a valle credono che il mittente sia adiacente. hopdistance e' un campo
                        // in chiaro non coperto dalla firma, quindi la manomissione e' invisibile
                        // al livello crittografico.
                        if (!attackHopDistance)
                            numHops++;
                        recHello->setHopdistance(numHops);
                        recHello->setSrcAddress(src);
                        recHello->setDstAddress(dst);
                        recHello->setSequencenumber(msgsequencenumber);
                        recHello->appendHopAddresses(source);
                        double waitTime = intuniform(1, 100);
                        waitTime = waitTime / 10000;
                        EV_DETAIL << "Forwarding Req " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("REQ", B(recHello->getChunkLength()).get());
                        packet->insertAtBack(recHello);
                        packet->setKind(REQ_PACKET); // Set the packet type
                        sendDelayed(packet, waitTime, "ipOut");
                        total_manet_packets++;
                        total_req_packets++;

                        packet = nullptr;

                    }

                    auto fant_message = makeShared<FantM2>();
                    fant_message->setChunkLength(b(128));
                    fant_message->setSrcAddress(source);
                    fant_message->setDstAddress(broadcast_addr);
                    sequencenumber += 1;
                    fant_message->setSequencenumber(sequencenumber);
                    fant_message->setNextAddress(source);
                    fant_message->setHopdistance(1);
                    fant_message->appendHopAddresses(source);

                    // firma Ed25519 del FANT prima dell'invio
                    signFant(fant_message);
                    auto packet = new Packet("Fant", fant_message);
                    auto addressReq = packet->addTag<L3AddressReq>();
                    packet->setKind(FANT_PACKET);
                    addressReq->setDestAddress(L3Address(broadcast_addr));
                    addressReq->setSrcAddress(L3Address(source));

                    packet->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
                    packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                    packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                    double waitTime1 = 2;
                    sendDelayed(packet, waitTime1, "ipOut");
                    total_manet_packets++;
                    total_req_packets++;

                    fant_message = nullptr;
                    packet = nullptr;
                    fhp = nullptr;
                }

            }
            else {
            // Unknown or unexpected packet type, handle accordingly
            delete msg;
            return;
            }
        }
        else if (num_80211 == 2){
            // Differentiating between FANT and BANT
            if (msg->getKind() == FANT_PACKET) {


                ForwardEntry *fhp = nullptr;
                // --- Sicurezza: verifica firma del FANT come primo passo.
                if (!verifyFant(check_and_cast<Packet *>(msg)->peekData<FantM2>())) {
                    delete msg;
                    return;
                }

                auto recHello1 = staticPtrCast<FantM2>(check_and_cast<Packet *>(msg)->peekData<FantM2>()->dupShared());
                auto recHello2 = staticPtrCast<FantM2>(check_and_cast<Packet *>(msg)->peekData<FantM2>()->dupShared());

                fhp = new ForwardEntry();
                fhp->hello = check_and_cast<Packet *>(msg->dup());

                if (msg->arrivedOn("ipIn")) {

                    Ipv4Address source = wirelessInterfaces[0]->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    //------
                    Ipv4Address source_a = wirelessInterfaces[0]->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    Ipv4Address source_b = wirelessInterfaces[1]->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    //-------
                    std::string source_string = source.str();

                    std::string source_string_a = source_a.str();
                    std::string source_string_b = source_b.str();

                    // Reading Fant fields
                    Ipv4Address src;
                    Ipv4Address dst;
                    unsigned int msgsequencenumber;
                    int numHops;
                    Ipv4Address next;

                    src = recHello1->getSrcAddress();
                    dst = recHello1->getDstAddress();
                    msgsequencenumber = recHello1->getSequencenumber();
                    next = recHello1->getNextAddress();
                    numHops = recHello1->getHopdistance();

                    EV_DETAIL << "========================================== new processing ====================================================" << endl;
                    EV_DETAIL << "FANT arrives, Source: " << src << " Destination: " << dst << " Sequence number: " << msgsequencenumber << " Hops number: " << numHops << endl;

                    std::string src_string = recHello1->getSrcAddress().str();
                    std::string dst_string = recHello1->getNextAddress().str();
                    std::string nxt_string = recHello1->getNextAddress().str();

                    //////////////////////////////////////////////////////////////////////
                    // Create the key for the map

                    std::string key = src_string;
                    // Piu' GCS annunciano la stessa sorgente (la UPF): vedi gcsAnycast.
                    if (gcsAnycast && recHello1->getHopAddressesArraySize() > 0) {
                        // nome del nodo (una GCS invia lo stesso FANT da entrambe le schede)
                        Ipv4Address origine = recHello1->getHopAddresses(0);
                        auto& registro = scenRegistroNomi();
                        auto nomeOrigine = registro.find(origine.getInt());
                        key += "@" + (nomeOrigine != registro.end() ? nomeOrigine->second : origine.str());
                    }

                    if ((src == source_a) || (src == source_b) || (src == x2ppp_address)) {
                        EV_INFO << "Fant msg dropped. This message returned to the original creator.\n";

                        delete fhp;
                        delete msg;
                        return;

                    }

                    ///// added learn all possible routes avoiding duplicate messages that generate loops ////
                    size_t size = recHello1->getHopAddressesArraySize();
                    Ipv4Address hopAddresses[size];
                    bool repeated = false;
                    for (int i = 0; i < recHello1->getHopAddressesArraySize(); ++i) {
                        Ipv4Address address = recHello1->getHopAddresses(i);
                        if (address == source_a || address == source_b) {
                            repeated = true;
                            break;
                        }
                    }

                    if (repeated == false) {
                        // added to save the destination (source of Fant), its next hop, and its number of hops
                        double pheromoneValue = depositoFeromone(nxt_string, numHops);   // 100/H oppure formula nuova
                        // CubeSat come riserva: FANT del core passato dal satellite
                        const bool viaSat = coreSatelliteFallback
                                && indirizziCore().count(src.getInt()) > 0
                                && passatoDalSatellite(recHello1.get());

                        // update table
                        bool entryExists = false;
                        for (auto &entry : routingTable) {
                            if (entry.destinationAddress == src_string && entry.nextHop == nxt_string) {
                                if (viaSat)
                                    entry.pheromoneSat += pheromoneValue;
                                else
                                    entry.pheromone += pheromoneValue; // Update pheromone value
                                if (immediateRouteUpdate) aggiornaRottaPer(entry.destinationAddress);   // P4
                                EV_INFO << "Updated pheromone value for destination: " << entry.destinationAddress
                                        << ", Next Hop: " << entry.nextHop
                                        << ", New Pheromone: " << entry.pheromone << "\n";
                                entryExists = true;
                                break;
                            }
                        }
                        if (!entryExists) {
                            // Add the new entry to the table
                            RoutingTableEntry newEntry = {src_string, nxt_string, viaSat ? 0.0 : pheromoneValue};
                            newEntry.pheromoneSat = viaSat ? pheromoneValue : 0.0;
                            routingTable.push_back(newEntry);
                            if (immediateRouteUpdate) aggiornaRottaPer(src_string);   // P4
                            EV_INFO << "Added new entry to routing table: Destination: " << src_string << ", Next Hop: " << nxt_string << ", Pheromone: " << pheromoneValue << "\n";
                        }
                    }

                    ///////////// Check if this packet has already been received with the same sequence number
                    if (receivedPackets[key].find(msgsequencenumber) != receivedPackets[key].end()) {
                        EV_INFO << "Duplicate Fant msg detected (Source: " << src_string << ", Destination: " << dst_string << ", Sequence number: " << msgsequencenumber << "). Dropping packet.\n";
                        delete fhp;
                        delete msg;
                        return;
                    }

                    // Store the source-destination pair and sequence number
                    receivedPackets[key].insert(msgsequencenumber);

                    ////////////////// Add the new entry to the routing table (destination, gateway, sequence number)
                    ////////////////// Used to route the Bant when comes back to the originator

                    RoutingTableAntEntry newEntry = {src_string, dst_string, msgsequencenumber};
                    routingTableAnt.push_back(newEntry);

                    ///////////////// Processing when Unicast Fant arrives to destination ///////////////
                    if (dst == source_a || dst == source_b || dst == x2ppp_address) {

                        //////// get gateway for bant //////////////////
                        Ipv4Address gateway;
                        bool entryExists = false;
                        for (auto &entry : routingTableAnt) {
                            if (entry.destinationAddress == src_string && entry.sequenceNumber == msgsequencenumber) {
                                gateway = Ipv4Address(entry.gateway.c_str());
                                entryExists = true;
                                break;
                            }
                        }
                        /////////////////////////////////////////////////

                        if (entryExists==false){
                            return;
                        }
                        else {
                            //////////// sent to wlan0 /////////
                            // MODIFICATO per sicurezza: cifratura + firma centralizzate in
                            // buildSecureBant(), stesso schema usato altrove.
                            auto bant_packet = buildSecureBant(src, gateway, msgsequencenumber, source_a);
                            auto bantAddressReq = bant_packet->addTag<L3AddressReq>();
                            bantAddressReq->setDestAddress(L3Address(broadcast_addr));
                            bantAddressReq->setSrcAddress(source_a);

                            bant_packet->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
                            bant_packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                            bant_packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                            double waitTime = intuniform(1, 100);
                            waitTime = waitTime / 10000;
                            sendDelayed(bant_packet, waitTime, "ipOut");
                            total_manet_packets++;

                            //////////// sent to wlan1 /////////
                            auto bant_packet1 = buildSecureBant(src, gateway, msgsequencenumber, source_a);
                            auto bantAddressReq1 = bant_packet1->addTag<L3AddressReq>();
                            bantAddressReq1->setDestAddress(L3Address(broadcast_addr));
                            bantAddressReq1->setSrcAddress(source_b);

                            bant_packet1->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[1]->getInterfaceId());
                            bant_packet1->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                            bant_packet1->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                            double waitTime1 = intuniform(1, 100);
                            waitTime1 = waitTime1 / 10000;
                            sendDelayed(bant_packet1, waitTime1, "ipOut");
                            total_manet_packets++;

                            // Clean up
                            bant_packet = nullptr;
                            bant_packet1 = nullptr;


                        }
                        //////////////////////////////////////////

                        fhp = nullptr;


                    }

                    else {

                        auto packet1 = new Packet("Fant");
                        auto addressReq1 = packet1->addTag<L3AddressReq>();
                        addressReq1->setDestAddress(L3Address(broadcast_addr));
                        addressReq1->setSrcAddress(L3Address(source_a));
                        packet1->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
                        packet1->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet1->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        auto packet2 = new Packet("Fant");
                        auto addressReq2 = packet2->addTag<L3AddressReq>();
                        addressReq2->setDestAddress(L3Address(broadcast_addr));
                        addressReq2->setSrcAddress(L3Address(source_b));
                        packet2->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[1]->getInterfaceId());
                        packet2->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet2->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        ///////////// sent to wlan0 ////////////
                        recHello1->setNextAddress(source_a);
                        // ATTACCO (solo test): non incrementando il conteggio dei salti, i nodi
                        // a valle credono che il mittente sia adiacente. hopdistance e' un campo
                        // in chiaro non coperto dalla firma, quindi la manomissione e' invisibile
                        // al livello crittografico.
                        if (!attackHopDistance)
                            numHops++;
                        recHello1->setHopdistance(numHops);
                        recHello1->setSrcAddress(src);
                        recHello1->setDstAddress(dst);
                        recHello1->setSequencenumber(msgsequencenumber);
                        recHello1->appendHopAddresses(source_a);
                        double waitTime = intuniform(1, 100);
                        waitTime = waitTime / 10000;
                        EV_DETAIL << "Forwarding Fant " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("FANT", B(recHello1->getChunkLength()).get());
                        packet1->insertAtBack(recHello1);
                        packet1->setKind(FANT_PACKET); // Set the packet type
                        sendDelayed(packet1, waitTime, "ipOut");
                        total_manet_packets++;


                        ///////////// sent to wlan1 ////////////
                        recHello2->setNextAddress(source_a);
                        recHello2->setHopdistance(numHops);
                        recHello2->setSrcAddress(src);
                        recHello2->setDstAddress(dst);
                        recHello2->setSequencenumber(msgsequencenumber);
                        recHello2->appendHopAddresses(source_a);
                        double waitTime2 = intuniform(1, 100);
                        waitTime2 = waitTime2 / 10000;
                        EV_DETAIL << "Forwarding Fant " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("FANT", B(recHello2->getChunkLength()).get());
                        packet2->insertAtBack(recHello2);
                        packet2->setKind(FANT_PACKET); // Set the packet type
                        sendDelayed(packet2, waitTime2, "ipOut");
                        total_manet_packets++;

                        //////// get gateway for bant //////////////////
                        Ipv4Address gateway;
                        bool entryExists = false;
                        for (auto &entry : routingTableAnt) {
                            if (entry.destinationAddress == src_string && entry.sequenceNumber == msgsequencenumber) {
                                gateway = Ipv4Address(entry.gateway.c_str());
                                entryExists = true;
                                // entryExists = true;
                                break;
                            }
                        }
                        /////////////////////////////////////////////////

                        if (entryExists==false){
                            return;
                        }
                        else {
                            //////////// sent to wlan0 /////////
                            // MODIFICATO per sicurezza: cifratura + firma centralizzate in
                            // buildSecureBant(), stesso schema usato sopra.
                            auto bant_packet = buildSecureBant(src, gateway, msgsequencenumber, source_a);
                            auto bantAddressReq = bant_packet->addTag<L3AddressReq>();
                            bantAddressReq->setDestAddress(L3Address(broadcast_addr));
                            bantAddressReq->setSrcAddress(source_a);

                            bant_packet->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
                            bant_packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                            bant_packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                            double waitTime = intuniform(1, 100);
                            waitTime = waitTime / 10000;
                            sendDelayed(bant_packet, waitTime, "ipOut");
                            total_manet_packets++;

                            //////////// sent to wlan1 /////////
                            auto bant_packet1 = buildSecureBant(src, gateway, msgsequencenumber, source_a);
                            auto bantAddressReq1 = bant_packet1->addTag<L3AddressReq>();
                            bantAddressReq1->setDestAddress(L3Address(broadcast_addr));
                            bantAddressReq1->setSrcAddress(source_b);

                            bant_packet1->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[1]->getInterfaceId());
                            bant_packet1->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                            bant_packet1->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                            double waitTime1 = intuniform(1, 100);
                            waitTime1 = waitTime1 / 10000;
                            sendDelayed(bant_packet1, waitTime1, "ipOut");
                            total_manet_packets++;

                            // Clean up
                            bant_packet = nullptr;
                            bant_packet1 = nullptr;


                        }
                        //////////////////////////////////////////

                        packet1 = nullptr;
                        packet2 = nullptr;

                        fhp = nullptr;

                        //////////////////////////////////////////
                    }
                }
            }

            else if (msg->getKind() == BANT_PACKET) {

                auto recHelloConst = check_and_cast<Packet *>(msg)->peekData<BantM2>();

                // --- Aggiunto per sicurezza: stesso schema del ramo a interfaccia
                // singola. Verifica firma + decifratura come primissimo passo.
                double energy, throughput, max_throughput;
                Coord node_position_neighbor;
                int cluster_id_;
                bool allowed_accept_request_node;
                double measure_time_node;
                if (!verifyAndDecryptBant(recHelloConst, energy, throughput, node_position_neighbor,
                                           max_throughput, cluster_id_, allowed_accept_request_node,
                                           measure_time_node)) {
                    delete msg;
                    return;
                }

                // Regola 1: controllo sull'energia dichiarata (firma gia' verificata).
                // Regola 0: impronta della lettura dichiarata in questo BANT. Va
                // registrata PRIMA delle altre regole, perche' se la GCS ha gia'
                // pubblicato l'impronta di questa lettura il confronto scatta qui
                // e le regole 1-5 lavorano su una lettura gia' verificata.
                digestNotaMisura(recHelloConst->getSrcAddress(), measure_time_node, throughput, energy,
                                 node_position_neighbor, max_throughput, ant2digest::Fonte::BANT);
                TotaliRegole primaDelleRegole = totaliRegole();

                checkEnergyRule(recHelloConst->getSrcAddress(), energy, node_position_neighbor, measure_time_node,
                                "BANT", -1, -1, msgDiretto);
                checkPositionRule(recHelloConst->getSrcAddress(), node_position_neighbor, measure_time_node, energy);
                checkAvailabilityRule(recHelloConst->getSrcAddress(), allowed_accept_request_node, measure_time_node);
                checkHelpRule(recHelloConst->getSrcAddress(), allowed_accept_request_node, node_position_neighbor, measure_time_node);
                checkBandRule(recHelloConst->getSrcAddress(), max_throughput, throughput, energy, measure_time_node);

                // Quanti esiti hanno prodotto le cinque regole su questa lettura:
                // serve per poterli annullare se piu' tardi la GCS la smentisce.
                digestAttribuisciEsiti(recHelloConst->getSrcAddress(), measure_time_node, primaDelleRegole);

                auto recHello1 = staticPtrCast<BantM2>(recHelloConst->dupShared());
                auto recHello2 = staticPtrCast<BantM2>(recHelloConst->dupShared());

                ForwardEntry *fhp = nullptr;
                fhp = new ForwardEntry();
                fhp->hello = check_and_cast<Packet *>(msg->dup());

                if (msg->arrivedOn("ipIn")) {

                    Ipv4Address source = interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    Ipv4Address source_a = wirelessInterfaces[0]->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    Ipv4Address source_b = wirelessInterfaces[0]->getProtocolData<Ipv4InterfaceData>()->getIPAddress();

                    std::string source_string = source.str();
                    std::string source_string_a = source_a.str();
                    std::string source_string_b = source_b.str();

                    // Reading Fant fields
                    Ipv4Address src;
                    Ipv4Address dst;
                    unsigned int msgsequencenumber;
                    int numHops;
                    Ipv4Address next;
                    Ipv4Address gateway;

                    src = recHello1->getSrcAddress();
                    dst = recHello1->getDstAddress();
                    msgsequencenumber = recHello1->getSequencenumber();
                    next = recHello1->getNextAddress();
                    numHops = recHello1->getHopdistance();
                    gateway = recHello1->getGateway();
                    // "hops" arriva dal campo hopdistance in chiaro (vedi nota nel
                    // ramo a interfaccia singola): concettualmente lo stesso dato.
                    double hops = static_cast<double>(numHops);

                    std::string src_string = recHello1->getSrcAddress().str();
                    std::string dst_string = recHello1->getNextAddress().str();
                    std::string nxt_string = recHello1->getNextAddress().str();
                    std::string gateway_string = recHello1->getGateway().str();
                    std::string destination_string = recHello1->getDstAddress().str();

                    EV_DETAIL << "========================================== new processing ====================================================" << endl;
                    EV_DETAIL << "BANT arrives, Source: " << src << " Destination: " << dst << "Gateway: " << gateway_string << " Sequence number: " << msgsequencenumber << " Hops number: " << numHops << endl;

                    ////////////// Ant CONTROL FOR BANT (RETURN TO ORIGINATOR ADDRESS) /////////////////
                    Ipv4Address next_gateway;
                    bool entryExists1 = false;

                    if (gateway_string == source_string_a || gateway_string == source_string_b){
                        for (auto &entry : routingTableAnt) {
                            if (entry.destinationAddress == destination_string && entry.sequenceNumber == msgsequencenumber) {
                                next_gateway = Ipv4Address(entry.gateway.c_str());
                                entryExists1 = true;
                                break;
                            }
                        }
                    }

                    ///////////////////////////////////////////////////////////////////////////////////

                    if ((gateway == source_a) || (gateway == source_b) || (dst == source_a) || (dst == source_b) || (dst == x2ppp_address)) {

                        /////// Add the status of the Bant generateor address to monitor table ///////////////
                        // MODIFICATO per sicurezza: energy/throughput/node_position_neighbor/
                        // max_throughput/cluster_id_/allowed_accept_request_node arrivano gia'
                        // decifrati da verifyAndDecryptBant() in cima al blocco.

                        double distance = calculateEuclideanDistance(node_position_neighbor, node_position);

                        // Check if the src_string already exists in the statusTable
                        auto it = std::find_if(statusTable.begin(), statusTable.end(),
                                               [&src_string](const StatusEntry& entry) {
                                                   return entry.destinationAddress == src_string;
                                               });

                        if (it != statusTable.end()) {
                            // Update existing entry
                            it->energy = energy;
                            it->throughput = throughput;
                            it->distance = distance;
                            it->hops = hops;
                            it->max_throughput = max_throughput;
                            it->cluster_id = cluster_id_;
                            it->allowed_accept_request = allowed_accept_request_node;
                            it->measure_time = measure_time_node;
                            EV_INFO << "Updated entry in monitor table: Host: " << src_string
                                    << ", Energy: " << energy << ", Throughput: " << throughput
                                    << ", Distance: " << distance << ", Hops: " << hops << "\n";
                        } else {
                            // Add new entry
                            StatusEntry newEntry = {src_string, energy, throughput, distance, hops, max_throughput, cluster_id_, allowed_accept_request_node, measure_time_node};
                            statusTable.push_back(newEntry);
                            EV_INFO << "Added new entry to monitor table: Host: " << src_string
                                    << ", Energy: " << energy << ", Throughput: " << throughput
                                    << ", Distance: " << distance << ", Hops: " << hops << "\n";
                        }
                        scenBant(src_string, energy, allowed_accept_request_node);   // diario dello scenario

                        /////////////////////////////////////////////////////////////////////////////////////
                        ///////// Save routing table Ant ////////////////////////////////////
                        double pheromoneValue = depositoFeromone(nxt_string, numHops);   // 100/H oppure formula nuova

                        /////////// routing table update /////////////
                        bool entryExists = false;

                        for (auto &entry : routingTable) {
                            if (entry.destinationAddress == src_string && entry.nextHop == nxt_string) {
                                entry.pheromone += pheromoneValue; // Update pheromone value
                                if (immediateRouteUpdate) aggiornaRottaPer(entry.destinationAddress);   // P4
                                EV_INFO << "Updated pheromone value for destination: " << entry.destinationAddress
                                        << ", Next Hop: " << entry.nextHop
                                        << ", New Pheromone: " << entry.pheromone << "\n";
                                entryExists = true;
                                break;
                            }
                        }

                        if (!entryExists) {
                            // Add the new entry to the routing table
                            RoutingTableEntry newEntry = {src_string, nxt_string, pheromoneValue};
                            routingTable.push_back(newEntry);
                            if (immediateRouteUpdate) aggiornaRottaPer(src_string);   // P4
                            EV_INFO << "Added new entry to routing table: Destination: " << src_string << ", Next Hop: " << nxt_string << ", Pheromone: " << pheromoneValue << "\n";
                        }

                        /////////////////////////////////////////////////////////

                        /////////////////////////////////////////////////////////

                        // Print the routing table after updating
                        EV_INFO << "== Routing table:\n";
                        for (const auto& entry : routingTable) {
                            EV_INFO << "Destination: " << entry.destinationAddress
                                    << ", Next Hop: " << entry.nextHop
                                    << ", Pheromone: " << entry.pheromone << "\n";
                        }
                    }

                    /////////////////////////// forward message ////////////////////

                    if (entryExists1 && (gateway == source_a || gateway == source_b) && (dst != source_a || dst != source_b)) {

                        auto packet1 = new Packet("Bant");
                        auto addressReq1 = packet1->addTag<L3AddressReq>();
                        addressReq1->setDestAddress(L3Address(broadcast_addr));
                        addressReq1->setSrcAddress(L3Address(source_a));
                        packet1->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
                        packet1->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet1->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        auto packet2 = new Packet("Bant");
                        auto addressReq2 = packet2->addTag<L3AddressReq>();
                        addressReq2->setDestAddress(L3Address(broadcast_addr));
                        addressReq2->setSrcAddress(L3Address(source_b));
                        packet2->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[1]->getInterfaceId());
                        packet2->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet2->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        ////////// send to wlan0 ////////////////
                        recHello1->setNextAddress(source_a);
                        // ATTACCO (solo test): non incrementando il conteggio dei salti, i nodi
                        // a valle credono che il mittente sia adiacente. hopdistance e' un campo
                        // in chiaro non coperto dalla firma, quindi la manomissione e' invisibile
                        // al livello crittografico.
                        if (!attackHopDistance)
                            numHops++;
                        recHello1->setHopdistance(numHops);
                        recHello1->setGateway(next_gateway);
                        double waitTime = intuniform(1, 100);
                        waitTime = waitTime / 10000;
                        EV_DETAIL << "Forwarding Bant " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("BANT", B(recHello1->getChunkLength()).get());
                        packet1->insertAtBack(recHello1);
                        packet1->setKind(BANT_PACKET);  // Set the correct packet type
                        sendDelayed(packet1, waitTime, "ipOut");
                        total_manet_packets++;

                        ////////// send to wlan1 ////////////////
                        recHello2->setNextAddress(source_b);
                        recHello2->setHopdistance(numHops);
                        recHello2->setGateway(next_gateway);
                        double waitTime2 = intuniform(1, 100);
                        waitTime2 = waitTime2 / 10000;
                        EV_DETAIL << "Forwarding Bant " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("BANT", B(recHello2->getChunkLength()).get());
                        packet2->insertAtBack(recHello2);
                        packet2->setKind(BANT_PACKET);  // Set the correct packet type
                        sendDelayed(packet2, waitTime2, "ipOut");
                        total_manet_packets++;

                        packet1 = nullptr;
                        packet2 = nullptr;

                        fhp = nullptr;
                    }
                    else {
                        delete msg;
                        return;
                    }

                }
            }
            else if (msg->getKind() == REQ_PACKET) {
                total_req_packets++;

                auto recHelloConstReq = check_and_cast<Packet *>(msg)->peekData<ReqM2>();

                // --- Aggiunto per sicurezza: stesso schema usato ovunque altrove.
                // Questo era l'ultimo punto del file rimasto privo del controllo.
                Coord coordenates_to_be_recruited_coord_dual;
                bool allowed_accept_request_sender_dual;
                if (!verifyAndDecryptReq(recHelloConstReq, coordenates_to_be_recruited_coord_dual,
                                          allowed_accept_request_sender_dual)) {
                    delete msg;
                    return;
                }

                // Regola 2 (posizione): si annota l'evento, come nell'altro
                // punto in cui un REQ viene verificato.
                noteMoveEvent(recHelloConstReq->getSrcAddress(), recHelloConstReq->getDstAddress(),
                              coordenates_to_be_recruited_coord_dual, recHelloConstReq->getSequencenumber());
                // Regola 0: una GCS annota il REQ anche per ripubblicarlo nel
                // bollettino. E' un fatto che i droni non possono procurarsi da
                // soli, perche' un REQ raggiunge solo una parte degli osservatori:
                // nelle misure fatte uno e' arrivato a 6 osservatori su 18, mentre
                // le GCS ne hanno visti 7 o 8 su 8. E' cio' che trasforma in
                // certezze i dubbi delle regole 2 e 4.
                digestRaccogliReq(recHelloConstReq->getSrcAddress(), recHelloConstReq->getDstAddress(),
                                  coordenates_to_be_recruited_coord_dual, recHelloConstReq->getSequencenumber());

                ForwardEntry *fhp = nullptr;
                auto recHello1 = staticPtrCast<ReqM2>(recHelloConstReq->dupShared());
                auto recHello2 = staticPtrCast<ReqM2>(recHelloConstReq->dupShared());

                fhp = new ForwardEntry();
                fhp->hello = check_and_cast<Packet *>(msg->dup());

                if (msg->arrivedOn("ipIn")) {

                    Ipv4Address source = interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    Ipv4Address source_a = wirelessInterfaces[0]->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
                    Ipv4Address source_b = wirelessInterfaces[1]->getProtocolData<Ipv4InterfaceData>()->getIPAddress();

                    std::string source_string = source.str();
                    std::string source_string_a = source_a.str();
                    std::string source_string_b = source_b.str();

                    // Reading Fant fields
                    Ipv4Address src;
                    Ipv4Address dst;
                    unsigned int msgsequencenumber;
                    int numHops;
                    Ipv4Address next;

                    src = recHello1->getSrcAddress();
                    dst = recHello1->getDstAddress();
                    msgsequencenumber = recHello1->getSequencenumber();
                    next = recHello1->getNextAddress();
                    numHops = recHello1->getHopdistance();

                    EV_DETAIL << "========================================== new processing ====================================================" << endl;
                    EV_DETAIL << "REQ arrives, Source: " << src << " Destination: " << dst << " Sequence number: " << msgsequencenumber << " Hops number: " << numHops << endl;

                    std::string src_string = recHello1->getSrcAddress().str();
                    std::string dst_string = recHello1->getNextAddress().str();
                    std::string nxt_string = recHello1->getNextAddress().str();

                    //////////////////////////////////////////////////////////////////////
                    // Create the key for the m/p

                    std::string key = src_string;

                    if ((src == source_a) || (src == source_b) || (src == x2ppp_address)) {
                        EV_INFO << "Req msg dropped. This message returned to the original creator.\n";

                        delete fhp;
                        delete msg;
                        return;

                    }

                    ///// added learn all possible routes avoiding duplicate messages that generate loops ////
                    size_t size = recHello1->getHopAddressesArraySize();
                    Ipv4Address hopAddresses[size];
                    bool repeated = false;
                    for (int i = 0; i < recHello1->getHopAddressesArraySize(); ++i) {
                        Ipv4Address address = recHello1->getHopAddresses(i);
                        if (address == source_a || address == source_b) {
                            repeated = true;
                            break;
                        }
                    }

                    if (repeated == false) {
                        // added to save the destination (source of Fant), its next hop, and its number of hops
                        double pheromoneValue = 0.0;

                        // update table
                        bool entryExists = false;
                        for (auto &entry : routingTable) {
                            if (entry.destinationAddress == src_string && entry.nextHop == nxt_string) {
                                entry.pheromone += pheromoneValue; // Update pheromone value
                                if (immediateRouteUpdate) aggiornaRottaPer(entry.destinationAddress);   // P4
                                EV_INFO << "Updated pheromone value for destination: " << entry.destinationAddress
                                        << ", Next Hop: " << entry.nextHop
                                        << ", New Pheromone: " << entry.pheromone << "\n";
                                entryExists = true;
                                break;
                            }
                        }
                        if (!entryExists) {
                            // Add the new entry to the table
                            RoutingTableEntry newEntry = {src_string, nxt_string, pheromoneValue};
                            routingTable.push_back(newEntry);
                            if (immediateRouteUpdate) aggiornaRottaPer(src_string);   // P4
                            EV_INFO << "Added new entry to routing table: Destination: " << src_string << ", Next Hop: " << nxt_string << ", Pheromone: " << pheromoneValue << "\n";
                        }
                    }

                    ///////////// Update the Status table to deactivate recruited UAV //////////////////

                    std::string dst_req_string = recHello1->getDstAddress().str();
                    // Check if the src_string already exists in the statusTable
                    auto it = std::find_if(statusTable.begin(), statusTable.end(),
                                           [&dst_req_string](const StatusEntry& entry) {
                                               return entry.destinationAddress == dst_req_string;
                                           });

                    if (it != statusTable.end()) {
                        // Update existing entry
                        it->allowed_accept_request = false;
                        EV_INFO << "Updated entry in status table: Host: " << src_string << "\n";
                    }

                    ///////////// Check if this packet has already been received with the same sequence number
                    if (receivedPackets[key].find(msgsequencenumber) != receivedPackets[key].end()) {
                        EV_INFO << "Duplicate Req msg detected Source: " << src_string << ", Destination: " << dst_string << ", Sequence number: " << msgsequencenumber << "). Dropping packet.\n";

                        delete fhp;
                        delete msg;
                        return;
                    }

                    // Store the source-destination pair and sequence number
                    receivedPackets[key].insert(msgsequencenumber);

                    ////////////////// Add the new entry to the routing table (destination, gateway, sequence number)
                    ////////////////// Used to route the Bant when comes back to the originator

                    RoutingTableAntEntry newEntry = {src_string, dst_string, msgsequencenumber};
                    routingTableAnt.push_back(newEntry);

                    ///////////////// Processing when Unicast Fant arrives to destination ///////////////


                    // diario dello scenario: esito di una richiesta d'aiuto (prima che cambi lo stato)
                    scenRichiestaRicevuta(src, dst, (dst == source_a) || (dst == source_b) || (dst == x2ppp_address),
                                          allowed_accept_request, coordenates_to_be_recruited_coord_dual);
                    if ((allowed_accept_request == true) && ((dst == source_a) || (dst == source_b) || (dst == x2ppp_address))) {
                        EV_INFO << "PETICION" << endl;
                        double timer = recruitMoveDelay;
                        moveTimer = new cMessage("moveTimer");
                        scheduleAfter(timer , moveTimer); // Schedule the timer to trigger every second
                        allowed_accept_request = false;
                    }
                    else {
                        auto packet1 = new Packet("Request");
                        auto addressReq1 = packet1->addTag<L3AddressReq>();
                        addressReq1->setDestAddress(L3Address(broadcast_addr));
                        addressReq1->setSrcAddress(L3Address(source_a));
                        packet1->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
                        packet1->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet1->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        auto packet2 = new Packet("Request");
                        auto addressReq2 = packet2->addTag<L3AddressReq>();
                        addressReq2->setDestAddress(L3Address(broadcast_addr));
                        addressReq2->setSrcAddress(L3Address(source_b));
                        packet2->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[1]->getInterfaceId());
                        packet2->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                        packet2->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                        ////////////// sent to wlan0 ////////////
                        recHello1->setNextAddress(source_a);
                        // ATTACCO (solo test): non incrementando il conteggio dei salti, i nodi
                        // a valle credono che il mittente sia adiacente. hopdistance e' un campo
                        // in chiaro non coperto dalla firma, quindi la manomissione e' invisibile
                        // al livello crittografico.
                        if (!attackHopDistance)
                            numHops++;
                        recHello1->setHopdistance(numHops);
                        recHello1->setSrcAddress(src);
                        recHello1->setDstAddress(dst);
                        recHello1->setSequencenumber(msgsequencenumber);
                        recHello1->appendHopAddresses(source_a);
                        double waitTime = intuniform(1, 100);
                        waitTime = waitTime / 10000;
                        EV_DETAIL << "Forwarding Req " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("REQ", B(recHello1->getChunkLength()).get());
                        packet1->insertAtBack(recHello1);
                        packet1->setKind(REQ_PACKET); // Set the packet type
                        sendDelayed(packet1, waitTime, "ipOut");
                        total_manet_packets++;
                        total_req_packets++;

                        ////////////// sent to wlan1 ////////////
                        recHello2->setNextAddress(source_a);
                        recHello2->setHopdistance(numHops);
                        recHello2->setSrcAddress(src);
                        recHello2->setDstAddress(dst);
                        recHello2->setSequencenumber(msgsequencenumber);
                        recHello2->appendHopAddresses(source_a);
                        double waitTime2 = intuniform(1, 100);
                        waitTime2 = waitTime2 / 10000;
                        EV_DETAIL << "Forwarding Req " << endl;
                        // inoltro: il messaggio viene ritrasmesso, quindi occupa di nuovo il canale
                        contaTrafficoControllo("REQ", B(recHello2->getChunkLength()).get());
                        packet2->insertAtBack(recHello2);
                        packet2->setKind(REQ_PACKET); // Set the packet type
                        sendDelayed(packet2, waitTime2, "ipOut");
                        total_manet_packets++;
                        total_req_packets++;

                        packet1 = nullptr;
                        packet2 = nullptr;
                    }

                    auto fant_message_1 = makeShared<FantM2>();
                    fant_message_1->setChunkLength(b(128));
                    fant_message_1->setSrcAddress(source);
                    fant_message_1->setDstAddress(broadcast_addr);
                    sequencenumber += 1;
                    fant_message_1->setSequencenumber(sequencenumber);
                    fant_message_1->setNextAddress(source);
                    fant_message_1->setHopdistance(1);
                    fant_message_1->appendHopAddresses(source);

                    // firma Ed25519 del FANT prima dell'invio
                    signFant(fant_message_1);
                    auto packet_1 = new Packet("Fant", fant_message_1);
                    auto addressReq_1 = packet_1->addTag<L3AddressReq>();
                    packet_1->setKind(FANT_PACKET);
                    addressReq_1->setDestAddress(L3Address(broadcast_addr));
                    addressReq_1->setSrcAddress(L3Address(source_a));

                    packet_1->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
                    packet_1->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                    packet_1->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                    double waitTime_1 = 2;
                    sendDelayed(packet_1, waitTime_1, "ipOut");


                    auto fant_message_2 = makeShared<FantM2>();
                    fant_message_2->setChunkLength(b(128));
                    fant_message_2->setSrcAddress(source);
                    fant_message_2->setDstAddress(broadcast_addr);
                    sequencenumber += 1;
                    fant_message_2->setSequencenumber(sequencenumber);
                    fant_message_2->setNextAddress(source);
                    fant_message_2->setHopdistance(1);
                    fant_message_2->appendHopAddresses(source);

                    // firma Ed25519 del FANT prima dell'invio
                    signFant(fant_message_2);
                    auto packet_2 = new Packet("Fant", fant_message_2);
                    auto addressReq_2 = packet_2->addTag<L3AddressReq>();
                    packet_2->setKind(FANT_PACKET);
                    addressReq_2->setDestAddress(L3Address(broadcast_addr));
                    addressReq_2->setSrcAddress(L3Address(source_a));

                    packet_2->addTag<InterfaceReq>()->setInterfaceId(wirelessInterfaces[0]->getInterfaceId());
                    packet_2->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                    packet_2->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                    double waitTime_2 = 2;
                    sendDelayed(packet_2, waitTime_2, "ipOut");

                    total_manet_packets++;
                    total_req_packets++;

                    fant_message_1 = nullptr;
                    packet_1 = nullptr;
                    fant_message_2 = nullptr;
                    packet_2 = nullptr;
                    fhp = nullptr;
                    fhp = nullptr;
                }

            }
            else {
            // Unknown or unexpected packet type, handle accordingly
            delete msg;
            return;
            }
        }
    }
}

void Ant2::updatePheromoneValues()
{
    double residualEnergy;
    double charge_status = readChargePercent(residualEnergy);
    EV_DETAIL << "Energy level is: " << charge_status << "%" << endl;

    // legacyEnergy: con le correzioni sull'energia questo blocco non si usa
    // piu' (avviso e ricarica sono gestiti da manageCharging()).
    if (legacyEnergy && charge_status <= 15.0 && allowed_send_request == true) {
        allowed_accept_request = false;
        scenSos(charge_status);   // diario dello scenario

        // MODIFICATO per sicurezza: cifratura + firma centralizzate in buildSecureReq().
        Ipv4Address source = (interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress());
        sequencenumber += 1;
        Coord selfPosition = mobility->getCurrentPosition();
        node_position = selfPosition;
        auto packet = buildSecureReq(source, sequencenumber, source, node_position, false);
        auto addressReq = packet->addTag<L3AddressReq>();
        addressReq->setDestAddress(L3Address(broadcast_addr));
        addressReq->setSrcAddress(L3Address(source));

        packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
        packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
        packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

        // broadcast the fant to other nodes
        send(packet, "ipOut");
        total_manet_packets++;
        packet = nullptr;

        allowed_send_request = false;
    }

    if (legacyEnergy && charge_status <= 15.0) {
        return;
    }

    if (legacyEnergy && charge_status <= 10.0) {
        moveUav_charge();
        EV << "Energy is depleted, not sending Hello message" << endl;
        if (event -> isScheduled()) {
            cancelEvent(event);
        }
        if (pheromoneUpdateTimer -> isScheduled()) {
            cancelEvent(pheromoneUpdateTimer);
        }
        if (throughputUpdateTimer -> isScheduled()) {
            cancelEvent(throughputUpdateTimer);
        }
        return;
    }

    double p = 0.2; // Pheromone decay rate

    for (auto &entry : routingTable) {
        entry.pheromone = (1 - p) * entry.pheromone; // Update the pheromone value
        entry.pheromoneSat = (1 - p) * entry.pheromoneSat;
        EV_INFO << "Updated pheromone for Destination: " << entry.destinationAddress
                << ", Next Hop: " << entry.nextHop
                << ", New Pheromone: " << entry.pheromone << "\n";
    }

    EV_DETAIL << "====== Node status ======" << endl;

    for (const auto& entry : statusTable) {
        EV_INFO << "Host: " << entry.destinationAddress
                  << ", Energy: " << entry.energy
                  << ", Throughput: " << entry.throughput
                  << ", Distance: " << entry.distance
                  << ", Hops: " << entry.hops << "\n";
    }

    // Remove entries with pheromone value less than "x.xxx"

    EV_DETAIL << "=RAMY" << endl;
    for (const auto& entry : routingTable) {
        EV_INFO << "Host: " << entry.destinationAddress
                  << ", Destination: " << entry.nextHop
                  << ", Pheromone: " << entry.pheromone << "\n";
    }

    //removeLowPheromoneEntries();
    computeBestNextHops();

    for (const auto& entry : routingTable) {
        EV_INFO << "Destination: " << entry.destinationAddress
                << ", Next Hop: " << entry.nextHop
                << ", Pheromone: " << entry.pheromone << "\n";
    }
}

void Ant2::removeLowPheromoneEntries() {
    EV_INFO << "=UP" << endl;

    for (auto &entry : routingTable) {
        if (entry.pheromone < 1) { //10
            Ipv4Address destAddress(entry.destinationAddress.c_str());

            // Vector to store matching routes to delete
            std::vector<Ipv4Route*> routesToDelete;

            // Iterate over the routing table to find all routes to the destination
            for (int i = 0; i < rt->getNumRoutes(); ++i) {
                Ipv4Route* route_delete = rt->getRoute(i);
                if (route_delete && route_delete->getDestination() == destAddress) {
                    routesToDelete.push_back(route_delete);
                }
            }

            // Delete all matching routes
            for (Ipv4Route* route : routesToDelete) {
                rt->deleteRoute(route);
                EV_INFO  << "Deleted route to destination: " << destAddress << "\n";
            }

        }
    }

    routingTable.erase(
        std::remove_if(
            routingTable.begin(),
            routingTable.end(),
            [](const RoutingTableEntry& entry) {
                return entry.pheromone < 10; // Condition to remove entry
            }
        ),
        routingTable.end()
    );
}

// Function to compute the best next hop for each destination
void Ant2::computeBestNextHops() {
    std::map<std::string, std::vector<RoutingTableEntry>> groupedEntries;
    std::map<std::string, std::string> bestNextHops;
    double a = 1.0; // alpha
    double b = 1.0; // beta
    double heuristic = 1.0;

    // Group entries by destination address
    for (const auto& entry : routingTable) {
        groupedEntries[entry.destinationAddress].push_back(entry);
    }

    // Determine the best next hop for each destination address
    for (const auto& group : groupedEntries) {
        const std::string& destination = group.first;
        // CubeSat come riserva: per il core conta il feromone "di terra" se c'e'
        const std::vector<RoutingTableEntry> entries = vociPerScelta(destination, group.second);

        double sumProbabilities = 0;
        for (const auto& entry : entries) {
              // Example heuristic value, modify as needed
            double probability = std::pow(entry.pheromone, a) * std::pow(heuristic, b);
            sumProbabilities += probability;
            }

        double maxProbability = -1.0;
        std::string bestNextHop;

        // Compute probabilities and determine the best next hop
        for (const auto& entry : entries) {
            // P2-P3: un vicino escluso dopo un invio fallito non puo' essere scelto
            if (linkFeedback && vicinoEscluso(entry.nextHop))
                continue;
            // CORREZIONE (bug preesistente): se sumProbabilities e' 0 - cioe' se
            // tutti i feromoni verso questa destinazione si sono azzerati - la
            // divisione produce NaN. In C++ ogni confronto con NaN e' falso,
            // quindi bestNextHop resterebbe una stringa vuota e piu' avanti
            // Ipv4Address("") interromperebbe la simulazione con
            // "Invalid Ipv4 address string ''".
            // Con sumProbabilities a zero i feromoni non danno alcuna
            // informazione: si ripiega sul confronto diretto fra i valori,
            // che equivale a scegliere il next hop col feromone piu' alto.
            double probability = (sumProbabilities > 0)
                ? (std::pow(entry.pheromone, a) * std::pow(heuristic, b)) / sumProbabilities
                : entry.pheromone;

            // Find the maximum probability
            if (probability > maxProbability) {
                maxProbability = probability;
                bestNextHop = entry.nextHop;
            }
        }

        // Ulteriore rete di sicurezza: se per qualunque ragione non e' stato
        // selezionato alcun next hop (lista vuota, valori non finiti), si salta
        // questa destinazione invece di inserire una stringa vuota.
        // P3 (seconda versione): se tutti i vicini verso questa destinazione sono
        // esclusi si usa comunque il migliore di loro. Toglierne la rotta
        // farebbe scartare TUTTI i pacchetti (NO_ROUTE_FOUND) anche quando il
        // collegamento perde solo una parte dei frame.
        if (bestNextHop.empty() && linkFeedback && linkBanKeepLast) {
            double massimo = -1;
            for (const auto& entry : entries)
                if (entry.pheromone > massimo) {
                    massimo = entry.pheromone;
                    bestNextHop = entry.nextHop;
                }
        }
        if (bestNextHop.empty()) {
            EV_WARN << "Ant2: nessun next hop valido per la destinazione "
                    << destination << ", voce ignorata" << endl;
            // P2-P3: se tutti i vicini verso questa destinazione sono esclusi,
            // la vecchia rotta IP va tolta: altrimenti i pacchetti continuano a
            // finire verso un vicino che non risponde.
            if (linkFeedback)
                rimuoviRottePer(Ipv4Address(destination.c_str()));
            continue;
        }

        // Store the best next hop for this destination
        bestNextHops[destination] = bestNextHop;
    }

    for (const auto& entry : bestNextHops) {
        const std::string& destination = entry.first;
        const std::string& nextHop = entry.second;

        // Convert destination string to Ipv4Address
        Ipv4Address destAddress(destination.c_str());

        //////////////////////////////

        // Vector to store matching routes to delete
        std::vector<Ipv4Route*> routesToDelete;

        // Iterate over the routing table to find all routes to the destination
        for (int i = 0; i < rt->getNumRoutes(); ++i) {
            Ipv4Route* route_delete = rt->getRoute(i);
            if (route_delete && route_delete->getDestination() == destAddress) {
                routesToDelete.push_back(route_delete);
            }
        }

        // Delete all matching routes
        for (Ipv4Route* route : routesToDelete) {
            rt->deleteRoute(route);
            EV_INFO  << "Deleted route to destination: " << destAddress << "\n";
        }

        //////////////////////////////


        // Check if destination is on the routing table
        Ipv4Route* _existingRoute = rt->findBestMatchingRoute(destAddress);
        AntIpv4Route* existing_Route = dynamic_cast<AntIpv4Route*>(_existingRoute);

        if (existing_Route) {

            // Vector to store matching routes to delete
            std::vector<Ipv4Route*> routesToDelete;

            // Iterate over the routing table to find all routes to the destination
            for (int i = 0; i < rt->getNumRoutes(); ++i) {
                Ipv4Route* route_delete = rt->getRoute(i);
                if (route_delete && route_delete->getDestination() == destAddress) {
                    routesToDelete.push_back(route_delete);
                }
            }


            // Delete all matching routes
            for (Ipv4Route* route : routesToDelete) {
                rt->deleteRoute(route);
                std::cout << "Deleted route to destination: " << destination << "\n";
            }

            Ipv4Address netmask = Ipv4Address::ALLONES_ADDRESS;
            AntIpv4Route *route = new AntIpv4Route();
            route->setDestination(Ipv4Address(destination.c_str()));
            route->setNetmask(netmask);
            route->setGateway(Ipv4Address(nextHop.c_str()));
            route->setInterface(interfacciaVerso(nextHop));   // P1
            route->setMetric(int(1));
            route->setExpiryTime(simTime() + routeLifetime);
            rt->addRoute(route);

            EV_INFO << "Updated routing entry for destination: " << destination
                    << ", Best Next Hop: " << nextHop
                    << ", Expiry Time: " << route->getExpiryTime() << "\n";

        } else {

            Ipv4Address netmask = Ipv4Address::ALLONES_ADDRESS;
            AntIpv4Route *route = new AntIpv4Route();
            route->setDestination(Ipv4Address(destination.c_str()));
            route->setNetmask(netmask);
            route->setGateway(Ipv4Address(nextHop.c_str()));
            route->setInterface(interfacciaVerso(nextHop));   // P1
            route->setMetric(int(1));
            route->setExpiryTime(simTime() + routeLifetime);

            ////////////////////////////////////////////

            // Add the new route to the routing table
            rt->addRoute(route);
            EV_INFO << "Inserted new routing entry for destination: " << destination
                    << ", Best Next Hop: " << nextHop
                    << ", Expiry Time: " << route->getExpiryTime() << "\n";
        }

    }

}

void Ant2::updateThroughput()
{
    // added to get data rate

    auto *liProcessor = dynamic_cast<inet::queueing::PacketProcessorBase *>(li);
    if (liProcessor) {
        // Access the protected member using a public method
        b processedTotalLength = liProcessor->getProcessedTotalLength();
        double total_bits = processedTotalLength.get();
        new_data_amount = total_bits;
    }

    if (old_data_amount == 0){
        //EV_DETAIL << "Ignoring run" << endl;
    }
    else {
        new_time = simTime();
        double time_diff = (new_time - old_time).dbl();
        double amount_data = new_data_amount - old_data_amount;
        double data_rate = amount_data / time_diff;
        data_rate = data_rate / 1000000;
        node_throughput = data_rate;
    }

    old_data_amount = new_data_amount;
    old_time = simTime();

    // Correzioni sull'energia: timbro di misura, cioe' l'istante in cui si
    // leggono posizione ed energia. Viaggia nel BANT (parte cifrata e firmata).
    node_measure_time = simTime();
    updateCoordenates();
    updateEnergy();
    if (trafficEnergyLogEnabled) {
        double residualJ = energyManagement->getEstimatedEnergyCapacity().get();
        trafficEnergyRecord(residualJ);
    }

    EV_DETAIL << "=========== INFO GENERAL =========" << endl;
    EV_DETAIL << "Current coordinates: " << node_position << endl;
    EV_DETAIL << "Current throughput: " << node_throughput << "Mbps" << endl;
    EV_DETAIL << "Current energy: " << node_energy << "%" << endl;
    double th = max_band*0.85;
    // Stessa soglia che usa il controllo 2 della regola 5 sulla banda massima:
    // leggerla dal parametro impedisce che le due divergano.
    double ene = helpRequestEnergyThreshold;
    // Correzioni sull'energia: disponibilita' e permesso di chiedere aiuto
    // PRIMA di questa misura, da ripristinare al ritorno dalla ricarica.
    bool acceptPrima = allowed_accept_request;
    bool sendPrima = allowed_send_request;
    bool inRicarica = !legacyEnergy && chargingLogic.inRicarica();
    if (!inRicarica && (node_throughput >= th || node_energy < ene)) {
        if (allowed_send_request == true) {
            sendRecruiting();
            allowed_send_request = false;
        }
    }

    if (legacyEnergy) {
        // comportamento originale: spostamento alla stazione, senza ricarica
        if (node_energy <= 15.0) {
            moveUav_charge();
        }
    }
    else {
        // correzioni sull'energia: avviso, stazione, ricarica e ritorno
        manageCharging(acceptPrima, sendPrima);
    }
    // added to test (delete)
    if (condition > 5) {
        if (allowed_send_request == true) {
            sendRecruiting();
        }
    }
    //condition ++;

    ////// energy vector saving //////
    emit(arrivalSignal, static_cast<long>(node_energy));
    emit(arrivalSignal1, static_cast<long>(total_manet_packets));
    emit(arrivalSignal2, static_cast<long>(total_req_packets));
    emit(arrivalSignal3, static_cast<long>(int(600)));

}

void Ant2::sendRecruiting()
{
    EV_DETAIL << "=========== Trying to send request for help =========" << endl;
    if (allowed_send_request == true) {
        EV_DETAIL << "=========== Sending request for help =========" << endl;

        if (x2ppp_address != Ipv4Address::UNSPECIFIED_ADDRESS){
            // creating fant message
            //Ipv4Address source1 = x2ppp_address;
            Ipv4Address source = (interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress());

            std::unordered_map<std::string, double> results;

            // weighted formula metric
            //
            // I quattro pesi valgono 0,25 come nella formula del paper: il
            // quarto era rimasto a 1,25, quindi il termine della banda contava
            // cinque volte gli altri tre e il punteggio superava 1 (un drone
            // onesto arrivava a 1,16). Con tutti i pesi a 0,25 e i quattro
            // termini normalizzati in [0,1] il punteggio sta in [0,1] e vale 1
            // solo nel caso ideale.
            double c1 = 0.25;
            double c2 = 0.25;
            double c3 = 0.25;
            double c4 = 0.25;



            for (const auto& entry : statusTable) {

                // Extract parameters for calculation
                bool allowed_accept_request_n = entry.allowed_accept_request;
                // Metrica di trust: se la punizione e' accesa, un drone su cui
                // questo nodo ha osservato almeno una violazione certa non entra
                // fra i candidati. Spenta di default, perche' un falso positivo
                // costerebbe prestazioni alla rete e non un avviso nel registro.
                if (trustPunishEnabled && allowed_accept_request_n
                    && violazioniCerte(Ipv4Address(entry.destinationAddress.c_str()).getInt()) > 0) {
                    reclutamentiNegati++;
                    EV_INFO << "Ant2/trust: " << entry.destinationAddress
                            << " escluso dai candidati, violazioni certe osservate" << endl;
                    continue;
                }
                if (allowed_accept_request_n == true) {
                    double E = entry.energy;
                    double T = entry.throughput;
                    double D = entry.distance;
                    int H = entry.hops;
                    double M_T = entry.max_throughput;
                    //int ID = entry.cluster_id;

                    // Normalize values
                    //
                    // Ogni termine viene riportato in [0,1]. Senza questo i
                    // pesi a 0,25 non bastano a tenere il punteggio sotto 1,
                    // perche' due termini sfondano da soli: quello del tempo
                    // ogni volta che T_eff scende sotto T_min, cioe' per
                    // qualunque drone a meno di 170 m con energia sopra il 70%,
                    // e quello della banda perche' M_T/M_T_C non ha limite
                    // superiore. Il limite serve anche contro le bugie: i valori
                    // arrivano dai BANT, quindi li dichiara il drone osservato, e
                    // un drone che dichiarasse 2 Mbps o il 150% di batteria
                    // otterrebbe altrimenti piu' del massimo previsto.
                    double M_T_C =  1; // 1Mbps is the maximum thrughput of all cluster
                    double energy_c = limita01(E / 100);
                    double th_c = limita01((1-(T/M_T))*(M_T/M_T_C));
                    double T_eff;

                    if (E>70) {
                        T_eff = D/17;
                    }
                    else if (E>40) {
                        T_eff = D/10;
                    }
                    else {
                        T_eff = D/3;
                    }

                    double T_max = 3500; // seconds
                    double T_min = 10 ; // seconds

                    if (T_eff < T_max) {
                        // Calculate the result using the given formula
                        // 1/H e' una divisione fra interi, quindi vale 1 per H=1
                        // e esattamente 0 per H>=2: il termine degli hop e' di
                        // fatto binario invece che proporzionale. E' un difetto
                        // che viene dal codice originale e che lascio come sta,
                        // perche' correggerlo cambierebbe le scelte di
                        // reclutamento del protocollo e non solo l'intervallo del
                        // punteggio. Il limite in [0,1] non lo altera.
                        // Divisione reale o intera nel termine degli hop. La
                        // formula del paper e' c1/H, cioe' un decadimento
                        // continuo col numero di hop; nel codice era scritta
                        // 1 / H con H intero, quindi valeva 1 per un hop e
                        // esattamente 0 da due in su, rendendo il termine
                        // binario e indistinguibili tutti i candidati oltre il
                        // primo salto. Correggerla ha anche un effetto sulla
                        // sicurezza: chi dichiara 1 hop invece di 2 guadagnava
                        // l'intero peso del termine, mentre con la divisione
                        // reale ne guadagna la metà. Il parametro permette di
                        // confrontare i due comportamenti.
                        const double hop_c = scoreHopReal ? limita01(1.0 / (double)H)
                                                          : limita01(1 / H);
                        const double tempo_c = limita01((T_max - T_eff) / (T_max - T_min));
                        double result = (c1 * hop_c) + (c2 * energy_c) + (c3 * tempo_c) + (c4 * th_c);
                        // Formula concordata con i relatori:
                        //   c1*Trust + c2*E/Emax + c3*(Tmax-Teff)/(Tmax-Tmin)
                        // La fiducia e' un termine sommato (non piu' un fattore):
                        // vale 1 se la metrica di fiducia e' spenta.
                        if (newRecruitFormula) {
                            const double f = fiduciaDiAddr(Ipv4Address(entry.destinationAddress.c_str()));
                            if (trustEnabled)
                                scenFiducia[entry.destinationAddress] = f;
                            result = recruitC1 * f + recruitC2 * energy_c + recruitC3 * tempo_c;
                        }
                        // Metrica di fiducia: il punteggio viene moltiplicato
                        // per la fiducia che QUESTO nodo ha nel candidato. Con
                        // i quattro termini in [0,1], i pesi a 0,25 e la fiducia
                        // in (0,1], il punteggio resta in [0,1].
                        //
                        // Moltiplicare invece di sottrarre ha un vantaggio: la
                        // punizione e' proporzionale a quanto il candidato
                        // valeva, quindi un drone mediocre e disonesto non
                        // scende sotto zero.
                        //
                        // Quanto allo zero, dipende dalla formula scelta con
                        // trustUpdate. Con quella moltiplicativa la fiducia si
                        // avvicina a zero senza raggiungerlo, quindi un candidato
                        // conserva sempre un punteggio minuscolo ma positivo e non
                        // viene mai escluso del tutto. Con quella additiva la
                        // fiducia PUO' valere zero esatto, e allora il punteggio
                        // del candidato e' zero: resta nella lista ma finisce
                        // ultimo, e viene scelto solo se e' l'unico rimasto,
                        // perche' il confronto piu' sotto parte da -1. La rete
                        // quindi non si blocca in nessuno dei due casi, ma con
                        // la formula additiva un drone azzerato e' escluso di
                        // fatto per tutto il resto della simulazione, e se lo
                        // zero e' assorbente lo e' in modo definitivo.
                        if (trustEnabled && !newRecruitFormula) {
                            const double f = fiduciaDiAddr(Ipv4Address(entry.destinationAddress.c_str()));
                            scenFiducia[entry.destinationAddress] = f;
                            result *= f;
                        }
                        results[entry.destinationAddress] = result;
                        EV_INFO << "sssss " << entry.destinationAddress << " : " << result << endl;
                    }

                }

            }

            // diario dello scenario: copia (in sola lettura) dei candidati con il punteggio
            std::vector<std::pair<std::string, double>> scenCandidati(results.begin(), results.end());

            if (results.empty()) {
                EV_INFO << "No candidates to recruit" << endl;
                scenAiuto(scenCandidati, "", 0.0);   // diario dello scenario
            } else {
                EV_INFO << "Find candidate to recruit" << endl;
                std::string bestAddress;
                double maxResult = -1;
                EV_INFO << "====== AVAILABLE ======" << endl;

                for (const auto& [address, result] : results) {
                    EV_INFO << "sss " << address << " : " << result << endl;
                    if (result > maxResult) {
                        maxResult = result;
                        bestAddress = address;
                    }
                }

                // Registra l'esito della selezione: serve a misurare se un nodo
                // viene scelto in modo sproporzionato rispetto agli altri, che e'
                // il sintomo osservabile degli attacchi sul contenuto.
                recruiting_totali++;
                scenAiuto(scenCandidati, bestAddress, maxResult);   // diario dello scenario
                securityEventLog() << simTime() << "  " << getFullPath()
                                   << "  RECRUITING  vincitore " << bestAddress
                                   << "  punteggio " << maxResult
                                   << "  su " << results.size() << " candidati\n";

                int a, b, c, d;
                char dot; // to discard the dot separator
                std::istringstream stream(bestAddress);
                stream >> a >> dot >> b >> dot >> c >> dot >> d;
                Ipv4Address bestAddr(a, b, c, d);

                sequencenumber += 1;

                if (mobility == nullptr){
                    Coord selfPosition = Coord(100000,1000,1000);
                    node_position = selfPosition;
                }
                else {
                    Coord selfPosition = mobility->getCurrentPosition();
                    node_position = selfPosition;
                }

                // MODIFICATO per sicurezza: cifratura + firma centralizzate in
                // buildSecureReq(). 'false' per allowed_accept_request: stesso
                // comportamento del codice originale, che qui non lo impostava
                // mai esplicitamente (restava al valore di default).
                auto packet = buildSecureReq(bestAddr, sequencenumber, source, node_position, false);
                auto addressReq = packet->addTag<L3AddressReq>();
                addressReq->setDestAddress(L3Address(broadcast_addr));
                addressReq->setSrcAddress(source);

                packet->addTag<InterfaceReq>()->setInterfaceId(interface80211ptr->getInterfaceId());
                packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
                packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);

                // broadcast the fant to other nodes
                send(packet, "ipOut");
                total_manet_packets++;

                packet = nullptr;

                allowed_send_request = false;
            }

        }
        else
            scenAiutoNonPossibile();   // diario dello scenario


    }
}

//void Ant2::moveUav(std::string coordenates)
void Ant2::moveUav()

{
    // Correzioni sull'energia: se, tra l'accettazione del reclutamento e lo
    // scadere del timer di 1 s, il drone e' andato a ricaricarsi, lo
    // spostamento verso chi ha chiesto aiuto viene annullato (il drone resta
    // alla stazione, non disponibile).
    if (!legacyEnergy && chargingLogic.inRicarica()) {
        EV_INFO << "Ant2/energia: spostamento di reclutamento annullato, drone in ricarica" << endl;
        return;
    }
    // Snapshot per cluster: il drone reclutato passa al cluster di chi ha
    // chiesto aiuto (da ora lo dichiara nei BANT e lo traccia quella GCS).
    if (pendingRecruitCluster > 0 && pendingRecruitCluster != cluster_id) {
        EV_INFO << "Ant2/snapshot: reclutato, cluster " << cluster_id << " -> " << pendingRecruitCluster << endl;
        cluster_id = pendingRecruitCluster;
    }
    pendingRecruitCluster = -1;
    //EV_DETAIL << "Moving UAV to request" << endl;
    //EV_DETAIL << "Moving UAV to position" << coordenates << endl;
    double x, y, z;
    char ignore;
    std::stringstream coordStream(coordenates_to_be_recruited);
    coordStream >> ignore >> x >> ignore >> y >> ignore >> z >> ignore;
    Coord newPosition(x, y, z);

    // Gli stessi parametri li usa il controllo sulla posizione (regola 2), cosi'
    // spostamento e verifica restano coerenti: la destinazione cade dentro una
    // sfera di raggio recruitRadius centrata in (px + offset, py + offset, quota).
    double radius = recruitRadius;
    double angle = static_cast<double>(rand())/ RAND_MAX*2*M_PI;
    double randomRadius = static_cast<double>(rand())/ RAND_MAX*radius;
    // attackWrongRecruitMove: l'attaccante si sposta nella direzione opposta,
    // a una distanza plausibile da chi ha chiesto aiuto ma fuori dalla sfera
    // prevista. Serve a provare la regola 2.
    double segno = attackWrongRecruitMove ? -1.0 : 1.0;
    double xx = segno*recruitOffset + newPosition.x + randomRadius*cos(angle);
    double yy = segno*recruitOffset + newPosition.y + randomRadius*sin(angle);
    double zz = recruitAltitude;

    Coord newPosition1(xx, yy, zz);

/*    Coord newPosition1;  // Declare newPosition1
    if (name == 5) {
        newPosition1 = Coord(300, 250, 50);
    }
    else if (name == 6) {
        newPosition1 = Coord(300, 750, 50);
    }
    else if (name == 7) {
        newPosition1 = Coord(150, 500, 50);
    }
    else if (name == 8) {
        newPosition1 = Coord(450, 500, 50);
    }
    else if (name == 9) {
        newPosition1 = Coord(300, 350, 50);
    }
    else if (name == 10) {
        newPosition1 = Coord(300, 650, 50);
    }
    else if (name == 11) {
        newPosition1 = Coord(300, 450, 50);
    }
    else if (name == 12) {
        newPosition1 = Coord(300, 550, 50);
    }
    else if (name == 13) {
        newPosition1 = Coord(50, 500, 50);
    }
    else if (name == 14) {
        newPosition1 = Coord(550, 500, 50);
    }
    else if (name == 15) {
        newPosition1 = Coord(250, 500, 50);
    }
    else if (name == 16) {
        newPosition1 = Coord(350, 500, 50);
    }
    else if (name == 17) {
        newPosition1 = Coord(100, 300, 50);
    }
    else if (name == 18) {
        newPosition1 = Coord(500, 700, 50);
    }
    else if (name == 19) {
        newPosition1 = Coord(100, 700, 50);
    }
    else if (name == 20) {
        newPosition1 = Coord(500, 300, 50);
    }*/

    scenSpostamento(node_position, newPosition1);   // diario dello scenario
    mobility->setPosition(newPosition1);  // Manually set position
    dopoSpostamentoProprio();   // P2
    allowed_accept_request = false;
    allowed_send_request = true;
}

void Ant2::moveUav_charge()
{
    EV_DETAIL << "Moving UAV to charge" << endl;
    scenRicarica();   // diario dello scenario
    Coord newPosition1 = Coord(1000, 1000, 50);
    mobility->setPosition(newPosition1);  // Manually set position
    dopoSpostamentoProprio();   // P2
    allowed_accept_request = false;
}


void Ant2::updateCoordenates()
{
    if (mobility == nullptr){
        Coord selfPosition = Coord(100000,1000,1000);
        node_position = selfPosition;
    }
    else {
        Coord selfPosition = mobility->getCurrentPosition();
        node_position = selfPosition;
    }
    //Coord selfPosition = mobility->getCurrentPosition();
    //EV_DETAIL << "Current coordenates: " << selfPosition << endl;
    //node_position = selfPosition;

}

double Ant2::calculateEuclideanDistance(const Coord& coord1, const Coord& coord2) {
    // Compute the difference between the coordinates
    double dx = coord2.x - coord1.x;
    double dy = coord2.y - coord1.y;
    double dz = coord2.z - coord1.z;

    // Calculate the Euclidean distance
    double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    return distance;
}

// ============================================================================
// Aggiunto per il livello di sicurezza (AEAD configurabile + Ed25519).
//
// Le due funzioni sotto centralizzano TUTTA la logica crittografica per i
// messaggi BANT, cosi' non va ripetuta nei vari punti di Ant2.cc che oggi
// creano o ricevono un BantM2. Lo stesso schema (payload cifrato + AAD in
// chiaro + firma su AAD||ciphertext||tag) va replicato in modo identico
// per FANT (solo firma, non c'e' nulla di sensibile da cifrare) e per REQ
// (cifrando coordenates + allowed_accept_request).
// ============================================================================

Packet *Ant2::buildSecureBant(Ipv4Address dstAddress, Ipv4Address gateway,
                               unsigned int seq, Ipv4Address source)
{
    // 1) Payload in chiaro: qui vanno TUTTI i dati che nella versione originale
    //    erano campi separati del messaggio (throughput, energy, coordinate,
    //    hops, max_throughput, cluster_id, allowed_accept_request).
    std::vector<uint8_t> plaintext;
    auto append = [&plaintext](const void *data, size_t len) {
        const uint8_t *p = reinterpret_cast<const uint8_t *>(data);
        plaintext.insert(plaintext.end(), p, p + len);
    };
    // NOTA: "hops" non viene incluso qui: e' concettualmente lo stesso dato di
    // hopdistance (il numero di salti attraversati), che deve poter essere
    // aggiornato ad ogni hop e quindi resta un campo in chiaro del pacchetto,
    // non puo' stare dentro un payload sigillato dalla firma del mittente originale.

    // Valori realmente dichiarati. Un nodo onesto trasmette il proprio stato;
    // un attaccante con attackFalseMetrics attivo dichiara invece valori
    // artificiosamente favorevoli, per massimizzare il punteggio che gli altri
    // nodi gli assegneranno in sendRecruiting().
    //
    // Si osservi che il payload resta cifrato e firmato in modo ineccepibile:
    // il livello crittografico non ha alcun modo di accorgersi che il
    // CONTENUTO e' falso. E' esattamente il limite che la metrica di trust
    // deve colmare.
    double dich_throughput = node_throughput;
    double dich_energy     = node_energy;
    double dich_max_band   = max_band;
    bool   dich_allowed    = allowed_accept_request;

    if (attackFalseAvailability)
        dich_allowed = true;   // si dichiara sempre disponibile, anche se reclutato

    // attackStart permette di far cominciare la menzogna a simulazione avviata,
    // cosi' chi controlla ha prima visto i valori veri: serve a provare i
    // controlli che confrontano una dichiarazione con quelle precedenti.
    if (attackFalseMetrics && simTime().dbl() >= attackStart) {
        dich_throughput = 0.0;                  // "sono completamente scarico"
        dich_energy     = 100.0;                // "ho la batteria piena"
        dich_max_band   = max_band * 2.0;       // "ho il doppio della banda"
        dich_allowed    = true;                 // "sono sempre disponibile"
    }

    append(&dich_throughput, sizeof(double));
    append(&dich_energy, sizeof(double));
    Coord posDich = posizioneDichiarata();
    append(&posDich.x, sizeof(double));
    append(&posDich.y, sizeof(double));
    append(&posDich.z, sizeof(double));
    append(&dich_max_band, sizeof(double));
    append(&cluster_id, sizeof(int));
    uint8_t allowedByte = dich_allowed ? 1 : 0;
    append(&allowedByte, sizeof(uint8_t));
    // Correzioni sull'energia: timbro di misura (istante in cui sono stati
    // letti energia e posizione), 8 byte. Con legacyEnergy il BANT resta
    // identico a quello originale, senza timbro.
    if (!legacyEnergy) {
        double timbro = node_measure_time.dbl();
        append(&timbro, sizeof(double));
    }

    // 2) AAD (Associated Data): i campi di routing restano in chiaro (servono
    //    ad ogni hop per l'inoltro) ma sono comunque autenticati dal tag/firma:
    //    nessuno puo' alterarli senza far fallire la verifica.
    std::vector<uint8_t> aad;
    auto appendAad = [&aad](const void *data, size_t len) {
        const uint8_t *p = reinterpret_cast<const uint8_t *>(data);
        aad.insert(aad.end(), p, p + len);
    };
    uint32_t srcInt = source.getInt();
    uint32_t dstInt = dstAddress.getInt();
    appendAad(&srcInt, sizeof(uint32_t));
    appendAad(&dstInt, sizeof(uint32_t));
    appendAad(&seq, sizeof(uint32_t));

    // 3) Nonce derivato: mai trasmesso, unico per (nodo, sequencenumber, tipo messaggio).
    uint8_t nonce[Ant2Crypto::NONCE_LEN];
    // dstInt (il nodo che aveva creato il FANT) entra nel nonce: senza di lui
    // due BANT che rispondono a FANT di nodi diversi con lo stesso numero di
    // sequenza userebbero lo stesso nonce. E' un campo gia' in chiaro nel
    // messaggio e gia' autenticato, quindi non costa byte (vedi Ant2Crypto.cc).
    crypto.deriveNonce(srcInt, dstInt, seq, Ant2Crypto::MSG_BANT, nonce);

    // 4) Cifratura + tag di autenticita'/integrita' (AEAD configurato).
    std::vector<uint8_t> ciphertext;
    // Il buffer e' dimensionato sul caso peggiore (16 B); se ne usano
    // crypto.tagLen() byte: 16 per tutti gli AEAD tranne TinyJAMBU-128 (8).
    uint8_t tag[Ant2Crypto::MAX_TAG_LEN];
    uint8_t signature[Ant2Crypto::SIG_LEN];

    if (securityEnabled) {
        if (!crypto.encrypt(plaintext, aad, nonce, ciphertext, tag))
            throw cRuntimeError("Ant2: cifratura del BANT fallita");

        // 5) Firma Ed25519 su AAD||ciphertext||tag: lega il tutto all'identita' del mittente.
        std::vector<uint8_t> toSign = aad;
        toSign.insert(toSign.end(), ciphertext.begin(), ciphertext.end());
        toSign.insert(toSign.end(), tag, tag + crypto.tagLen());
        crypto.sign(toSign, signature);
    }
    else {
        // BASELINE: il payload viaggia IN CHIARO nello stesso campo, senza tag
        // ne' firma. I dati arrivano comunque a destinazione (il ricevente li
        // legge senza decifrare), ma il messaggio torna alle dimensioni originali.
        ciphertext = plaintext;
        memset(tag, 0, Ant2Crypto::MAX_TAG_LEN);
        memset(signature, 0, Ant2Crypto::SIG_LEN);
    }

    // 6) Popolamento del messaggio OMNeT: solo campi di routing in chiaro + blob cifrati.
    auto bant_message = makeShared<BantM2>();
    // Con la sicurezza attiva la lunghezza dichiarata include tag e firma; nel
    // baseline resta quella originale del protocollo (128 bit).
    if (securityEnabled)
        bant_message->setChunkLength(B(20 + ciphertext.size() + crypto.tagLen() + Ant2Crypto::SIG_LEN));
    else
        bant_message->setChunkLength(b(128));
    bant_message->setSrcAddress(source);
    bant_message->setDstAddress(dstAddress);
    bant_message->setNextAddress(source);
    bant_message->setGateway(gateway);
    bant_message->setSequencenumber(seq);
    bant_message->setHopdistance(1);

    bant_message->setCiphertextArraySize(ciphertext.size());
    for (size_t i = 0; i < ciphertext.size(); i++)
        bant_message->setCiphertext(i, ciphertext[i]);
    bant_message->setAuthTagArraySize(crypto.tagLen());
    for (int i = 0; i < crypto.tagLen(); i++)
        bant_message->setAuthTag(i, tag[i]);
    for (int i = 0; i < Ant2Crypto::SIG_LEN; i++)
        bant_message->setSignature(i, signature[i]);

    contaTrafficoControllo("BANT", B(bant_message->getChunkLength()).get());

    auto bant_packet = new Packet("Bant", bant_message);
    bant_packet->setKind(BANT_PACKET);
    return bant_packet;
}

bool Ant2::verifyAndDecryptBant(const Ptr<const BantM2>& recHello,
                                 double& energyOut, double& throughputOut,
                                 Coord& positionOut,
                                 double& maxThroughputOut, int& clusterIdOut,
                                 bool& allowedAcceptOut, double& measureTimeOut)
{
    // Lunghezza del payload in chiaro: 6 double + int + byte di disponibilita',
    // piu' il timbro di misura (8 byte) se le correzioni sull'energia sono attive.
    const size_t bantPlainLen = 6 * sizeof(double) + sizeof(int) + sizeof(uint8_t)
                                + (legacyEnergy ? 0 : sizeof(double));
    measureTimeOut = -1;
    uint32_t srcInt = recHello->getSrcAddress().getInt();
    uint32_t dstInt = recHello->getDstAddress().getInt();
    unsigned int seq = recHello->getSequencenumber();

    // BASELINE: senza sicurezza il payload viaggia in chiaro nello stesso campo.
    // Si salta ogni controllo e lo si legge direttamente.
    if (!securityEnabled) {
        std::vector<uint8_t> pt(recHello->getCiphertextArraySize());
        for (size_t i = 0; i < pt.size(); i++)
            pt[i] = recHello->getCiphertext(i);
        if (pt.size() != bantPlainLen)
            return false;
        size_t off = 0;
        auto rd = [&pt, &off]() { double v; memcpy(&v, pt.data() + off, sizeof(double)); off += sizeof(double); return v; };
        throughputOut = rd();
        energyOut = rd();
        double x0 = rd(), y0 = rd(), z0 = rd();
        positionOut = Coord(x0, y0, z0);
        maxThroughputOut = rd();
        memcpy(&clusterIdOut, pt.data() + off, sizeof(int));
        off += sizeof(int);
        allowedAcceptOut = pt[off] != 0;
        off += sizeof(uint8_t);
        if (!legacyEnergy)
            measureTimeOut = rd();
        return true;
    }

    // 1) Il mittente deve essere un nodo noto della flotta (nel fleet roster).
    //    Questo e' il primo controllo, prima di qualunque altra elaborazione:
    //    un mittente sconosciuto viene scartato subito, senza sprecare tempo
    //    a verificare firme che comunque non potrebbero mai risultare valide.
    if (!crypto.isKnownNode(srcInt)) {
        sec_bant_fail++;
        sec_fail_unknown++;
        logScarto("BANT", recHello->getSrcAddress(), "identita' sconosciuta: non e' nel registro della flotta", sec_bant_fail);
        EV_WARN << "Ant2/security: BANT scartato, mittente non presente nel fleet roster: "
                << recHello->getSrcAddress() << endl;
        return false;
    }

    // 2) Ricostruzione dell'AAD e del messaggio su cui verificare la firma.
    std::vector<uint8_t> aad;
    auto appendAad = [&aad](const void *data, size_t len) {
        const uint8_t *p = reinterpret_cast<const uint8_t *>(data);
        aad.insert(aad.end(), p, p + len);
    };
    appendAad(&srcInt, sizeof(uint32_t));
    appendAad(&dstInt, sizeof(uint32_t));
    appendAad(&seq, sizeof(uint32_t));

    std::vector<uint8_t> ciphertext(recHello->getCiphertextArraySize());
    for (size_t i = 0; i < ciphertext.size(); i++)
        ciphertext[i] = recHello->getCiphertext(i);

    // Il tag deve avere esattamente la lunghezza prevista dall'AEAD configurato
    // (16 B, oppure 8 B con TinyJAMBU-128). Il controllo viene PRIMA di leggerlo:
    // un array piu' corto farebbe leggere fuori dai limiti. Con una rete
    // configurata in modo coerente non scatta mai; scatterebbe solo con un
    // messaggio malformato o con nodi configurati con AEAD diversi.
    if (recHello->getAuthTagArraySize() != static_cast<size_t>(crypto.tagLen())) {
        sec_bant_fail++;
        sec_fail_aead++;
        logScarto("BANT", recHello->getSrcAddress(), "tag AEAD di lunghezza inattesa", sec_bant_fail);
        EV_WARN << "Ant2/security: BANT scartato, tag di " << recHello->getAuthTagArraySize()
                << " byte invece di " << crypto.tagLen() << endl;
        return false;
    }
    uint8_t tag[Ant2Crypto::MAX_TAG_LEN];
    for (int i = 0; i < crypto.tagLen(); i++)
        tag[i] = recHello->getAuthTag(i);

    uint8_t signature[Ant2Crypto::SIG_LEN];
    for (int i = 0; i < Ant2Crypto::SIG_LEN; i++)
        signature[i] = recHello->getSignature(i);

    std::vector<uint8_t> toVerify = aad;
    toVerify.insert(toVerify.end(), ciphertext.begin(), ciphertext.end());
    toVerify.insert(toVerify.end(), tag, tag + crypto.tagLen());

    // 3) Verifica della firma: solo chi possiede la chiave privata di srcAddress
    //    puo' averla prodotta. Fatta PRIMA di decifrare e PRIMA di toccare
    //    qualunque tabella (routingTable/statusTable) o di inoltrare il pacchetto.
    if (!crypto.verify(toVerify, signature, srcInt)) {
        sec_bant_fail++;
        sec_fail_signature++;
        logScarto("BANT", recHello->getSrcAddress(), "firma Ed25519 non valida: chi ha inviato non possiede la chiave privata dichiarata", sec_bant_fail);
        EV_WARN << "Ant2/security: BANT scartato, firma non valida da "
                << recHello->getSrcAddress() << endl;
        return false;
    }

    // 4) Decifratura + verifica del tag di integrita' AEAD.
    uint8_t nonce[Ant2Crypto::NONCE_LEN];
    // dstInt (il nodo che aveva creato il FANT) entra nel nonce: senza di lui
    // due BANT che rispondono a FANT di nodi diversi con lo stesso numero di
    // sequenza userebbero lo stesso nonce. E' un campo gia' in chiaro nel
    // messaggio e gia' autenticato, quindi non costa byte (vedi Ant2Crypto.cc).
    crypto.deriveNonce(srcInt, dstInt, seq, Ant2Crypto::MSG_BANT, nonce);

    std::vector<uint8_t> plaintext;
    if (!crypto.decrypt(ciphertext, tag, aad, nonce, plaintext)) {
        sec_bant_fail++;
        sec_fail_aead++;
        logScarto("BANT", recHello->getSrcAddress(), "tag Ascon errato: il payload cifrato e' stato manomesso", sec_bant_fail);
        EV_WARN << "Ant2/security: BANT scartato, tag AEAD non valido da "
                << recHello->getSrcAddress() << endl;
        return false;
    }

    const size_t expectedLen = bantPlainLen;
    if (plaintext.size() != expectedLen) {
        sec_bant_fail++;
        sec_fail_aead++;
        logScarto("BANT", recHello->getSrcAddress(), "payload decifrato malformato", sec_bant_fail);
        EV_WARN << "Ant2/security: BANT scartato, payload decifrato di lunghezza inattesa" << endl;
        return false;
    }

    // 5) Spacchettamento nei valori di output, nello stesso ordine usato in buildSecureBant().
    size_t offset = 0;
    auto readDouble = [&plaintext, &offset]() {
        double v;
        memcpy(&v, plaintext.data() + offset, sizeof(double));
        offset += sizeof(double);
        return v;
    };
    throughputOut = readDouble();
    energyOut = readDouble();
    double x = readDouble(), y = readDouble(), z = readDouble();
    positionOut = Coord(x, y, z);
    maxThroughputOut = readDouble();
    memcpy(&clusterIdOut, plaintext.data() + offset, sizeof(int));
    offset += sizeof(int);
    allowedAcceptOut = plaintext[offset] != 0;
    offset += sizeof(uint8_t);
    if (!legacyEnergy)
        measureTimeOut = readDouble();

    // Aggiunto: stampa di successo, cosi' nel log si vede chiaramente sia cosa
    // viene scartato (EV_WARN sopra) sia cosa passa la verifica correttamente.
    sec_bant_ok++;
    logAccettato("BANT", recHello->getSrcAddress(), sec_bant_ok);
    EV_INFO << "Ant2/security: BANT OK da " << recHello->getSrcAddress()
            << " (seq=" << seq << ", energia=" << energyOut
            << ", throughput=" << throughputOut << ")" << endl;

    return true;
}

// Stesso schema usato per il BANT (vedi sopra), applicato al REQ: qui i dati
// sensibili sono le coordinate (la posizione del drone in difficolta', da non
// esporre in chiaro via radio) e allowed_accept_request.
Packet *Ant2::buildSecureReq(Ipv4Address dstAddress, unsigned int seq, Ipv4Address source,
                              const Coord& coordToSend, bool allowedAccept)
{
    std::vector<uint8_t> plaintext;
    auto append = [&plaintext](const void *data, size_t len) {
        const uint8_t *p = reinterpret_cast<const uint8_t *>(data);
        plaintext.insert(plaintext.end(), p, p + len);
    };
    append(&coordToSend.x, sizeof(double));
    append(&coordToSend.y, sizeof(double));
    append(&coordToSend.z, sizeof(double));
    uint8_t allowedByte = allowedAccept ? 1 : 0;
    append(&allowedByte, sizeof(uint8_t));
    // Snapshot per cluster: chi chiede aiuto dichiara anche il proprio cluster,
    // cosi' il drone reclutato puo' passare a quel cluster (4 byte in piu').
    // Con legacyEnergy il REQ resta identico a quello originale.
    if (!legacyEnergy) {
        int32_t cl = cluster_id;
        append(&cl, sizeof(int32_t));
    }

    std::vector<uint8_t> aad;
    auto appendAad = [&aad](const void *data, size_t len) {
        const uint8_t *p = reinterpret_cast<const uint8_t *>(data);
        aad.insert(aad.end(), p, p + len);
    };
    uint32_t srcInt = source.getInt();
    uint32_t dstInt = dstAddress.getInt();
    appendAad(&srcInt, sizeof(uint32_t));
    appendAad(&dstInt, sizeof(uint32_t));
    appendAad(&seq, sizeof(uint32_t));

    uint8_t nonce[Ant2Crypto::NONCE_LEN];
    crypto.deriveNonce(srcInt, dstInt, seq, Ant2Crypto::MSG_REQ, nonce);

    std::vector<uint8_t> ciphertext;
    // Il buffer e' dimensionato sul caso peggiore (16 B); se ne usano
    // crypto.tagLen() byte: 16 per tutti gli AEAD tranne TinyJAMBU-128 (8).
    uint8_t tag[Ant2Crypto::MAX_TAG_LEN];
    uint8_t signature[Ant2Crypto::SIG_LEN];

    if (securityEnabled) {
        if (!crypto.encrypt(plaintext, aad, nonce, ciphertext, tag))
            throw cRuntimeError("Ant2: cifratura del REQ fallita");

        std::vector<uint8_t> toSign = aad;
        toSign.insert(toSign.end(), ciphertext.begin(), ciphertext.end());
        toSign.insert(toSign.end(), tag, tag + crypto.tagLen());
        crypto.sign(toSign, signature);
    }
    else {
        // BASELINE: payload in chiaro, nessun tag, nessuna firma.
        ciphertext = plaintext;
        memset(tag, 0, Ant2Crypto::MAX_TAG_LEN);
        memset(signature, 0, Ant2Crypto::SIG_LEN);
    }

    auto req_message = makeShared<ReqM2>();
    if (securityEnabled)
        req_message->setChunkLength(B(16 + ciphertext.size() + crypto.tagLen() + Ant2Crypto::SIG_LEN));
    else
        req_message->setChunkLength(b(128));
    req_message->setSrcAddress(source);
    req_message->setDstAddress(dstAddress);
    req_message->setSequencenumber(seq);
    req_message->setNextAddress(source);
    req_message->setHopdistance(1);
    req_message->appendHopAddresses(source);

    req_message->setCiphertextArraySize(ciphertext.size());
    for (size_t i = 0; i < ciphertext.size(); i++)
        req_message->setCiphertext(i, ciphertext[i]);
    req_message->setAuthTagArraySize(crypto.tagLen());
    for (int i = 0; i < crypto.tagLen(); i++)
        req_message->setAuthTag(i, tag[i]);
    for (int i = 0; i < Ant2Crypto::SIG_LEN; i++)
        req_message->setSignature(i, signature[i]);

    contaTrafficoControllo("REQ", B(req_message->getChunkLength()).get());

    auto req_packet = new Packet("Request", req_message);
    req_packet->setKind(REQ_PACKET);
    return req_packet;
}

bool Ant2::verifyAndDecryptReq(const Ptr<const ReqM2>& recHello,
                                Coord& coordOut, bool& allowedAcceptOut, int *clusterOut)
{
    uint32_t srcInt = recHello->getSrcAddress().getInt();
    uint32_t dstInt = recHello->getDstAddress().getInt();
    unsigned int seq = recHello->getSequencenumber();

    // BASELINE: payload in chiaro, nessun controllo.
    if (!securityEnabled) {
        std::vector<uint8_t> pt(recHello->getCiphertextArraySize());
        for (size_t i = 0; i < pt.size(); i++)
            pt[i] = recHello->getCiphertext(i);
        if (pt.size() != 3 * sizeof(double) + sizeof(uint8_t) + (legacyEnergy ? 0 : sizeof(int32_t)))
            return false;
        double x0, y0, z0;
        memcpy(&x0, pt.data(), sizeof(double));
        memcpy(&y0, pt.data() + sizeof(double), sizeof(double));
        memcpy(&z0, pt.data() + 2 * sizeof(double), sizeof(double));
        coordOut = Coord(x0, y0, z0);
        allowedAcceptOut = pt[3 * sizeof(double)] != 0;
        if (clusterOut != nullptr && !legacyEnergy) {
            int32_t cl;
            memcpy(&cl, pt.data() + 3 * sizeof(double) + 1, sizeof(int32_t));
            *clusterOut = cl;
        }
        return true;
    }

    if (!crypto.isKnownNode(srcInt)) {
        sec_req_fail++;
        sec_fail_unknown++;
        logScarto("REQ", recHello->getSrcAddress(), "identita' sconosciuta: non e' nel registro della flotta", sec_req_fail);
        EV_WARN << "Ant2/security: REQ scartato, mittente non presente nel fleet roster: "
                << recHello->getSrcAddress() << endl;
        return false;
    }

    std::vector<uint8_t> aad;
    auto appendAad = [&aad](const void *data, size_t len) {
        const uint8_t *p = reinterpret_cast<const uint8_t *>(data);
        aad.insert(aad.end(), p, p + len);
    };
    appendAad(&srcInt, sizeof(uint32_t));
    appendAad(&dstInt, sizeof(uint32_t));
    appendAad(&seq, sizeof(uint32_t));

    std::vector<uint8_t> ciphertext(recHello->getCiphertextArraySize());
    for (size_t i = 0; i < ciphertext.size(); i++)
        ciphertext[i] = recHello->getCiphertext(i);

    // Il tag deve avere esattamente la lunghezza prevista dall'AEAD configurato
    // (16 B, oppure 8 B con TinyJAMBU-128). Il controllo viene PRIMA di leggerlo:
    // un array piu' corto farebbe leggere fuori dai limiti. Con una rete
    // configurata in modo coerente non scatta mai; scatterebbe solo con un
    // messaggio malformato o con nodi configurati con AEAD diversi.
    if (recHello->getAuthTagArraySize() != static_cast<size_t>(crypto.tagLen())) {
        sec_req_fail++;
        sec_fail_aead++;
        logScarto("REQ", recHello->getSrcAddress(), "tag AEAD di lunghezza inattesa", sec_req_fail);
        EV_WARN << "Ant2/security: REQ scartato, tag di " << recHello->getAuthTagArraySize()
                << " byte invece di " << crypto.tagLen() << endl;
        return false;
    }
    uint8_t tag[Ant2Crypto::MAX_TAG_LEN];
    for (int i = 0; i < crypto.tagLen(); i++)
        tag[i] = recHello->getAuthTag(i);

    uint8_t signature[Ant2Crypto::SIG_LEN];
    for (int i = 0; i < Ant2Crypto::SIG_LEN; i++)
        signature[i] = recHello->getSignature(i);

    std::vector<uint8_t> toVerify = aad;
    toVerify.insert(toVerify.end(), ciphertext.begin(), ciphertext.end());
    toVerify.insert(toVerify.end(), tag, tag + crypto.tagLen());

    if (!crypto.verify(toVerify, signature, srcInt)) {
        sec_req_fail++;
        sec_fail_signature++;
        logScarto("REQ", recHello->getSrcAddress(), "firma Ed25519 non valida: chi ha inviato non possiede la chiave privata dichiarata", sec_req_fail);
        EV_WARN << "Ant2/security: REQ scartato, firma non valida da "
                << recHello->getSrcAddress() << endl;
        return false;
    }

    uint8_t nonce[Ant2Crypto::NONCE_LEN];
    crypto.deriveNonce(srcInt, dstInt, seq, Ant2Crypto::MSG_REQ, nonce);

    std::vector<uint8_t> plaintext;
    if (!crypto.decrypt(ciphertext, tag, aad, nonce, plaintext)) {
        sec_req_fail++;
        sec_fail_aead++;
        logScarto("REQ", recHello->getSrcAddress(), "tag Ascon errato: il payload cifrato e' stato manomesso", sec_req_fail);
        EV_WARN << "Ant2/security: REQ scartato, tag AEAD non valido da "
                << recHello->getSrcAddress() << endl;
        return false;
    }

    const size_t expectedLen = 3 * sizeof(double) + sizeof(uint8_t) + (legacyEnergy ? 0 : sizeof(int32_t));
    if (plaintext.size() != expectedLen) {
        sec_req_fail++;
        sec_fail_aead++;
        logScarto("REQ", recHello->getSrcAddress(), "payload decifrato malformato", sec_req_fail);
        EV_WARN << "Ant2/security: REQ scartato, payload decifrato di lunghezza inattesa" << endl;
        return false;
    }

    double x, y, z;
    memcpy(&x, plaintext.data(), sizeof(double));
    memcpy(&y, plaintext.data() + sizeof(double), sizeof(double));
    memcpy(&z, plaintext.data() + 2 * sizeof(double), sizeof(double));
    coordOut = Coord(x, y, z);
    allowedAcceptOut = plaintext[3 * sizeof(double)] != 0;
    if (clusterOut != nullptr && !legacyEnergy) {
        int32_t cl;
        memcpy(&cl, plaintext.data() + 3 * sizeof(double) + 1, sizeof(int32_t));
        *clusterOut = cl;
    }

    sec_req_ok++;
    logAccettato("REQ", recHello->getSrcAddress(), sec_req_ok);
    EV_INFO << "Ant2/security: REQ OK da " << recHello->getSrcAddress()
            << " (seq=" << seq << ", coordinate=" << coordOut << ")" << endl;

    return true;
}


// Stream condiviso verso il file di dettaglio degli eventi di sicurezza.
// TUTTI gli eventi (accettazioni e scarti, di ogni nodo) finiscono qui, senza
// limiti: il file e' pensato per essere analizzato con grep/contatori a fine run.
// La console riceve invece solo l'essenziale, per non essere intasata
// (il buffer dell'IDE tronca gli output lunghi, perdendo le righe iniziali).
// Compone un nome di file legato alla run corrente, per evitare che
// esecuzioni successive si sovrascrivano. Usa il numero di run assegnato da
// OMNeT++, che identifica univocamente la combinazione di parametri iterati
// e di ripetizione.
// Crea una cartella e, se serve, tutte quelle intermedie ("mkdir -p").
// Non usa <filesystem> per non dipendere dallo standard C++ con cui e'
// compilato INET; mkdir() basta e funziona su Linux e su Windows/MinGW.
static void creaCartella(const std::string& percorso)
{
    if (percorso.empty())
        return;
    for (size_t i = 1; i <= percorso.size(); i++) {
        if (i == percorso.size() || percorso[i] == '/') {
            std::string parziale = percorso.substr(0, i);
            if (parziale.empty() || parziale == ".")
                continue;
#ifdef _WIN32
            ::mkdir(parziale.c_str());
#else
            ::mkdir(parziale.c_str(), 0755);
#endif
            // Se esiste gia' mkdir fallisce con EEXIST: e' il caso normale,
            // non e' un errore e non va segnalato.
        }
    }
}

std::string Ant2::nomeFileRun(const char *base, const char *estensione)
{
    // I file di riepilogo del livello di sicurezza vengono scritti nella stessa
    // cartella dei risultati di OMNeT++ (result-dir), non nella cartella da cui
    // si lancia la simulazione. Cosi' una campagna da decine di run non
    // riempie samples/sim_1, e i .txt stanno accanto ai .sca a cui si
    // riferiscono. "resultdir" e' una variabile predefinita di OMNeT++.
    std::string cartella;
    const char *rd = getEnvir()->getConfigEx()->getVariable("resultdir");
    if (rd != nullptr && *rd != '\0') {
        cartella = rd;
        if (cartella.back() != '/')
            cartella += '/';
        creaCartella(cartella);
    }
    // Se result-dir non e' definito, si ricade sul comportamento precedente
    // (cartella corrente): il file viene comunque prodotto.

    std::ostringstream nome;
    nome << cartella << base;
    if (!secTagFile.empty())
        nome << "_" << secTagFile;
    nome << "_r" << getEnvir()->getConfigEx()->getActiveRunNumber() << estensione;
    return nome.str();
}

std::ofstream& Ant2::securityEventLog()
{
    // Il file va riaperto quando cambia la run: OMNeT++ puo' eseguire piu' run
    // nello stesso processo, e una variabile static verrebbe inizializzata una
    // volta sola, facendo confluire tutte le esecuzioni nello stesso file.
    static std::ofstream log;
    static int runAperta = -1;
    int runCorrente = getEnvir()->getConfigEx()->getActiveRunNumber();

    if (runAperta != runCorrente) {
        if (log.is_open())
            log.close();
        log.open(nomeFileRun("ant2_security_events", ".log"), std::ios::trunc);
        runAperta = runCorrente;
        log << "# Log dettagliato degli eventi del livello di sicurezza Ant2\n";
        log << "# Configurazione: " << descrizioneSicurezza() << "\n";
        log << "# formato: <tempo_simulato> <nodo> <ESITO> <tipo_messaggio> <mittente> [motivo]\n";
        log << "# tipi: FANT=scoperta rotta, BANT=risposta con stato, REQ=richiesta recruiting\n";
        log << "#\n";
        log << "# Esempi di analisi a fine run:\n";
        log << "#   grep -c OK ant2_security_events.log            -> pacchetti accettati\n";
        log << "#   grep SCARTO ant2_security_events.log           -> tutti i rifiuti, con motivo\n";
        log << "#   grep SCARTO ant2_security_events.log | grep 10.0.0.248   -> rifiuti di un dato mittente\n";
        log << "#\n";
    }
    return log;
}

// Un pacchetto rifiutato dal livello di sicurezza: indica CHI ha rifiutato,
// CHE COSA, DA CHI proveniva e soprattutto PERCHE'.
void Ant2::logScarto(const char *tipo, Ipv4Address mittente, const char *motivo, long n)
{
    securityEventLog() << simTime() << "  " << getFullPath()
                       << "  SCARTO  " << tipo << "  da " << mittente
                       << "  motivo: " << motivo << "\n";

    // Su console solo i primi casi (e poi di rado), a meno che non sia stata
    // richiesta esplicitamente la modalita' verbosa.
    if (consoleVerbose || n <= 3)
        std::cout << "[SEC][SCARTO] " << getFullPath() << " ha RIFIUTATO un " << tipo
                  << " da " << mittente << " -> " << motivo
                  << "  (scarto n." << n << ")" << std::endl;
}

// Un pacchetto accettato: firma verificata ed eventuale payload decifrato.
void Ant2::logAccettato(const char *tipo, Ipv4Address mittente, long n)
{
    securityEventLog() << simTime() << "  " << getFullPath()
                       << "  OK      " << tipo << "  da " << mittente << "\n";

    if (consoleVerbose || n <= 2)
        std::cout << "[SEC][OK] " << getFullPath() << " ha VERIFICATO un " << tipo
                  << " da " << mittente << std::endl;
}

// --- FANT: solo autenticazione, nessuna cifratura ---
// Il FANT e' un messaggio di scoperta rotta: non contiene dati sensibili
// (energia, posizione, ecc. viaggiano nel BANT). Serve pero' impedire che un
// nodo non autorizzato ne inietti di falsi per inquinare le tabelle di routing:
// per questo lo firmiamo con Ed25519.

static std::vector<uint8_t> buildFantSignedData(uint32_t srcInt, uint32_t dstInt, unsigned int seq)
{
    std::vector<uint8_t> data;
    auto append = [&data](const void *p, size_t len) {
        const uint8_t *b = reinterpret_cast<const uint8_t *>(p);
        data.insert(data.end(), b, b + len);
    };
    append(&srcInt, sizeof(uint32_t));
    append(&dstInt, sizeof(uint32_t));
    append(&seq, sizeof(unsigned int));
    return data;
}

void Ant2::signFant(const Ptr<FantM2>& fant)
{
    if (!securityEnabled) {
        // baseline: nessuna firma, il messaggio resta alle dimensioni originali.
        // Il traffico va comunque contabilizzato, per poterlo confrontare.
        contaTrafficoControllo("FANT", B(fant->getChunkLength()).get());
        return;
    }

    // La firma aggiunge 64 byte al messaggio: la chunkLength dichiarata deve
    // rifletterlo, altrimenti la simulazione sottostima il tempo di occupazione
    // del canale e le misure di overhead risultano falsate.
    fant->setChunkLength(fant->getChunkLength() + B(Ant2Crypto::SIG_LEN));
    contaTrafficoControllo("FANT", B(fant->getChunkLength()).get());

    auto data = buildFantSignedData(fant->getSrcAddress().getInt(),
                                     fant->getDstAddress().getInt(),
                                     fant->getSequencenumber());
    uint8_t signature[Ant2Crypto::SIG_LEN];
    crypto.sign(data, signature);
    for (int i = 0; i < Ant2Crypto::SIG_LEN; i++)
        fant->setSignature(i, signature[i]);
}

bool Ant2::verifyFant(const Ptr<const FantM2>& fant)
{
    if (!securityEnabled)
        return true;   // baseline: nessuna verifica, ogni pacchetto viene accettato

    uint32_t srcInt = fant->getSrcAddress().getInt();

    if (!crypto.isKnownNode(srcInt)) {
        sec_fant_fail++;
        sec_fail_unknown++;
        logScarto("FANT", fant->getSrcAddress(),
                  "identita' sconosciuta: non e' nel registro della flotta", sec_fant_fail);
        EV_WARN << "Ant2/security: FANT scartato, mittente non nel fleet roster: "
                << fant->getSrcAddress() << endl;
        return false;
    }

    auto data = buildFantSignedData(srcInt, fant->getDstAddress().getInt(),
                                     fant->getSequencenumber());
    uint8_t signature[Ant2Crypto::SIG_LEN];
    for (int i = 0; i < Ant2Crypto::SIG_LEN; i++)
        signature[i] = fant->getSignature(i);

    if (!crypto.verify(data, signature, srcInt)) {
        sec_fant_fail++;
        sec_fail_signature++;
        logScarto("FANT", fant->getSrcAddress(),
                  "firma Ed25519 non valida: chi ha inviato non possiede la chiave privata dichiarata",
                  sec_fant_fail);
        EV_WARN << "Ant2/security: FANT scartato, firma non valida da "
                << fant->getSrcAddress() << endl;
        return false;
    }

    sec_fant_ok++;
    logAccettato("FANT", fant->getSrcAddress(), sec_fant_ok);
    EV_INFO << "Ant2/security: FANT OK da " << fant->getSrcAddress() << endl;
    return true;
}

// Registra un messaggio di controllo immesso sul canale (originato o inoltrato).
void Ant2::contaTrafficoControllo(const char *tipo, int byte)
{
    // La dimensione reale dei messaggi serve anche al calo minimo dell'energia
    // (regola 1): da essa si ricava la durata in aria. Viene presa da qui
    // invece di essere scritta nel file di configurazione, cosi' resta corretta
    // anche se un messaggio cambia dimensione.
    if (byte > 0) {
        if (strcmp(tipo, "FANT") == 0)      fantFrameBytes = byte;
        else if (strcmp(tipo, "BANT") == 0) bantFrameBytes = byte;
    }
    if (strcmp(tipo, "FANT") == 0)      { ctrl_fant_pkt++; ctrl_fant_byte += byte; }
    else if (strcmp(tipo, "BANT") == 0) { ctrl_bant_pkt++; ctrl_bant_byte += byte; }
    else if (strcmp(tipo, "REQ") == 0)  { ctrl_req_pkt++;  ctrl_req_byte  += byte; }
    else if (strcmp(tipo, "TRACE") == 0) { ctrl_trace_pkt++; ctrl_trace_byte += byte; }
    // Il bollettino delle impronte (regola 0) viaggia nel canale del cluster:
    // va contato insieme al resto del traffico di controllo, perche' il suo
    // costo sulla congestione e' uno dei numeri da riportare in tesi.
    else if (strcmp(tipo, "DIGEST") == 0) { ctrl_trace_pkt++; ctrl_trace_byte += byte; }
}

void Ant2::updateEnergy()
{
    double residualEnergy;
    node_energy = readChargePercent(residualEnergy);

}

// ============================================================================
// Correzioni sull'energia (parametro legacyEnergy, logica in Ant2Energy.h)
// ============================================================================

double Ant2::readChargePercent(double& residualJ)
{
    residualJ = energyManagement->getEstimatedEnergyCapacity().get();
    // legacy: percentuale su nominalCapacity di Ant2, troncata all'intero
    //         (codice originale, puo' superare il 100%);
    // corretta: percentuale sulla capacita' reale della batteria, con i decimali.
    return ant2energy::chargePercent(residualJ, legacyEnergy ? nominalCapacity : batteryCapacityJ, legacyEnergy);
}

void Ant2::sendLowEnergyNotice(double chargePercent)
{
    // Avviso di batteria scarica: e' lo stesso REQ del codice originale
    // (mittente = destinatario = il drone stesso), che chi lo riceve inoltra a
    // tutta la rete segnando il drone come non disponibile. Rispetto al codice
    // originale parte da TUTTI i droni (non solo da quelli con il permesso di
    // chiedere aiuto) e una sola volta per ogni discesa sotto la soglia.
    allowed_accept_request = false;
    scenSos(chargePercent);   // diario dello scenario
    for (auto& wifi : wirelessInterfaces) {
        Ipv4Address source = wifi->getProtocolData<Ipv4InterfaceData>()->getIPAddress();
        sequencenumber += 1;
        Coord selfPosition = mobility ? mobility->getCurrentPosition() : node_position;
        auto packet = buildSecureReq(source, sequencenumber, source, selfPosition, false);
        auto addressReq = packet->addTag<L3AddressReq>();
        addressReq->setDestAddress(L3Address(broadcast_addr));
        addressReq->setSrcAddress(L3Address(source));
        packet->addTag<InterfaceReq>()->setInterfaceId(wifi->getInterfaceId());
        packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::manet);
        packet->addTag<DispatchProtocolReq>()->setProtocol(&Protocol::ipv4);
        send(packet, "ipOut");
        total_manet_packets++;
    }
}

// ============================================================================
// Regola 1 della metrica di trust: controllo sull'energia (Ant2EnergyCheck.h)
// ============================================================================

std::ofstream& Ant2::energyCheckLogFile()
{
    static std::ofstream log;
    static int runAperta = -1;
    int runCorrente = getEnvir()->getConfigEx()->getActiveRunNumber();
    if (runAperta != runCorrente) {
        if (log.is_open())
            log.close();
        log.open(nomeFileRun("ant2_energia", ".log"), std::ios::trunc);
        runAperta = runCorrente;
        log << "# Regola 1 della metrica di trust: controllo sull'energia dichiarata nei BANT\n";
        log << "# e nelle voci di traccia raccolte dalle GCS\n";
        log << "# formato: <tempo> <nodo che controlla> <drone osservato> <controllo> <ESITO> <dettaglio>\n";
        log << "# controlli: coerenza del timbro, coerenza della misura (stesso timbro, valore\n";
        log << "#            diverso), valore ammesso, andamento (salita/calo massimo),\n";
        log << "#            calo minimo (finestra W, ascolto + traffico di protocollo),\n";
        log << "#            energia iniziale (disattivato per impostazione predefinita)\n";
        log << "# Le violazioni sono sempre registrate; i controlli superati e non applicabili\n";
        log << "# solo con energyCheckLogAll = true.\n";
        log << "# Esempi:  grep VIOLATO ant2_energia*.log      grep 'adh\\[7\\]' ant2_energia*.log\n";
        log << "#\n";
    }
    return log;
}

void Ant2::resolveEnergyObserved(const Ipv4Address& src, EnergyObserved& o)
{
    // I parametri del drone osservato (capacita' della batteria, potenze della
    // radio, potenza del caricatore) sono caratteristiche della flotta, uguali
    // per tutti e note a priori; nella simulazione si leggono dai parametri
    // del nodo che ha quell'indirizzo. L'energia iniziale e' usata solo dalla
    // GCS (piano di missione).
    o.risolto = true;
    cModule *h = L3AddressResolver().findHostWithAddress(L3Address(src));
    if (h == nullptr || strcmp(h->getName(), "adh") != 0)
        return;   // si controllano solo i droni
    o.nome = h->getFullName();
    try {
        cModule *storage = h->getSubmodule("energyStorage");
        if (storage == nullptr || !storage->hasPar("nominalCapacity"))
            return;
        o.p.capacityJ = storage->par("nominalCapacity").doubleValueInUnit("J");
        double iniJ = storage->hasPar("initialCapacity") ? storage->par("initialCapacity").doubleValueInUnit("J") : o.p.capacityJ;
        if (std::isnan(iniJ))
            iniJ = o.p.capacityJ;
        cModule *wlan = h->getSubmodule("wlan", 0);
        cModule *radio = wlan ? wlan->getSubmodule("radio") : nullptr;
        cModule *cons = radio ? radio->getSubmodule("energyConsumer") : nullptr;
        if (cons && cons->hasPar("receiverIdlePowerConsumption"))
            o.p.pMinW = cons->par("receiverIdlePowerConsumption").doubleValueInUnit("W");
        if (cons && cons->hasPar("transmitterTransmittingPowerConsumption"))
            o.p.pMaxW = cons->par("transmitterTransmittingPowerConsumption").doubleValueInUnit("W");
        if (cons && cons->hasPar("receiverReceivingPowerConsumption"))
            o.p.pRxW = cons->par("receiverReceivingPowerConsumption").doubleValueInUnit("W");
        cModule *gen = h->getSubmodule("energyGenerator");
        o.p.chargeW = (gen && gen->hasPar("chargingPower")) ? gen->par("chargingPower").doubleValueInUnit("W") : 0.0;
        // soglia di ricarica del drone osservato: serve a riconoscere una
        // ricarica avvenuta mentre chi controlla non riceveva i suoi BANT
        cModule *rt = h->getSubmodule("routing");
        o.p.chargeThresholdPct = (o.p.chargeW > 0 && rt && rt->hasPar("chargeThreshold")) ? rt->par("chargeThreshold").doubleValue() : -1;
        // intervallo fra due generazioni di FANT del drone osservato: e' una
        // regola del protocollo, uguale per tutta la flotta
        if (rt && rt->hasPar("helloInterval"))
            o.p.helloIntervalS = rt->par("helloInterval").doubleValueInUnit("s");
        o.p.tolPct = energyCheckTolerance;
        o.p.windowS = energyCheckWindow;
        o.p.maxAgeS = measureMaxInterval + maxNetworkDelay;
        o.p.initialPct = energyCheckUseInitial ? 100.0 * iniJ / o.p.capacityJ : -1;
        o.valido = o.p.capacityJ > 0;
    }
    catch (std::exception& e) {
        EV_WARN << "Ant2/energia: parametri di " << o.nome << " non leggibili: " << e.what() << endl;
        o.valido = false;
    }
}

int Ant2::knownNodeCount() const
{
    // Numero di nodi della rete noti a chi controlla: un drone lo ricava dalla
    // propria tabella di stato, una GCS dallo snapshot raccolto con le tracce.
    // Serve al calo minimo per sapere quante generazioni di FANT ogni nodo
    // deve ritrasmettere e a quante deve rispondere.
    size_t n = statusTable.size() + 1;
    if (traceNodeInfo.size() + 1 > n)
        n = traceNodeInfo.size() + 1;
    return (int)n;
}

/**
 * Vero se il messaggio e' stato messo sul canale dallo stesso nodo che lo ha
 * firmato, falso se e' stato inoltrato da un terzo o se non si riesce a
 * stabilirlo.
 *
 * Il creatore e' l'indirizzo firmato dentro il messaggio, che un attaccante non
 * puo' alterare senza invalidare la firma. Il trasmittente e' l'indirizzo di
 * livello 3 del frame ricevuto, che il protocollo non puo' falsificare perche'
 * lo scrive la radio di chi trasmette.
 *
 * Il confronto si fa sui NOMI dei nodi e non sugli indirizzi, perche' ogni nodo
 * ne possiede piu' di uno (radio del cluster, radio di dorsale, collegamento
 * X2) e un confronto fra indirizzi di interfacce diverse dello stesso nodo
 * darebbe "diverso" pur trattandosi dello stesso nodo. E' lo stesso inganno che
 * aveva prodotto migliaia di falsi positivi nella regola 6 sugli hop.
 *
 * Nel dubbio si risponde falso, cosi' il controllo sull'eta' del timbro viene
 * saltato invece di condannare su un'informazione non verificata.
 */
bool Ant2::messaggioDalCreatore(Packet *pacchetto, const Ptr<const Chunk>& contenuto) const
{
    Ipv4Address creatore;
    if (auto b = dynamicPtrCast<const BantM2>(contenuto))
        creatore = b->getSrcAddress();
    else if (auto f = dynamicPtrCast<const FantM2>(contenuto))
        creatore = f->getSrcAddress();
    else if (auto r = dynamicPtrCast<const ReqM2>(contenuto))
        creatore = r->getSrcAddress();
    else
        return false;

    Ipv4Address trasmittente;
    if (auto l3 = pacchetto->findTag<L3AddressInd>())
        trasmittente = l3->getSrcAddress().toIpv4();
    if (creatore.isUnspecified() || trasmittente.isUnspecified())
        return false;

    const std::string nomeCreatore = scenNomeDi(creatore);
    const std::string nomeTrasmittente = scenNomeDi(trasmittente);
    if (nomeCreatore.empty() || nomeTrasmittente.empty())
        return false;
    return nomeCreatore == nomeTrasmittente;
}

void Ant2::checkEnergyRule(const Ipv4Address& src, double energy, const Coord& pos, double timbro,
                           const char *fonte, double arrival, double maxAge, bool diretto)
{
    if (!energyCheckEnabled || legacyEnergy)
        return;
    // i propri messaggi non si controllano
    for (auto& wifi : wirelessInterfaces)
        if (wifi->getProtocolData<Ipv4InterfaceData>()->getIPAddress() == src)
            return;
    if (src == x2ppp_address)
        return;

    EnergyObserved& o = energyObserved[src.getInt()];
    if (!o.risolto)
        resolveEnergyObserved(src, o);
    if (!o.valido)
        return;

    // Dati che cambiano nel tempo: vanno aggiornati a ogni controllo e non
    // solo quando si risolvono i parametri del drone osservato.
    o.p.networkNodes = knownNodeCount();
    o.p.fantBytes = fantFrameBytes;
    o.p.bantBytes = bantFrameBytes;
    o.p.trafficMargin = energyMinTrafficMargin;
    o.p.maxAgeS = maxAge > 0 ? maxAge : measureMaxInterval + maxNetworkDelay;

    ant2energy::EnergySample s;
    s.t = timbro;
    s.arrival = arrival >= 0 ? arrival : simTime().dbl();
    s.pct = energy;
    s.atStation = calculateEuclideanDistance(pos, chargingStation) < 1.0;
    s.fonte = fonte;
    s.diretto = diretto;
    if (strcmp(fonte, "BANT") == 0)
        energyCheckDaBant++;
    else
        energyCheckDaTracce++;

    std::string io = getContainingNode(this)->getFullName();
    for (auto& esito : ant2energy::checkEnergy(o.st, s, o.p)) {
        if (esito.esito == ant2energy::Esito::SUPERATO) { o.superati++; energyCheckSuperati++; }
        else if (esito.esito == ant2energy::Esito::VIOLATO) { o.violati++; energyCheckViolati++; }
        else o.nonApplicabili++;
        // Metrica di fiducia: solo gli esiti concludenti, con la gravita' che la
        // regola ha calcolato (frazione del calo obbligatorio non dichiarata).
        trustNota(o.nome, ant2trust::R_ENERGIA,
                  esito.esito == ant2energy::Esito::SUPERATO || esito.esito == ant2energy::Esito::VIOLATO,
                  esito.esito == ant2energy::Esito::VIOLATO, esito.gravita);
        if (esito.esito == ant2energy::Esito::VIOLATO || energyCheckLogAll)
            energyCheckLogFile() << simTime() << "  " << io << "  " << o.nome << "  " << esito.controllo
                                 << "  " << ant2energy::esitoStr(esito.esito) << "  " << esito.dettaglio << "\n";
        if (esito.esito == ant2energy::Esito::VIOLATO)
            EV_WARN << "Ant2/energia: " << io << " rileva una violazione di " << o.nome << " (" << esito.controllo
                    << "): " << esito.dettaglio << endl;
    }
}

Coord Ant2::posizioneDichiarata(bool perBant) const
{
    // Posizione che il drone scrive nei propri messaggi. Un nodo onesto
    // dichiara quella letta dal modulo di mobilita'; con attackFakePosition
    // attivo, dal secondo attackFakePositionStart ne dichiara una falsa.
    if (!attackFakePosition || simTime().dbl() < attackFakePositionStart)
        return node_position;
    if (attackFakePositionOnlyBant && !perBant)
        return node_position;   // nelle voci di traccia dichiara quella vera
    return Coord(node_position.x + attackFakePositionOffset, node_position.y, node_position.z);
}

void Ant2::departToChargingStation()
{
    if (chargingGenerator == nullptr || mobility == nullptr)
        return;
    scenRicarica();   // diario dello scenario
    mobility->setPosition(chargingStation);
    dopoSpostamentoProprio();   // P2
    chargingGenerator->setCharging(true);
    ricaricheIniziate++;
    EV_INFO << "Ant2/energia: energia " << node_energy << "%, drone alla stazione "
            << chargingStation << ", ricarica avviata" << endl;
}

// ============================================================================
// Registrazione traffico/consumo (solo misura, parametro trafficEnergyLog)
// ============================================================================

void Ant2::trafficEnergyInit()
{
    using physicallayer::IRadio;
    for (int i = 0; i < 8; i++) {
        cModule *wlan = host->getSubmodule("wlan", i);
        if (wlan == nullptr)
            break;
        cModule *radio = wlan->getSubmodule("radio");
        if (radio == nullptr)
            continue;
        RadioTrack r;
        r.radio = radio;
        radioTracks.push_back(r);
        radio->subscribe(IRadio::transmissionStateChangedSignal, this);
        radio->subscribe(IRadio::receptionStateChangedSignal, this);
        radio->subscribe(packetReceivedFromUpperSignal, this);   // frame passato dal MAC alla radio: trasmesso
        radio->subscribe(packetSentToUpperSignal, this);         // frame ricevuto e passato al MAC
    }
}

void Ant2::trafficEnergyAccumulate(RadioTrack& r)
{
    using physicallayer::IRadio;
    double d = (simTime() - r.last).dbl();
    if (d > 0) {
        if (r.txState == IRadio::TRANSMISSION_STATE_TRANSMITTING)
            te_Ttx += d;
        if (r.rxState == IRadio::RECEPTION_STATE_RECEIVING)
            te_Trx += d;
        else if (r.rxState == IRadio::RECEPTION_STATE_BUSY)
            te_Tbusy += d;
    }
    r.last = simTime();
}

void Ant2::receiveSignal(cComponent *source, simsignal_t signalID, intval_t value, cObject *details)
{
    Enter_Method("%s", cComponent::getSignalName(signalID));
    using physicallayer::IRadio;
    for (auto& r : radioTracks) {
        if (r.radio != source)
            continue;
        trafficEnergyAccumulate(r);
        if (signalID == IRadio::transmissionStateChangedSignal)
            r.txState = (int)value;
        else if (signalID == IRadio::receptionStateChangedSignal)
            r.rxState = (int)value;
    }
}

void Ant2::receiveSignal(cComponent *source, simsignal_t signalID, cObject *obj, cObject *details)
{
    Enter_Method("%s", cComponent::getSignalName(signalID));
    auto packet = dynamic_cast<Packet *>(obj);
    if (packet == nullptr)
        return;
    // P2-P3: un frame unicast scartato perche' il MAC ha esaurito i tentativi
    // dice che il collegamento verso quel vicino, adesso, non funziona.
    if (signalID == packetDroppedSignal) {
        auto *det = dynamic_cast<PacketDropDetails *>(details);
        if (linkFeedback && det != nullptr && det->getReason() == RETRY_LIMIT_REACHED)
            segnalaGuastoCollegamento(packet);
        return;
    }
    bool nostro = false;
    for (auto& r : radioTracks)
        if (r.radio == source)
            nostro = true;
    if (!nostro)
        return;
    if (signalID == packetReceivedFromUpperSignal) {
        te_txFrames++;
        te_txBytes += packet->getByteLength();
    }
    else if (signalID == packetSentToUpperSignal) {
        te_rxFrames++;
        te_rxBytes += packet->getByteLength();
    }
}

// Registrazione del percorso dei pacchetti utente (solo misura, parametro pathLog)

bool Ant2::pathLogInteressa(const std::string& mittente) const
{
    if (pathLogSources.empty())
        return true;                       // nessun filtro: registro tutti
    for (const auto& prefisso : pathLogSources)
        if (mittente.compare(0, prefisso.size(), prefisso) == 0)
            return true;
    return false;
}

std::ofstream& Ant2::pathLogFile()
{
    static std::ofstream log;
    static int runAperta = -1;
    int runCorrente = getEnvir()->getConfigEx()->getActiveRunNumber();
    if (runAperta != runCorrente) {
        if (log.is_open())
            log.close();
        log.open(nomeFileRun("ant2_percorsi", ".log"), std::ios::trunc);
        runAperta = runCorrente;
        log << "# Percorso dei pacchetti utente (solo misura, parametro pathLog)\n";
        log << "# Una riga per ogni nodo attraversato da ogni pacchetto che non e' del protocollo.\n";
        log << "# Raggruppando le righe per treeId si ricostruisce il percorso intero del pacchetto.\n";
        log << "#   t        istante dell'attraversamento (s)\n";
        log << "#   nodo     nome del nodo che il pacchetto sta attraversando\n";
        log << "#   mitt     indirizzo IP del mittente\n";
        log << "#   dest     indirizzo IP del destinatario\n";
        log << "#   prec     salto precedente, ricavato dal MAC del frame ricevuto;\n";
        log << "#            'locale' se il pacchetto non e' arrivato via radio da un altro drone\n";
        log << "#   succ     prossimo salto letto dalla tabella IPv4 (la rotta che il feromone ha\n";
        log << "#            installato); 'diretto' se la destinazione e' sulla stessa rete,\n";
        log << "#            'nessuna_rotta' se la tabella non ha una rotta per quella destinazione\n";
        log << "#   intf     interfaccia d'uscita della rotta (wlan0 = radio della FANET, ppp = cavo)\n";
        log << "#   treeId   identificatore d'albero del pacchetto, costante attraverso gli\n";
        log << "#            incapsulamenti: e' la chiave con cui si raggruppano le righe\n";
        log << "#   byte     lunghezza del pacchetto\n";
        log << "#   nome     nome del pacchetto\n";
        log << "#   intfIn   interfaccia su cui il pacchetto e' ARRIVATO (wlan = radio,\n";
        log << "#            ppp = cavo); 'nata_qui' se il pacchetto e' nato su questo nodo\n";
        log << "#\n";
        log << "# t nodo mitt dest prec succ intf treeId byte nome intfIn\n";
    }
    return log;
}

std::ofstream& Ant2::trafficEnergyLogFile()
{
    static std::ofstream log;
    static int runAperta = -1;
    int runCorrente = getEnvir()->getConfigEx()->getActiveRunNumber();
    if (runAperta != runCorrente) {
        if (log.is_open())
            log.close();
        log.open(nomeFileRun("ant2_traffico_energia", ".log"), std::ios::trunc);
        runAperta = runCorrente;
        log << "# Registrazione traffico/consumo (solo misura, parametro trafficEnergyLog)\n";
        log << "# Una riga per ogni misura di ogni nodo, con i valori dell'intervallo dalla misura precedente:\n";
        log << "#   t        istante della misura (s)\n";
        log << "#   nodo     nome del nodo\n";
        log << "#   dt       durata dell'intervallo (s)\n";
        log << "#   energiaJ energia residua (J), letta dalla batteria di INET\n";
        log << "#   consJ    energia realmente consumata nell'intervallo (J); con staz=1 include la ricarica\n";
        log << "#   staz     1 se il caricatore era acceso nell'intervallo\n";
        log << "#   txFr txB frame e byte passati dal MAC alla radio (trasmessi, ritrasmissioni comprese)\n";
        log << "#   rxFr rxB frame e byte ricevuti dalla radio e passati al MAC (anche non rivolti al nodo)\n";
        log << "#   Ttx Trx Tbusy  tempo della radio in trasmissione, in ricezione e con canale occupato (s)\n";
        log << "#   thrDich  throughput dichiarato nel BANT (Mbps)\n";
        log << "# Le righe '# nodo' riportano capacita', potenze della radio e bitrate di ogni nodo.\n";
        log << "#\n";
        log << "# t nodo dt energiaJ consJ staz txFr txB rxFr rxB Ttx Trx Tbusy thrDich\n";
    }
    return log;
}

void Ant2::trafficEnergyRecord(double residualJ)
{
    std::ofstream& log = trafficEnergyLogFile();
    std::string nodo = host->getFullName();
    bool charging = chargingGenerator != nullptr && chargingGenerator->isCharging();
    for (auto& r : radioTracks)
        trafficEnergyAccumulate(r);   // chiude i tempi fino a questo istante
    if (te_prevT < 0) {
        // prima misura: parametri del nodo, utili all'analisi
        auto mW = [](cModule *m, const char *p) {
            return (m && m->hasPar(p)) ? m->par(p).doubleValueInUnit("W") * 1000 : -1.0;
        };
        cModule *cons = radioTracks.empty() ? nullptr : radioTracks[0].radio->getSubmodule("energyConsumer");
        cModule *wlan = host->getSubmodule("wlan", 0);
        double bitrate = (wlan && wlan->hasPar("bitrate")) ? wlan->par("bitrate").doubleValueInUnit("bps") / 1e6 : -1;
        log << "# nodo " << nodo << " capacitaJ " << batteryCapacityJ << " radio " << radioTracks.size()
            << " potenze_mW idle " << mW(cons, "receiverIdlePowerConsumption")
            << " busy " << mW(cons, "receiverBusyPowerConsumption")
            << " ricezione " << mW(cons, "receiverReceivingPowerConsumption")
            << " trasmissione " << mW(cons, "transmitterTransmittingPowerConsumption")
            << " tx_idle " << mW(cons, "transmitterIdlePowerConsumption")
            << " bitrate_Mbps " << bitrate << "\n";
    }
    else {
        char riga[512];
        snprintf(riga, sizeof(riga), "%.6f %s %.6f %.9f %.9f %d %ld %.0f %ld %.0f %.9f %.9f %.9f %.6f\n",
                 simTime().dbl(), nodo.c_str(), (simTime() - te_prevT).dbl(), residualJ, te_prevJ - residualJ,
                 (charging || te_prevCharging) ? 1 : 0, te_txFrames, te_txBytes, te_rxFrames, te_rxBytes,
                 te_Ttx, te_Trx, te_Tbusy, node_throughput);
        log << riga;
    }
    te_prevT = simTime();
    te_prevJ = residualJ;
    te_prevCharging = charging;
    te_Ttx = te_Trx = te_Tbusy = 0;
    te_txFrames = te_rxFrames = 0;
    te_txBytes = te_rxBytes = 0;
}

void Ant2::manageCharging(bool acceptBefore, bool sendBefore)
{
    // Senza generatore della stazione (GCS, satellite o ini senza
    // energyGenerator) la ricarica non e' possibile: nessuna azione.
    if (chargingGenerator == nullptr || mobility == nullptr)
        return;

    switch (chargingLogic.aggiorna(node_energy)) {
        case ant2energy::ChargingAction::INIZIA_RICARICA: {
            // 1) si memorizza lo stato da ripristinare al ritorno
            preChargePosition = mobility->getCurrentPosition();
            preChargeAccept = acceptBefore;
            preChargeSend = sendBefore;
            // 2) avviso di batteria scarica (disponibilita' a falso), inviato
            //    dalla posizione attuale del drone
            sendLowEnergyNotice(node_energy);
            // 3) spostamento alla stazione e accensione del caricatore dopo
            //    chargeDepartureDelay: nel frattempo i vicini ricevono l'avviso
            //    e lo inoltrano. Il drone e' gia' non disponibile e non chiede aiuto.
            if (chargeDepartureDelay > 0) {
                if (chargeDepartTimer->isScheduled())
                    cancelEvent(chargeDepartTimer);
                scheduleAfter(chargeDepartureDelay, chargeDepartTimer);
            }
            else
                departToChargingStation();
            break;
        }
        case ant2energy::ChargingAction::FINE_RICARICA: {
            // ricarica completata: caricatore spento, ritorno alla posizione
            // di prima e ripristino di disponibilita' e permesso di chiedere aiuto
            chargingGenerator->setCharging(false);
            mobility->setPosition(preChargePosition);
            dopoSpostamentoProprio();   // P2
            allowed_accept_request = preChargeAccept;
            allowed_send_request = preChargeSend;
            ricaricheCompletate++;
            scenFineRicarica();   // diario dello scenario
            EV_INFO << "Ant2/energia: ricarica completata (" << node_energy << "%), ritorno in "
                    << preChargePosition << endl;
            break;
        }
        case ant2energy::ChargingAction::NESSUNA:
            break;
    }
}

// Hook method to intercept packet processing at the IPv4 module
INetfilter::IHook::Result Ant2::datagramForwardHook(Packet *packet) {
    return ACCEPT;
}

INetfilter::IHook::Result Ant2::ensureRouteForDatagram(Packet *datagram)
{
    // Protezione dei pacchetti dati degli utenti: cifratura all'ingresso nella
    // FANET, verifica e decifratura all'uscita verso il core (spenta di default).
    // CubeSat solo per il reclutamento: ferma i FANT/BANT del core sul satellite.
    if (!coreViaSatellite) {
        INetfilter::IHook::Result esito = filtroSatellite(datagram);
        if (esito != INetfilter::IHook::ACCEPT)
            return esito;
    }

    if (dataProtection || dataSnoop || dataTamperProbability > 0) {
        INetfilter::IHook::Result esito = gestisciDatiUtente(datagram);
        if (esito != INetfilter::IHook::ACCEPT)
            return esito;
    }

    // P6: un pacchetto dati non torna al vicino da cui e' appena arrivato.
    if (loopAvoidance)
        evitaAnello(datagram);

    const auto& networkHeader = getNetworkProtocolHeader(datagram);
    const L3Address& destAddr = networkHeader->getDestinationAddress();
    const L3Address& sourceAddr = networkHeader->getSourceAddress();
    EV_INFO << "Finding route for source " << sourceAddr << " with destination " << destAddr << endl;
    Ipv4Address destAddr_1 = destAddr.toIpv4();
    Ipv4Address sourceAddr_1 = sourceAddr.toIpv4();
    std::string source_string = sourceAddr_1.str();
    std::string destination_string = destAddr_1.str();
    //EV_INFO << "=raaamy" << endl;
    // Get the packet name
    const char *packetName = datagram->getName();

    // Compare packet name to determine type
    if (strcmp(packetName, "Fant") == 0) {
        EV_INFO << "Handling Fant packet" << endl;
    } else if (strcmp(packetName, "Bant") == 0) {
        EV_INFO << "Handling Bant packet" << endl;
    } else if (strcmp(packetName, "Request") == 0) {
        EV_INFO << "Handling Request packet" << endl;
    } else if (strcmp(packetName, "Trace") == 0 || strcmp(packetName, "Snapshot") == 0) {
        EV_INFO << "Handling Trace/Snapshot packet" << endl;   // traceroute delle GCS: nessun feromone
    } else {
        EV_INFO << "Handling unknown packet type: " << packetName << endl;

        // Access the IPv4 module
        auto ipv4Module = host->getSubmodule("ipv4");
        if (!ipv4Module) {
            EV_ERROR << "IPv4 module not found." << endl;
            return INetfilter::IHook::ACCEPT;
        }

        // Access the ARP submodule within IPv4
        auto arpModule = ipv4Module->getSubmodule("arp"); // Adjust the name to match the actual submodule
        if (!arpModule) {
            EV_ERROR << "ARP submodule not found within IPv4 module." << endl;
            return INetfilter::IHook::ACCEPT;
        }

        // Cast to GlobalArp
        auto globalArp = check_and_cast<inet::GlobalArp*>(arpModule);

        //const MacAddress* senderMacAddress = nullptr;
        // Salto precedente: lo ricavo dall'indirizzo MAC del mittente del
        // frame appena ricevuto. Se il pacchetto non porta quell'etichetta non
        // e' arrivato via radio da un altro drone: o e' nato qui, o e' entrato
        // nella FANET da questo nodo attraverso il collegamento con la gNB.
        std::string saltoPrecedente = "locale";
        auto macAddressTag = datagram->findTag<MacAddressInd>();
        if (macAddressTag) {
            const MacAddress senderMacAddress = macAddressTag->getSrcAddress();
            EV_INFO << "Sender MAC address (previous hop): " << senderMacAddress << endl;
            inet::L3Address l3Address = globalArp->getL3AddressFor(senderMacAddress);
            EV_INFO << "Sender IP address (previous hop): " << l3Address << endl;
            Ipv4Address gw = l3Address.toIpv4();
            std::string gateway = gw.str();
            saltoPrecedente = gateway;
            // P5: con dataReversePheromone = false i dati non rinforzano piu' la
            // rotta verso la propria sorgente (direzione mai usata dal traffico).
            if (dataReversePheromone)
                handlePheromone(source_string, gateway);
        } else {
            EV_WARN << "No MAC address information available." << endl;
        }

        // Registrazione del percorso (solo misura: non cambia nulla del
        // comportamento, scrive una riga e lascia passare il pacchetto).
        if (pathLogEnabled && pathLogInteressa(source_string)) {
            // Prossimo salto: lo leggo dalla tabella IPv4 vera, che e' quella
            // che decidera' dove mandare il pacchetto subito dopo questo punto.
            // Le rotte della FANET le ha installate computeBestNextHops() dal
            // feromone, quindi questo campo dice quale scelta ha fatto il
            // feromone per questo pacchetto su questo nodo.
            std::string prossimoSalto = "nessuna_rotta";
            std::string interfaccia = "-";
            if (rt.getNullable() != nullptr) {
                Ipv4Route *rotta = rt->findBestMatchingRoute(destAddr_1);
                if (rotta != nullptr) {
                    prossimoSalto = rotta->getGateway().isUnspecified()
                                  ? std::string("diretto")
                                  : rotta->getGateway().str();
                    const char *nomeIntf = rotta->getInterfaceName();
                    if (nomeIntf != nullptr && *nomeIntf != '\0')
                        interfaccia = nomeIntf;
                }
            }
            // Interfaccia d'ingresso: su quale interfaccia il pacchetto e'
            // ARRIVATO, che e' cosa diversa da quella su cui uscira'. Serve a
            // distinguere senza ambiguita' un salto via radio da uno via cavo:
            // se un pacchetto arriva su wlan e' passato per l'aria, se arriva
            // su ppp e' passato per un collegamento fisico.
            std::string interfacciaIngresso = "nata_qui";
            if (auto tagIn = datagram->findTag<InterfaceInd>()) {
                if (ift.getNullable() != nullptr) {
                    auto nic = ift->getInterfaceById(tagIn->getInterfaceId());
                    if (nic != nullptr)
                        interfacciaIngresso = nic->getInterfaceName();
                    else
                        interfacciaIngresso = "id_" + std::to_string(tagIn->getInterfaceId());
                }
            }
            pathLogFile() << simTime() << "  " << host->getFullName()
                          << "  " << source_string << "  " << destination_string
                          << "  " << saltoPrecedente << "  " << prossimoSalto
                          << "  " << interfaccia
                          << "  " << datagram->getTreeId()
                          << "  " << datagram->getByteLength()
                          << "  " << packetName
                          << "  " << interfacciaIngresso << "\n";
        }


    }

    return ACCEPT;
}

void Ant2::handlePheromone(std::string src, std::string gw)
{

    // P5 (correzione sempre attiva): la variabile non era inizializzata e la
    // nuova voce nasceva con un residuo di memoria (es. 3.7e-62). Il valore
    // inteso e' il primo incremento, 0.1.
    double pheromoneValue = 0.1;
    /////////// routing table update /////////////
    bool entryExists = false;

    for (auto &entry : routingTable) {
        if (entry.destinationAddress == src && entry.nextHop == gw) {
            entry.pheromone += 0.1; // Update pheromone value
            EV_INFO << "Updated pheromone value for destination: " << entry.destinationAddress
                    << ", Next Hop: " << entry.nextHop
                    << ", New Pheromone: " << entry.pheromone << "\n";
            entryExists = true;
            pheromoneValue = entry.pheromone;
            break;
        }
    }

    if (!entryExists) {
        // Add the new entry to the routing table
        RoutingTableEntry newEntry = {src, gw, pheromoneValue};
        routingTable.push_back(newEntry);
        EV_INFO << "Added new entry to routing table: Destination: " << src << ", Next Hop: " << gw << ", Pheromone: " << pheromoneValue << "\n";
    }

    /////////////////////////////////////////////////////////

    ///////////////////////////////////////////////////////////////

    // Print the routing table after updating
    EV_INFO << "== Routing table:\n";
    for (const auto& entry : routingTable) {
        EV_INFO << "Destination: " << entry.destinationAddress
                << ", Next Hop: " << entry.nextHop
                << ", Pheromone: " << entry.pheromone << "\n";
    }
}
///////////////////


// ============================================================================
// Correzioni del routing dei dati utente (P1-P5)
// Documento: correzioni_routing_dati (spiega problema, causa e correzione).
// ============================================================================

// P1 - Interfaccia su cui installare la rotta verso un next hop.
// noteNeighborInterface() registra, per ogni messaggio di controllo ricevuto,
// su quale interfaccia si e' sentito il mittente. Il next hop di una voce del
// feromone e' proprio quel mittente (campo "next" del FANT/BANT, che coincide
// con l'indirizzo dell'interfaccia da cui e' partito). Sulle GCS questo porta
// le rotte imparate dal satellite su wlan[1] invece che su wlan[0].
NetworkInterface *Ant2::interfacciaVerso(const std::string& nextHop)
{
    if (!fixRouteInterface)
        return interface80211ptr;
    try {
        auto it = traceNeighborIf.find(Ipv4Address(nextHop.c_str()).getInt());
        if (it != traceNeighborIf.end()) {
            NetworkInterface *ie = ift->getInterfaceById(it->second);
            if (ie != nullptr && ie->isWireless())
                return ie;
        }
    }
    catch (std::exception& e) {
        // indirizzo non valido: si resta sull'interfaccia di sempre
    }
    return interface80211ptr;
}

// P2-P3 - Un vicino e' escluso se l'ultimo invio verso di lui e' fallito da
// meno del tempo di esclusione.
bool Ant2::vicinoEscluso(const std::string& nextHop) const
{
    auto it = statoVicini.find(nextHop);
    return it != statoVicini.end() && it->second.banditoFino > simTime();
}

// Toglie dalla tabella IP le rotte di Ant2 verso una destinazione (le rotte
// statiche del file di configurazione non vengono toccate).
void Ant2::rimuoviRottePer(const Ipv4Address& destinazione)
{
    std::vector<Ipv4Route *> daTogliere;
    for (int i = 0; i < rt->getNumRoutes(); ++i) {
        Ipv4Route *r = rt->getRoute(i);
        if (r != nullptr && r->getDestination() == destinazione && dynamic_cast<AntIpv4Route *>(r) != nullptr)
            daTogliere.push_back(r);
    }
    for (Ipv4Route *r : daTogliere)
        rt->deleteRoute(r);
}

// Scrive nella tabella IP la rotta verso una destinazione, come fa
// computeBestNextHops() (stessa netmask, metrica e scadenza).
void Ant2::installaRotta(const std::string& destinazione, const std::string& nextHop)
{
    Ipv4Address d(destinazione.c_str());
    std::vector<Ipv4Route *> daTogliere;
    for (int i = 0; i < rt->getNumRoutes(); ++i) {
        Ipv4Route *r = rt->getRoute(i);
        if (r != nullptr && r->getDestination() == d)
            daTogliere.push_back(r);
    }
    for (Ipv4Route *r : daTogliere)
        rt->deleteRoute(r);
    AntIpv4Route *route = new AntIpv4Route();
    route->setDestination(d);
    route->setNetmask(Ipv4Address::ALLONES_ADDRESS);
    route->setGateway(Ipv4Address(nextHop.c_str()));
    route->setInterface(interfacciaVerso(nextHop));
    route->setMetric(1);
    route->setExpiryTime(simTime() + routeLifetime);
    rt->addRoute(route);
}

// P4 - Riscrive subito la rotta verso una destinazione se il next hop migliore
// (feromone massimo fra i vicini non esclusi) non e' quello installato.
// Viene chiamata dopo ogni aggiornamento del feromone dovuto a un FANT o a un
// BANT, quindi un percorso nuovo migliore entra in uso nello stesso istante
// in cui viene scoperto, invece che al giro successivo del timer (fino a 5 s).
void Ant2::aggiornaRottaPer(const std::string& destinazione)
{
    std::string migliore;
    double massimo = -1;
    std::vector<RoutingTableEntry> voci;
    for (const auto& e : routingTable)
        if (e.destinationAddress == destinazione)
            voci.push_back(e);
    voci = vociPerScelta(destinazione, voci);   // CubeSat come riserva
    for (const auto& e : voci) {
        if (linkFeedback && vicinoEscluso(e.nextHop))
            continue;
        if (e.pheromone > massimo) {
            massimo = e.pheromone;
            migliore = e.nextHop;
        }
    }
    if (migliore.empty() && linkFeedback && linkBanKeepLast) {
        // tutti esclusi: si usa comunque il migliore (vedi computeBestNextHops)
        for (const auto& e : voci)
            if (e.pheromone > massimo) {
                massimo = e.pheromone;
                migliore = e.nextHop;
            }
    }
    if (migliore.empty())
        return;
    Ipv4Address d(destinazione.c_str());
    Ipv4Address g(migliore.c_str());
    NetworkInterface *ie = interfacciaVerso(migliore);
    for (int i = 0; i < rt->getNumRoutes(); ++i) {
        Ipv4Route *r = rt->getRoute(i);
        if (r != nullptr && r->getDestination() == d && dynamic_cast<AntIpv4Route *>(r) != nullptr
            && r->getGateway() == g && r->getInterface() == ie)
            return;   // gia' giusta: non si tocca (nemmeno la scadenza)
    }
    installaRotta(destinazione, migliore);
    aggiornamentiImmediati++;
}

// P2-P3 - Il MAC ha scartato un frame unicast dopo aver esaurito i tentativi:
// il collegamento verso quel vicino, adesso, non regge i dati. Il vicino viene
// escluso per un tempo che raddoppia a ogni ricaduta, il feromone delle rotte
// che passano da lui scende, e le rotte vengono ricalcolate subito.
void Ant2::segnalaGuastoCollegamento(Packet *frame)
{
    MacAddress destinatario;
    try {
        const auto& h = frame->peekAtFront<ieee80211::Ieee80211DataOrMgmtHeader>();
        destinatario = h->getReceiverAddress();
    }
    catch (std::exception& e) {
        return;   // non e' un frame dati/gestione leggibile
    }
    if (destinatario.isUnspecified() || destinatario.isMulticast() || destinatario.isBroadcast())
        return;
    cModule *ipv4Module = host->getSubmodule("ipv4");
    auto *arp = ipv4Module ? dynamic_cast<GlobalArp *>(ipv4Module->getSubmodule("arp")) : nullptr;
    if (arp == nullptr)
        return;
    L3Address l3 = arp->getL3AddressFor(destinatario);
    if (l3.isUnspecified())
        return;
    std::string vicino = l3.toIpv4().str();

    guastiCollegamento++;
    StatoVicino& st = statoVicini[vicino];
    st.ultimoGuasto = simTime();
    if (st.banditoFino > simTime())
        return;   // gia' escluso: i frame ancora in coda verso di lui falliscono, non serve altro

    // Soglia: servono linkFailThreshold guasti entro linkFailWindow. Su un
    // canale affollato un frame ogni tanto si perde per collisione anche se il
    // vicino e' raggiungibile; un vicino uscito di portata invece fa fallire
    // tutti i frame, quindi la soglia viene raggiunta in pochi millisecondi.
    if (st.inizioFinestra < SIMTIME_ZERO || (simTime() - st.inizioFinestra).dbl() > linkFailWindow) {
        st.inizioFinestra = simTime();
        st.guastiFinestra = 0;
    }
    st.guastiFinestra++;
    if (st.guastiFinestra < linkFailThreshold)
        return;
    st.guastiFinestra = 0;
    st.inizioFinestra = -1;

    for (auto& e : routingTable)
        if (e.nextHop == vicino) {
            e.pheromone *= linkFailFactor;
            e.pheromoneSat *= linkFailFactor;
        }

    // ricaduta: una nuova esclusione entro linkBanMax dalla precedente la raddoppia
    bool ricaduta = st.ultimaEsclusione >= SIMTIME_ZERO && (simTime() - st.ultimaEsclusione).dbl() < linkBanMax;
    st.ultimaEsclusione = simTime();
    st.colpi = ricaduta ? st.colpi + 1 : 1;
    double durata = std::min(linkBanTime * std::pow(2.0, st.colpi - 1), linkBanMax);
    st.banditoFino = simTime() + durata;
    esclusioniVicini++;
    EV_WARN << "Ant2: invio verso " << vicino << " fallito, vicino escluso per " << durata
            << " s (ricaduta " << st.colpi << ")" << endl;
    computeBestNextHops();
}

// P2 - Dopo un proprio spostamento i next hop imparati nella vecchia
// posizione non sono piu' affidabili. Il loro feromone viene ridotto (non
// cancellato: se non arriva niente di nuovo restano l'unica scelta), cosi'
// il primo FANT/BANT ricevuto nella nuova posizione li supera subito.
// P6 - Anelli fra due nodi. Nel routing a feromone due vicini possono
// scegliersi a vicenda come next hop (A manda a B, B rimanda ad A) finche' il
// feromone non si riassesta: il pacchetto rimbalza fino a esaurire il TTL.
// Qui, per ogni pacchetto dati arrivato dalla radio: se la rotta lo
// rimanderebbe al vicino da cui e' arrivato, quella voce perde feromone
// (loopFactor) e il pacchetto viene inviato al miglior vicino diverso.
INetfilter::IHook::Result Ant2::evitaAnello(Packet *datagram)
{
    auto ind = datagram->findTag<InterfaceInd>();
    if (ind == nullptr || !interfacciaWireless(ind->getInterfaceId()))
        return INetfilter::IHook::ACCEPT;
    const std::string nome = datagram->getName();
    if (nome == "Fant" || nome == "Bant" || nome == "Request" || nome == "Bollettino"
            || nome == "Trace" || nome == "Snapshot")
        return INetfilter::IHook::ACCEPT;   // messaggi di controllo: non si toccano
    auto macInd = datagram->findTag<MacAddressInd>();
    if (macInd == nullptr)
        return INetfilter::IHook::ACCEPT;
    Ptr<const Ipv4Header> ip;
    try {
        ip = datagram->peekAtFront<Ipv4Header>();
    }
    catch (std::exception& e) {
        return INetfilter::IHook::ACCEPT;
    }
    const Ipv4Address dst = ip->getDestAddress();
    if (dst.isMulticast() || dst.isLimitedBroadcastAddress() || rt->isLocalAddress(dst))
        return INetfilter::IHook::ACCEPT;
    Ipv4Route *r = rt->findBestMatchingRoute(dst);
    if (r == nullptr)
        return INetfilter::IHook::ACCEPT;
    cModule *ipv4Module = host->getSubmodule("ipv4");
    auto *arp = ipv4Module ? dynamic_cast<GlobalArp *>(ipv4Module->getSubmodule("arp")) : nullptr;
    if (arp == nullptr)
        return INetfilter::IHook::ACCEPT;
    L3Address l3 = arp->getL3AddressFor(macInd->getSrcAddress());
    if (l3.isUnspecified())
        return INetfilter::IHook::ACCEPT;
    const std::string d = dst.str(), prec = l3.toIpv4().str();
    std::string scelto = r->getGateway().str();

    // pulizia della memoria dei passaggi (piu' vecchi di 2 s)
    if (passaggiRecenti.size() > 4000) {
        for (auto it = passaggiRecenti.begin(); it != passaggiRecenti.end(); )
            it = (simTime() - it->second.quando > 2) ? passaggiRecenti.erase(it) : std::next(it);
    }
    const uint64_t chiave = ((uint64_t)ip->getSrcAddress().getInt() << 16) ^ ip->getIdentification();

    std::set<std::string> daEvitare;
    auto visto = passaggiRecenti.find(chiave);
    if (visto != passaggiRecenti.end() && simTime() - visto->second.quando <= 2) {
        // Il pacchetto e' gia' passato da qui: anello (di qualunque lunghezza).
        anelliLunghi++;
        daEvitare.insert(visto->second.nextHop);
        daEvitare.insert(prec);
    }
    else if (scelto == prec) {
        // Rimbalzo immediato: tornerebbe al vicino da cui e' arrivato.
        daEvitare.insert(prec);
    }

    if (!daEvitare.empty()) {
        // le voci colpevoli perdono feromone: la tabella si corregge
        for (auto& e : routingTable)
            if (e.destinationAddress == d && daEvitare.count(e.nextHop)) {
                e.pheromone *= loopFactor;
                e.pheromoneSat *= loopFactor;
            }
        aggiornaRottaPer(d);
        std::string alternativa = alternativaPer(d, daEvitare);
        if (alternativa.empty()) {
            anelliSenzaAlternativa++;
            passaggiRecenti.erase(chiave);
            scartaDato(datagram, "anello senza alternativa");
            return INetfilter::IHook::DROP;   // meglio scartarlo che farlo girare fino al TTL
        }
        anelliEvitati++;
        scelto = alternativa;
        datagram->addTagIfAbsent<NextHopAddressReq>()->setNextHopAddress(Ipv4Address(scelto.c_str()));
        datagram->addTagIfAbsent<InterfaceReq>()->setInterfaceId(interfacciaVerso(scelto)->getInterfaceId());
    }
    passaggiRecenti[chiave] = PassaggioRecente{simTime(), scelto};
    return INetfilter::IHook::ACCEPT;
}

// Miglior vicino verso la destinazione fuori dall'insieme daEvitare: prima fra
// i vicini non esclusi (P3), poi, se non ce n'e', anche fra gli esclusi (un
// vicino escluso per qualche collisione e' comunque meglio di un anello).
std::string Ant2::alternativaPer(const std::string& destinazione, const std::set<std::string>& daEvitare)
{
    std::vector<RoutingTableEntry> voci;
    for (const auto& e : routingTable)
        if (e.destinationAddress == destinazione)
            voci.push_back(e);
    voci = vociPerScelta(destinazione, voci);
    for (int passo = 0; passo < 2; passo++) {
        std::string migliore;
        double massimo = 0;
        for (const auto& e : voci) {
            if (daEvitare.count(e.nextHop))
                continue;
            if (passo == 0 && linkFeedback && vicinoEscluso(e.nextHop))
                continue;
            const double v = e.pheromone > 0 ? e.pheromone : e.pheromoneSat;
            if (v > massimo) {
                massimo = v;
                migliore = e.nextHop;
            }
        }
        if (!migliore.empty())
            return migliore;
    }
    return "";
}

// Il FANT e' passato dal CubeSat? Ogni nodo che lo inoltra aggiunge il proprio
// indirizzo alla lista dei salti: basta cercarvi un indirizzo del satellite.
bool Ant2::passatoDalSatellite(const FantM2 *fant) const
{
    auto& registro = scenRegistroNomi();
    for (size_t i = 0; i < fant->getHopAddressesArraySize(); i++) {
        auto it = registro.find(fant->getHopAddresses(i).getInt());
        if (it != registro.end() && it->second.rfind("satellite", 0) == 0)
            return true;
    }
    return false;
}

// Voci usate per scegliere il next hop verso una destinazione. Per le
// destinazioni del core, con coreSatelliteFallback: se esiste almeno una voce
// con feromone "di terra" verso un vicino non escluso, si sceglie solo fra
// quelle (il feromone via satellite non conta); altrimenti si usa il feromone
// imparato attraverso il satellite. Il satellite resta cosi' una riserva.
std::vector<Ant2::RoutingTableEntry> Ant2::vociPerScelta(const std::string& destinazione,
                                                         std::vector<RoutingTableEntry> voci)
{
    if (!coreSatelliteFallback || indirizziCore().count(Ipv4Address(destinazione.c_str()).getInt()) == 0)
        return voci;
    bool terraLibera = false;     // strada fra droni verso un vicino non escluso
    bool terraEsclusa = false;    // strada fra droni, ma il vicino e' escluso (P3)
    bool satelliteVicino = false; // il satellite stesso e' fra i vicini (nodo con la scheda satellitare)
    auto& registro = scenRegistroNomi();
    for (const auto& e : voci) {
        if (e.pheromone > 0) {
            if (linkFeedback && vicinoEscluso(e.nextHop))
                terraEsclusa = true;
            else
                terraLibera = true;
        }
        if (e.pheromoneSat > 0) {
            auto it = registro.find(Ipv4Address(e.nextHop.c_str()).getInt());
            if (it != registro.end() && it->second.rfind("satellite", 0) == 0)
                satelliteVicino = true;
        }
    }
    // 1) c'e' una strada fra droni utilizzabile: il satellite non conta.
    if (terraLibera)
        return voci;
    // 2) c'e' una strada fra droni ma il vicino e' escluso solo temporaneamente:
    //    un drone NON passa al feromone imparato via satellite, perche' quella
    //    strada porta a una GCS che a sua volta preferisce la strada fra droni
    //    (si creerebbe un anello). Solo un nodo che ha il satellite come vicino
    //    diretto (una GCS) puo' ripiegare sul satellite.
    if (terraEsclusa && !satelliteVicino)
        return voci;
    // 3) nessuna strada fra droni (cluster isolato), oppure GCS con la strada
    //    fra droni esclusa: si usa la strada attraverso il satellite.
    for (auto& e : voci)
        e.pheromone = e.pheromoneSat;
    return voci;
}

std::set<uint32_t>& Ant2::indirizziCore()
{
    static std::set<uint32_t> indirizzi;
    return indirizzi;
}

// Filtro del collegamento satellitare (coreViaSatellite = false).
// Interviene sia sui messaggi in uscita (hook di uscita locale, InterfaceReq)
// sia su quelli in arrivo (pre-routing, InterfaceInd). Il collegamento
// satellitare e' qualunque scheda del satellite e la scheda wlan[1] delle GCS.
// Si fermano solo FANT e BANT con sorgente o destinazione nel core.
INetfilter::IHook::Result Ant2::filtroSatellite(Packet *datagram)
{
    int ifId = -1;
    if (auto ind = datagram->findTag<InterfaceInd>())
        ifId = ind->getInterfaceId();
    else if (auto req = datagram->findTag<InterfaceReq>())
        ifId = req->getInterfaceId();
    bool collegamentoSatellite = nodoSatellite
            || (wirelessInterfaces.size() == 2 && ifId == wirelessInterfaces[1]->getInterfaceId());
    if (!collegamentoSatellite)
        return INetfilter::IHook::ACCEPT;
    const std::string nome = datagram->getName();
    const bool fant = nome == "Fant", bant = nome == "Bant";
    if (!fant && !bant)
        return INetfilter::IHook::ACCEPT;
    Ipv4Address sorgente, destinazione;
    try {
        auto ip = datagram->peekAtFront<Ipv4Header>();
        if (fant) {
            auto m = datagram->peekDataAt<FantM2>(ip->getChunkLength());
            sorgente = m->getSrcAddress();
            destinazione = m->getDstAddress();
        }
        else {
            auto m = datagram->peekDataAt<BantM2>(ip->getChunkLength());
            sorgente = m->getSrcAddress();
            destinazione = m->getDstAddress();
        }
    }
    catch (std::exception& e) {
        return INetfilter::IHook::ACCEPT;
    }
    const auto& core = indirizziCore();
    if (core.count(sorgente.getInt()) || core.count(destinazione.getInt())) {
        controlliCoreBloccati++;
        EV_INFO << "Ant2: " << nome << " del core (" << sorgente << " -> " << destinazione
                << ") fermato sul collegamento satellitare" << endl;
        return INetfilter::IHook::DROP;
    }
    return INetfilter::IHook::ACCEPT;
}

// Quantita' di feromone depositata verso il vicino da cui arriva un FANT o un
// BANT che ha percorso numHops salti.
//   formula originale: 100 / H
//   formula nuova:     c1*Trust(vicino) + c2*1/H + c3*E(vicino)/Emax
// Trust: fiducia di questo nodo nel vicino (fiduciaIniziale se mai osservato,
// 1 se la metrica e' spenta). E: energia del vicino in % dichiarata nel suo
// ultimo BANT (tabella statusTable), divisa per 100 come nel reclutamento.
double Ant2::depositoFeromone(const std::string& vicino, int numHops)
{
    const int h = numHops > 0 ? numHops : 1;
    if (!newPheromoneFormula)
        return 100.0 / h;
    const double trust = fiduciaDiAddr(Ipv4Address(vicino.c_str()));
    double energia = pheromoneUnknownEnergy;
    for (const auto& st : statusTable)
        if (st.destinationAddress == vicino) {
            energia = limita01(st.energy / 100);
            break;
        }
    return pheromoneC1 * trust + pheromoneC2 * (1.0 / h) + pheromoneC3 * energia;
}

void Ant2::dopoSpostamentoProprio()
{
    if (!moveResetPheromone)
        return;
    for (auto& e : routingTable) {
        e.pheromone *= moveDecay;
        e.pheromoneSat *= moveDecay;
    }
    statoVicini.clear();   // le esclusioni riguardavano i collegamenti della vecchia posizione
    resetDopoSpostamento++;
    computeBestNextHops();
}

} // namespace inet

}
