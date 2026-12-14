// =============================================================================
// Ant2DataObserver.cc  -  vedi Ant2DataObserver.h
//
// Osservatore in sola lettura del percorso dei pacchetti dati degli utenti.
// =============================================================================

#include "inet/routing/ant2/Ant2DataObserver.h"

#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#include <sys/stat.h>
#include <sys/types.h>

#include "inet/common/Simsignals.h"
#include "inet/linklayer/common/InterfaceTag_m.h"
#include "inet/linklayer/common/MacAddressTag_m.h"
#include "inet/mobility/base/MobilityBase.h"
#include "inet/mobility/contract/IMobility.h"
#include "inet/networklayer/arp/ipv4/GlobalArp.h"
#include "inet/networklayer/common/L3AddressResolver.h"
#include "inet/networklayer/common/NetworkInterface.h"
#include "inet/networklayer/common/NextHopAddressTag_m.h"
#include "inet/networklayer/ipv4/Ipv4Header_m.h"
#include "inet/networklayer/ipv4/Ipv4InterfaceData.h"
#include "inet/routing/ant2/Ant2.h"
#include "inet/transportlayer/udp/UdpHeader_m.h"

namespace inet {
namespace ant2 {

Define_Module(Ant2DataObserver);

namespace {

// Porta UDP del GTP-U di Simu5G (GtpUser.localPort / tunnelPeerPort, default 31)
const int PORTA_GTP_U = 31;

const char *nomeMotivo(int r)
{
    switch (r) {
        case ADDRESS_RESOLUTION_FAILED: return "ADDRESS_RESOLUTION_FAILED";
        case FORWARDING_DISABLED:       return "FORWARDING_DISABLED";
        case HOP_LIMIT_REACHED:         return "HOP_LIMIT_REACHED";
        case INCORRECTLY_RECEIVED:      return "INCORRECTLY_RECEIVED";
        case INTERFACE_DOWN:            return "INTERFACE_DOWN";
        case NO_CARRIER:                return "NO_CARRIER";
        case NO_INTERFACE_FOUND:        return "NO_INTERFACE_FOUND";
        case NO_ROUTE_FOUND:            return "NO_ROUTE_FOUND";
        case NOT_ADDRESSED_TO_US:       return "NOT_ADDRESSED_TO_US";
        case QUEUE_OVERFLOW:            return "QUEUE_OVERFLOW";
        case RETRY_LIMIT_REACHED:       return "RETRY_LIMIT_REACHED";
        case LIFETIME_EXPIRED:          return "LIFETIME_EXPIRED";
        case CONGESTION:                return "CONGESTION";
        case NO_PROTOCOL_FOUND:         return "NO_PROTOCOL_FOUND";
        case NO_PORT_FOUND:             return "NO_PORT_FOUND";
        case DUPLICATE_DETECTED:        return "DUPLICATE_DETECTED";
        default:                        return "OTHER_PACKET_DROP";
    }
}

bool nomeDiControllo(const char *n)
{
    static const char *controllo[] = { "Fant", "Bant", "Request", "Trace", "Snapshot", "Bollettino" };
    for (const char *c : controllo)
        if (strcmp(n, c) == 0)
            return true;
    return false;
}

std::string fmtCoord(const Coord& c)
{
    std::ostringstream s;
    s << std::fixed << std::setprecision(1) << "(" << c.x << " " << c.y << " " << c.z << ")";
    return s.str();
}

// Legge la posizione memorizzata nella mobilita' SENZA chiamare
// getCurrentPosition(): in INET quella chiamata, in un istante diverso
// dall'ultimo aggiornamento, fa avanzare la mobilita' ed emette un altro
// segnale. Qui si legge solo il campo lastPosition (gia' aggiornato quando il
// segnale viene emesso), cosi' l'osservatore non cambia nulla.
struct LettorePosizione : public MobilityBase {
    static Coord di(MobilityBase *m) { return m->*(&LettorePosizione::lastPosition); }
};

void creaCartelle(const std::string& percorso)
{
    // crea anche le cartelle intermedie ("a/b/c/"); gli errori "esiste gia'" si ignorano
    for (size_t i = 1; i <= percorso.size(); i++)
        if (i == percorso.size() || percorso[i] == '/')
            mkdir(percorso.substr(0, i).c_str(), 0755);
}

} // namespace

Ant2DataObserver::~Ant2DataObserver()
{
    // In finish() gli hook sono gia' stati tolti dal livello IP; se la
    // simulazione si e' interrotta prima, ci pensa il distruttore di HookBase.
    for (auto h : hooks)
        delete h;
    hooks.clear();
}

void Ant2DataObserver::initialize(int stage)
{
    if (stage == INITSTAGE_LOCAL) {
        enabled = par("enabled").boolValue();
        logHops = par("logHops").boolValue();
        logControlDrops = par("logControlDrops").boolValue();
        cStringTokenizer tok(par("dataNamePrefixes").stringValue());
        while (tok.hasMoreTokens())
            prefissiDati.push_back(tok.nextToken());
        if (!enabled)
            return;
        // Iscrizione ai segnali al livello della rete: i segnali risalgono
        // l'albero dei moduli, quindi si ricevono da tutti i nodi.
        cModule *rete = getSimulation()->getSystemModule();
        servingCellSignal = registerSignal("servingCell");
        rete->subscribe(packetDroppedSignal, this);
        rete->subscribe(IMobility::mobilityStateChangedSignal, this);
        rete->subscribe(servingCellSignal, this);
    }
    else if (stage == INITSTAGE_LAST) {
        if (!enabled)
            return;
        if (logHops) {
            hopFile.open(nomeFile("dati_hop", ".csv"), std::ios::trunc);
            hopFile << "tempo;treeId;nodo;evento;da;ifIn;verso;ifOut;srcEsterna;dstEsterna;"
                       "srcInterna;dstInterna;gtp;nome;byte;ferScelto;migliorAnt2;ferMigliore;nCandidati;candidati\n";
        }
        eventFile.open(nomeFile("dati_eventi", ".csv"), std::ios::trunc);
        eventFile << "tempo;evento;soggetto;campo1;campo2;campo3;campo4\n";

        agganciaNodi();
        costruisciNomi();

        // Verifica dell'ipotesi sull'indirizzo della UPF: il gNB crea il tunnel
        // verso resolve("upf"), la FANET conosce solo l'indirizzo annunciato da gat1.
        try {
            upfRisolto = L3AddressResolver().resolve("upf").str();
        }
        catch (std::exception& e) {
            upfRisolto = "?";
        }
        auto g = hookPerNodo.find("gat1");
        if (g != hookPerNodo.end())
            upfAnnunciato = g->second->ant->x2ppp_address.str();
        eventFile << simTime() << ";INFO;upf;tunnel_gNB=" << upfRisolto << " (" << nomeDaStringa(upfRisolto, true)
                  << ");annunciato_da_gat1=" << upfAnnunciato << " (" << nomeDaStringa(upfAnnunciato, true) << ");"
                  << (upfRisolto == upfAnnunciato ? "COERENTI" : "DIVERSI") << ";\n";
        for (auto& kv : hookPerNodo)
            eventFile << simTime() << ";INFO;x2ppp_address;" << kv.first << ";" << kv.second->ant->x2ppp_address
                      << ";" << nomeDaStringa(kv.second->ant->x2ppp_address.str(), true) << ";\n";
        eventFile.flush();
    }
}

void Ant2DataObserver::handleMessage(cMessage *msg)
{
    throw cRuntimeError("Ant2DataObserver non riceve messaggi");
}

void Ant2DataObserver::agganciaNodi()
{
    cModule *rete = getSimulation()->getSystemModule();
    for (cModule::SubmoduleIterator it(rete); !it.end(); ++it) {
        cModule *m = *it;
        cModule *r = m->getSubmodule("routing");
        Ant2 *a = r ? dynamic_cast<Ant2 *>(r) : nullptr;
        if (a == nullptr)
            continue;
        cModule *ipv4 = m->getSubmodule("ipv4");
        INetfilter *nf = ipv4 ? dynamic_cast<INetfilter *>(ipv4->getSubmodule("ip")) : nullptr;
        if (nf == nullptr)
            continue;
        auto *h = new NodeHook();
        h->obs = this;
        h->node = m;
        h->ant = a;
        h->ip = nf;
        h->ift = dynamic_cast<IInterfaceTable *>(m->getSubmodule("interfaceTable"));
        h->arp = dynamic_cast<GlobalArp *>(ipv4->getSubmodule("arp"));
        // priorita' 100: viene chiamato DOPO l'hook di Ant2 (priorita' 0),
        // quindi vede la tabella dei feromoni gia' aggiornata da Ant2.
        nf->registerHook(100, h);
        hooks.push_back(h);
        hookPerNodo[m->getFullName()] = h;
    }
    EV_INFO << "Ant2DataObserver: agganciati " << hooks.size() << " nodi Ant2" << endl;
}

void Ant2DataObserver::costruisciNomi()
{
    cModule *rete = getSimulation()->getSystemModule();
    for (cModule::SubmoduleIterator it(rete); !it.end(); ++it) {
        cModule *m = *it;
        cModule *t = m->getSubmodule("interfaceTable");
        auto *ift = t ? dynamic_cast<IInterfaceTable *>(t) : nullptr;
        if (ift == nullptr)
            continue;
        for (int i = 0; i < ift->getNumInterfaces(); i++) {
            NetworkInterface *ie = ift->getInterface(i);
            auto d = ie->findProtocolData<Ipv4InterfaceData>();
            if (d == nullptr)
                continue;
            Ipv4Address a = d->getIPAddress();
            if (a.isUnspecified())
                continue;
            nomeNodo[a.getInt()] = m->getFullName();
            nomeInterfaccia[a.getInt()] = std::string(m->getFullName()) + "%" + ie->getInterfaceName();
        }
    }
    nomiCostruiti = true;
}

std::string Ant2DataObserver::nome(const Ipv4Address& a, bool conInterfaccia)
{
    if (a.isUnspecified())
        return "-";
    if (!nomiCostruiti)
        costruisciNomi();
    auto& mappa = conInterfaccia ? nomeInterfaccia : nomeNodo;
    auto it = mappa.find(a.getInt());
    return it != mappa.end() ? it->second : a.str();
}

std::string Ant2DataObserver::nomeDaStringa(const std::string& ip, bool conInterfaccia)
{
    if (ip.empty())
        return "?";
    try {
        return nome(Ipv4Address(ip.c_str()), conInterfaccia);
    }
    catch (std::exception& e) {
        return ip;
    }
}

Ant2DataObserver::Tipo Ant2DataObserver::tipoDaNome(const char *n) const
{
    if (n == nullptr)
        return ALTRO;
    if (nomeDiControllo(n))
        return CONTROLLO;
    for (const auto& pref : prefissiDati)
        if (strncmp(n, pref.c_str(), pref.size()) == 0)
            return DATI;
    if (strstr(n, "X2") != nullptr || strstr(n, "x2") != nullptr)
        return X2;
    return ALTRO;
}

std::string Ant2DataObserver::nomeFile(const char *base, const char *estensione)
{
    std::string cartella;
    const char *rd = getEnvir()->getConfigEx()->getVariable("resultdir");
    if (rd != nullptr && *rd != '\0') {
        cartella = rd;
        if (cartella.back() != '/')
            cartella += '/';
        creaCartelle(cartella);
    }
    const char *cfg = getEnvir()->getConfigEx()->getVariable("configname");
    std::ostringstream s;
    s << cartella << base << "_" << (cfg ? cfg : "General")
      << "_r" << getEnvir()->getConfigEx()->getActiveRunNumber() << estensione;
    return s.str();
}

cModule *Ant2DataObserver::nodoDi(cComponent *c) const
{
    cModule *m = dynamic_cast<cModule *>(c);
    if (m == nullptr) {
        auto *ch = dynamic_cast<cChannel *>(c);
        if (ch != nullptr)
            m = ch->getParentModule();
    }
    cModule *rete = getSimulation()->getSystemModule();
    while (m != nullptr && m->getParentModule() != rete)
        m = m->getParentModule();
    return m;
}

std::string Ant2DataObserver::gnbDaMacId(long id) const
{
    cModule *rete = getSimulation()->getSystemModule();
    for (cModule::SubmoduleIterator it(rete); !it.end(); ++it) {
        cModule *m = *it;
        if (strncmp(m->getName(), "gnb", 3) == 0 && m->hasPar("macNodeId")
            && m->par("macNodeId").intValue() == id)
            return m->getFullName();
    }
    std::ostringstream s;
    s << "macNodeId=" << id;
    return s.str();
}

std::string Ant2DataObserver::candidatiAnt2(NodeHook *h, const std::string& dest, const std::string& nhScelto,
                                            double& ferScelto, std::string& migliore, double& ferMigliore, int& n)
{
    std::ostringstream s;
    n = 0;
    ferScelto = std::numeric_limits<double>::quiet_NaN();
    ferMigliore = -std::numeric_limits<double>::infinity();
    migliore = "-";
    for (const auto& e : h->ant->routingTable) {
        if (e.destinationAddress != dest)
            continue;
        if (n++ > 0)
            s << "|";
        s << nomeDaStringa(e.nextHop) << "=" << e.pheromone;
        if (e.pheromoneSat > 0)
            s << "(sat " << e.pheromoneSat << ")";   // feromone imparato attraverso il CubeSat
        if (e.nextHop == nhScelto)
            ferScelto = e.pheromone;
        if (e.pheromone > ferMigliore) {
            ferMigliore = e.pheromone;
            migliore = e.nextHop;
        }
    }
    if (n == 0) {
        ferMigliore = std::numeric_limits<double>::quiet_NaN();
        return "-";
    }
    return s.str();
}

// -----------------------------------------------------------------------------
// Hook di pre-routing: serve solo a vedere le voci di feromone "di ritorno"
// che Ant2 crea con i pacchetti dati (handlePheromone, +0.1 verso la sorgente).
// -----------------------------------------------------------------------------
INetfilter::IHook::Result Ant2DataObserver::onPreRouting(NodeHook *h, Packet *p)
{
    if (!enabled || tipoDaNome(p->getName()) != DATI)
        return INetfilter::IHook::ACCEPT;
    Enter_Method_Silent();

    auto macInd = p->findTag<MacAddressInd>();
    if (macInd == nullptr || h->arp == nullptr)
        return INetfilter::IHook::ACCEPT;  // arrivato dal PPP del gNB: Ant2 non tocca il feromone
    Ptr<const Ipv4Header> ipH;
    try {
        ipH = p->peekAtFront<Ipv4Header>();
    }
    catch (std::exception& e) {
        return INetfilter::IHook::ACCEPT;
    }
    std::string src = ipH->getSrcAddress().str();
    std::string gw = h->arp->getL3AddressFor(macInd->getSrcAddress()).toIpv4().str();
    destinazioniRitorno.insert(src);

    std::string chiave = std::string(h->node->getFullName()) + "|" + src + "|" + gw;
    if (vociRitornoViste.count(chiave))
        return INetfilter::IHook::ACCEPT;
    for (const auto& e : h->ant->routingTable) {
        if (e.destinationAddress == src && e.nextHop == gw) {
            vociRitornoViste.insert(chiave);
            vociRitornoPerNodo[h->node->getFullName()]++;
            // handlePheromone crea la voce con una variabile non inizializzata: valori
            // non finiti, negativi, enormi o "quasi zero" (residui di memoria) sono sospetti
            bool sospetto = !std::isfinite(e.pheromone) || e.pheromone < 0 || e.pheromone > 1e6
                            || (e.pheromone != 0 && std::fabs(e.pheromone) < 1e-30);
            if (sospetto)
                vociRitornoSospette++;
            eventFile << simTime() << ";FEROMONE_RITORNO;" << h->node->getFullName() << ";"
                      << nomeDaStringa(src, true) << ";" << nomeDaStringa(gw) << ";" << e.pheromone << ";"
                      << (sospetto ? "VALORE_SOSPETTO" : "ok") << "\n";
            break;
        }
    }
    return INetfilter::IHook::ACCEPT;
}

// -----------------------------------------------------------------------------
// Hook di forward: chiamato dopo la scelta della rotta, il pacchetto ha gia' i
// tag con interfaccia di uscita e next hop. E' qui che si ricostruisce il giro.
// -----------------------------------------------------------------------------
INetfilter::IHook::Result Ant2DataObserver::onForward(NodeHook *h, Packet *p)
{
    if (!enabled)
        return INetfilter::IHook::ACCEPT;
    Tipo t = tipoDaNome(p->getName());
    if (t == CONTROLLO)
        return INetfilter::IHook::ACCEPT;
    Enter_Method_Silent();

    Ptr<const Ipv4Header> ipH;
    try {
        ipH = p->peekAtFront<Ipv4Header>();
    }
    catch (std::exception& e) {
        return INetfilter::IHook::ACCEPT;
    }
    if (t == ALTRO && ipH->getProtocolId() == IP_PROT_SCTP)
        t = X2;
    const char *nodo = h->node->getFullName();
    if (t == X2) {
        pacchettiX2PerNodo[nodo]++;
        return INetfilter::IHook::ACCEPT;
    }
    if (t != DATI)
        return INetfilter::IHook::ACCEPT;

    simtime_t ora = simTime();
    ultimoDato = ora;
    inoltriDati++;

    // interfacce di ingresso e di uscita
    std::string ifIn = "?", ifOut = "?";
    if (auto ind = p->findTag<InterfaceInd>())
        if (h->ift != nullptr)
            if (auto ie = h->ift->findInterfaceById(ind->getInterfaceId()))
                ifIn = ie->getInterfaceName();
    if (auto req = p->findTag<InterfaceReq>())
        if (h->ift != nullptr)
            if (auto ie = h->ift->findInterfaceById(req->getInterfaceId()))
                ifOut = ie->getInterfaceName();

    // nodo precedente (solo se arrivato via WiFi)
    std::string da = "-";
    if (auto mac = p->findTag<MacAddressInd>())
        if (h->arp != nullptr)
            da = nome(h->arp->getL3AddressFor(mac->getSrcAddress()).toIpv4());

    // next hop scelto dal livello IP
    Ipv4Address nh;
    if (auto nhr = p->findTag<NextHopAddressReq>())
        nh = nhr->getNextHopAddress().toIpv4();
    std::string verso = nh.isUnspecified() ? std::string("diretto:") + ifOut : nome(nh);

    Ipv4Address oSrc = ipH->getSrcAddress();
    Ipv4Address oDst = ipH->getDestAddress();
    destinazioniAndata.insert(oDst.str());

    // tunnel GTP-U e pacchetto interno (UE -> server)
    int gtp = 0;
    std::string iSrc = "?", iDst = "?";
    try {
        if (ipH->getProtocolId() == IP_PROT_UDP) {
            b off = ipH->getChunkLength();
            auto udp = p->peekAt<UdpHeader>(off, b(-1), Chunk::PF_ALLOW_NULLPTR);
            if (udp != nullptr && udp->getDestPort() == PORTA_GTP_U) {
                gtp = 1;
                // dopo l'intestazione UDP ci sono 8 byte di GTP-U, poi il pacchetto originale
                auto inner = p->peekAt<Ipv4Header>(off + udp->getChunkLength() + B(8), b(-1), Chunk::PF_ALLOW_NULLPTR);
                if (inner != nullptr) {
                    iSrc = nome(inner->getSrcAddress());
                    iDst = nome(inner->getDestAddress());
                }
            }
        }
    }
    catch (std::exception& e) {
        // rappresentazione non leggibile: si lascia "?"
    }

    // ingresso nella FANET (dal PPP del gNB), relay, uscita verso il core
    long id = p->getTreeId();
    bool daGnb = strncmp(ifIn.c_str(), "ppp", 3) == 0 && strncmp(nodo, "adh", 3) == 0;
    bool versoCore = strncmp(nodo, "gat", 3) == 0 && strncmp(ifOut.c_str(), "wlan", 4) != 0;
    const char *evento = daGnb ? "INGRESSO" : (versoCore ? "USCITA" : "RELAY");
    std::string gnb = nome(oSrc);

    if (daGnb) {
        Viaggio v;
        v.ingresso = ora;
        v.gnb = gnb;
        v.percorso = nodo;
        inViaggio[id] = v;
        entratiPerGnb[gnb]++;
    }
    else {
        auto it = inViaggio.find(id);
        if (it != inViaggio.end()) {
            it->second.hop++;
            it->second.percorso += std::string(">") + nodo;
        }
    }
    if (versoCore) {
        auto it = inViaggio.find(id);
        if (it != inViaggio.end()) {
            istogrammaHop[it->second.hop]++;
            percorsi[it->second.gnb + ": " + it->second.percorso]++;
            sommaRitardoFanet += (ora - it->second.ingresso).dbl();
            nRitardoFanet++;
            uscitiPerGnb[it->second.gnb]++;
            inViaggio.erase(it);
        }
        else
            uscitiPerGnb[gnb + " (ingresso non osservato)"]++;
    }

    // feromoni di Ant2 verso la destinazione esterna (la UPF) su questo nodo
    double ferScelto = std::numeric_limits<double>::quiet_NaN();
    double ferMigliore = std::numeric_limits<double>::quiet_NaN();
    std::string migliore = "-", cand = "-";
    int nc = 0;
    if (strncmp(ifOut.c_str(), "wlan", 4) == 0) {
        cand = candidatiAnt2(h, oDst.str(), nh.str(), ferScelto, migliore, ferMigliore, nc);
        if (nc > 0 && migliore != nh.str())
            disaccordiIpAnt2[nodo]++;
    }
    usoNextHop[std::string(nodo) + " -> " + verso]++;

    if (logHops) {
        hopFile << ora << ";" << id << ";" << nodo << ";" << evento << ";" << da << ";" << ifIn << ";"
                << verso << ";" << ifOut << ";" << nome(oSrc, true) << ";" << nome(oDst, true) << ";"
                << iSrc << ";" << iDst << ";" << gtp << ";" << p->getName() << ";" << p->getByteLength() << ";"
                << ferScelto << ";" << nomeDaStringa(migliore) << ";" << ferMigliore << ";" << nc << ";"
                << cand << "\n";
    }
    return INetfilter::IHook::ACCEPT;
}

// -----------------------------------------------------------------------------
// Segnali: cella servente degli UE (Simu5G)
// -----------------------------------------------------------------------------
void Ant2DataObserver::receiveSignal(cComponent *source, simsignal_t signalID, intval_t value, cObject *details)
{
    if (!enabled || signalID != servingCellSignal)
        return;
    Enter_Method_Silent();
    cModule *ue = nodoDi(source);
    if (ue == nullptr)
        return;
    std::string u = ue->getFullName();
    std::string cella = gnbDaMacId((long)value);
    auto it = cellaUe.find(u);
    if (it != cellaUe.end() && it->second == cella)
        return;
    bool primo = (it == cellaUe.end());
    cellaUe[u] = cella;
    if (!primo)
        handoverUe[u]++;
    eventFile << simTime() << ";CELLA;" << u << ";" << cella << ";" << (primo ? "aggancio" : "handover") << ";;\n";
}

// -----------------------------------------------------------------------------
// Segnali: pacchetti scartati (ovunque nella rete) e spostamenti dei droni
// -----------------------------------------------------------------------------
void Ant2DataObserver::receiveSignal(cComponent *source, simsignal_t signalID, cObject *obj, cObject *details)
{
    if (!enabled)
        return;
    Enter_Method_Silent();

    if (signalID == packetDroppedSignal) {
        auto *pk = dynamic_cast<Packet *>(obj);
        if (pk == nullptr)
            return;
        auto *det = dynamic_cast<PacketDropDetails *>(details);
        int motivo = det ? (int)det->getReason() : -1;
        std::string nm = nomeMotivo(motivo);
        Tipo t = tipoDaNome(pk->getName());
        if (t == CONTROLLO) {
            scartiControllo[nm]++;
            if (!logControlDrops)
                return;
        }
        else if (t != DATI)
            return;
        // trame di altri ascoltate per caso e duplicati: non sono perdite
        if (motivo == NOT_ADDRESSED_TO_US || motivo == DUPLICATE_DETECTED)
            return;

        cModule *nodoM = nodoDi(source);
        std::string dove = nodoM ? nodoM->getFullName() : "?";
        long tid = pk->getTreeId();
        // una ricezione errata riguarda una sola copia: il mittente puo' ritrasmettere
        bool definitivo = (motivo != INCORRECTLY_RECEIVED);
        if (t == DATI) {
            std::string k = dove + " | " + nm;
            if (definitivo)
                scartiDatiDefinitivi[k]++;
            else
                scartiDatiCopie[k]++;
            auto it = inViaggio.find(tid);
            if (it != inViaggio.end()) {
                if (definitivo)
                    it->second.ultimaCausa = k;
            }
            else if (definitivo && strncmp(dove.c_str(), "gnb", 3) == 0)
                scartatiPrimaFanetPerGnb[dove]++;
        }
        std::string modulo = source->getFullPath();
        std::string prefisso = std::string(getSimulation()->getSystemModule()->getFullName()) + ".";
        if (modulo.compare(0, prefisso.size(), prefisso) == 0)
            modulo = modulo.substr(prefisso.size());
        eventFile << simTime() << ";SCARTO;" << dove << ";" << (t == DATI ? "dati" : "controllo") << ";"
                  << nm << ";" << tid << ";" << pk->getName() << " @ " << modulo << "\n";
    }
    else if (signalID == IMobility::mobilityStateChangedSignal) {
        cModule *host = nodoDi(source);
        if (host == nullptr || strncmp(host->getName(), "adh", 3) != 0)
            return;
        auto *mob = dynamic_cast<MobilityBase *>(obj);
        if (mob == nullptr)
            return;
        Coord pos = LettorePosizione::di(mob);
        std::string nm = host->getFullName();
        auto it = ultimaPosizione.find(nm);
        if (it == ultimaPosizione.end()) {
            ultimaPosizione[nm] = pos;
            return;
        }
        double d = it->second.distance(pos);
        if (d > 1.0) {
            spostamenti++;
            // feromoni del drone verso la UPF nel momento del salto
            std::string cand = "-";
            auto hi = hookPerNodo.find(nm);
            if (hi != hookPerNodo.end() && !upfAnnunciato.empty()) {
                double fs, fm;
                std::string mig;
                int n;
                cand = candidatiAnt2(hi->second, upfAnnunciato, "", fs, mig, fm, n);
            }
            eventFile << simTime() << ";SPOSTAMENTO;" << nm << ";" << fmtCoord(it->second) << ";"
                      << fmtCoord(pos) << ";" << d << ";" << cand << "\n";
        }
        it->second = pos;
    }
}

void Ant2DataObserver::finish()
{
    if (!enabled)
        return;
    cModule *rete = getSimulation()->getSystemModule();
    if (rete->isSubscribed(packetDroppedSignal, this))
        rete->unsubscribe(packetDroppedSignal, this);
    if (rete->isSubscribed(IMobility::mobilityStateChangedSignal, this))
        rete->unsubscribe(IMobility::mobilityStateChangedSignal, this);
    if (rete->isSubscribed(servingCellSignal, this))
        rete->unsubscribe(servingCellSignal, this);
    for (auto h : hooks)
        if (h->ip != nullptr)
            h->ip->unregisterHook(h);
    scriviRiepilogo();
    if (hopFile.is_open())
        hopFile.close();
    if (eventFile.is_open())
        eventFile.close();
}

void Ant2DataObserver::scriviRiepilogo()
{
    std::ofstream r(nomeFile("dati_riepilogo", ".txt"), std::ios::trunc);
    r << "RIEPILOGO PERCORSO DEI DATI DEGLI UTENTI (Ant2DataObserver)\n";
    r << "Fine simulazione: " << simTime() << " s, nodi Ant2 osservati: " << hooks.size() << "\n\n";

    r << "== 1. Destinazione nella FANET ==\n";
    r << "Indirizzo a cui i gNB fanno il tunnel GTP (resolve(\"upf\")): " << upfRisolto
      << " = " << nomeDaStringa(upfRisolto, true) << "\n";
    r << "Indirizzo annunciato nella FANET da gat1 (x2ppp_address):   " << upfAnnunciato
      << " = " << nomeDaStringa(upfAnnunciato, true) << "\n";
    r << "Esito: " << (upfRisolto == upfAnnunciato ? "COERENTI" : "DIVERSI (i dati non avrebbero rotta)") << "\n";
    r << "Destinazioni esterne viste nei pacchetti dati inoltrati:";
    for (auto& d : destinazioniAndata)
        r << " " << nomeDaStringa(d, true);
    r << "\n\n";

    long entrati = 0, usciti = 0;
    for (auto& kv : entratiPerGnb)
        entrati += kv.second;
    for (auto& kv : uscitiPerGnb)
        usciti += kv.second;
    r << "== 2. Pacchetti dati: entrata nella FANET e uscita verso il core ==\n";
    r << "Inoltri di pacchetti dati osservati (tutti i nodi): " << inoltriDati << "\n";
    r << "Entrati nella FANET (adh dal PPP del gNB): " << entrati << "\n";
    r << "Usciti verso il core (GCS verso iUpf):     " << usciti << "\n";
    r << "Ancora nella FANET a fine simulazione o persi: " << inViaggio.size() << "\n";
    r << "Ultimo pacchetto dati inoltrato al tempo: " << ultimoDato << " s\n";
    r << std::left;
    r << "  " << std::setw(30) << "sorgente (gNB)" << std::setw(10) << "entrati" << std::setw(10) << "usciti"
      << "scartati prima della FANET\n";
    std::set<std::string> gnbs;
    for (auto& kv : entratiPerGnb) gnbs.insert(kv.first);
    for (auto& kv : uscitiPerGnb) gnbs.insert(kv.first);
    for (auto& kv : scartatiPrimaFanetPerGnb) gnbs.insert(kv.first);
    for (auto& g : gnbs) {
        long sp = 0;
        for (auto& kv : scartatiPrimaFanetPerGnb)
            if (g.compare(0, kv.first.size(), kv.first) == 0) sp += kv.second;
        r << "  " << std::setw(30) << g << std::setw(10) << entratiPerGnb[g] << std::setw(10) << uscitiPerGnb[g]
          << sp << "\n";
    }
    r << "\n";

    r << "== 3. Numero di hop WiFi dall'adh di ingresso alla GCS ==\n";
    for (auto& kv : istogrammaHop)
        r << "  " << kv.first << " hop: " << kv.second << "\n";
    if (nRitardoFanet > 0)
        r << "Tempo medio di attraversamento della FANET: " << (sommaRitardoFanet / nRitardoFanet) * 1000 << " ms\n";
    r << "Percorsi osservati (gNB: nodi attraversati -> volte):\n";
    for (auto& kv : percorsi)
        r << "  " << kv.first << " -> " << kv.second << "\n";
    r << "\n";

    r << "== 4. Next hop usati dai pacchetti dati (nodo -> next hop: volte) ==\n";
    for (auto& kv : usoNextHop)
        r << "  " << kv.first << ": " << kv.second << "\n";
    r << "Volte in cui il next hop della tabella IP NON era il migliore secondo Ant2 in quel momento\n"
         "(rotta installata fino a 5 s prima):\n";
    for (auto& kv : disaccordiIpAnt2)
        r << "  " << kv.first << ": " << kv.second << "\n";
    r << "\n";

    r << "== 5. Pacchetti dati scartati ==\n";
    r << "Scarti definitivi (nodo | motivo):\n";
    for (auto& kv : scartiDatiDefinitivi)
        r << "  " << kv.first << ": " << kv.second << "\n";
    r << "Ricezioni errate di singole copie (anche di nodi che ascoltavano soltanto):\n";
    for (auto& kv : scartiDatiCopie)
        r << "  " << kv.first << ": " << kv.second << "\n";
    std::map<std::string, long> causePersi;
    for (auto& kv : inViaggio)
        causePersi[kv.second.ultimaCausa.empty() ? "nessuno scarto osservato (ancora in coda o in volo a fine simulazione?)"
                                                 : kv.second.ultimaCausa]++;
    r << "Pacchetti entrati e mai usciti, per ultima causa osservata:\n";
    for (auto& kv : causePersi)
        r << "  " << kv.first << ": " << kv.second << "\n";
    r << "Scarti di pacchetti di controllo Ant2 (per motivo, solo conteggio):\n";
    for (auto& kv : scartiControllo)
        r << "  " << kv.first << ": " << kv.second << "\n";
    r << "\n";

    r << "== 6. Feromone 'di ritorno' creato dai pacchetti dati (+0.1 di handlePheromone) ==\n";
    long totRitorno = 0;
    for (auto& kv : vociRitornoPerNodo) {
        r << "  " << kv.first << ": " << kv.second << " voci\n";
        totRitorno += kv.second;
    }
    long usateInAndata = 0;
    for (auto& d : destinazioniRitorno)
        if (destinazioniAndata.count(d))
            usateInAndata++;
    r << "Voci totali: " << totRitorno << ", con valore iniziale sospetto: " << vociRitornoSospette << "\n";
    r << "Destinazioni di ritorno (sorgenti dei dati): " << destinazioniRitorno.size()
      << ", di cui usate come destinazione da qualche pacchetto dati: " << usateInAndata << "\n\n";

    r << "== 7. Topologia che cambia ==\n";
    r << "Spostamenti (teletrasporti) di droni osservati: " << spostamenti << "\n";
    long totHo = 0;
    for (auto& kv : handoverUe)
        totHo += kv.second;
    r << "UE con una cella: " << cellaUe.size() << ", handover totali: " << totHo << "\n";
    for (auto& kv : handoverUe)
        r << "  " << kv.first << ": " << kv.second << " handover\n";
    r << "\n";

    r << "== 8. Traffico X2 (SCTP fra gNB) inoltrato dai nodi Ant2 ==\n";
    for (auto& kv : pacchettiX2PerNodo)
        r << "  " << kv.first << ": " << kv.second << "\n";
}

} // namespace ant2
} // namespace inet
