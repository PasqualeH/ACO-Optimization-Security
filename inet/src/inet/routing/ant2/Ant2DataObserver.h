// =============================================================================
// Ant2DataObserver.h
//
// OSSERVATORE DEI PACCHETTI DATI DEGLI UTENTI (solo lettura)
//
// Serve a verificare con la simulazione come viaggiano i pacchetti degli utenti
// a terra (VoIP e UDP) dentro la rete dei droni: da quale gNB entrano, quali
// droni attraversano, quale next hop sceglie il livello IP e con quale
// feromone, dove e perche' vengono persi, quando escono verso il core.
//
// PRINCIPIO: l'osservatore GUARDA, non modifica.
//   - si aggancia al livello IP dei nodi Ant2 (adh, gat, satellite) con un
//     hook Netfilter che restituisce sempre ACCEPT;
//   - si iscrive ai segnali gia' emessi da INET e Simu5G (pacchetti scartati,
//     spostamenti, cella servente degli UE);
//   - non programma eventi, non usa numeri casuali, non scrive variabili di
//     Ant2 (legge la tabella dei feromoni tramite "friend").
// I risultati della simulazione restano quindi gli stessi con l'osservatore
// acceso o spento.
//
// File prodotti nella cartella dei risultati (result-dir):
//   dati_hop_<config>_r<N>.csv        una riga per ogni inoltro di un pacchetto dati
//   dati_eventi_<config>_r<N>.csv     scarti, spostamenti, cambi di cella, feromone di ritorno
//   dati_riepilogo_<config>_r<N>.txt  riepilogo leggibile a fine simulazione
// =============================================================================

#ifndef __INET_ANT2DATAOBSERVER_H
#define __INET_ANT2DATAOBSERVER_H

#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "inet/common/INETDefs.h"
#include "inet/common/geometry/common/Coord.h"
#include "inet/common/packet/Packet.h"
#include "inet/networklayer/contract/IInterfaceTable.h"
#include "inet/networklayer/contract/INetfilter.h"
#include "inet/networklayer/contract/ipv4/Ipv4Address.h"

namespace inet {

class GlobalArp;

namespace ant2 {

class Ant2;

class INET_API Ant2DataObserver : public cSimpleModule, public cListener
{
  public:
    // Hook Netfilter registrato sul modulo IPv4 di un nodo Ant2.
    // Restituisce sempre ACCEPT: non cambia il destino del pacchetto.
    class NodeHook : public NetfilterBase::HookBase
    {
      public:
        Ant2DataObserver *obs = nullptr;
        cModule *node = nullptr;          // adh[i], gatN, satellite[i]
        IInterfaceTable *ift = nullptr;
        Ant2 *ant = nullptr;
        GlobalArp *arp = nullptr;
        INetfilter *ip = nullptr;

        virtual Result datagramPreRoutingHook(Packet *p) override { return obs->onPreRouting(this, p); }
        virtual Result datagramForwardHook(Packet *p) override { return obs->onForward(this, p); }
        virtual Result datagramPostRoutingHook(Packet *p) override { return ACCEPT; }
        virtual Result datagramLocalInHook(Packet *p) override { return ACCEPT; }
        virtual Result datagramLocalOutHook(Packet *p) override { return ACCEPT; }
    };

    enum Tipo { DATI, X2, CONTROLLO, ALTRO };

  protected:
    // --- parametri ---
    bool enabled = true;
    bool logHops = true;
    bool logControlDrops = false;
    std::vector<std::string> prefissiDati;

    // --- aggancio ---
    std::vector<NodeHook *> hooks;
    std::map<std::string, NodeHook *> hookPerNodo;
    simsignal_t servingCellSignal = -1;

    // --- file ---
    std::ofstream hopFile;
    std::ofstream eventFile;

    // --- nomi degli indirizzi ---
    std::map<uint32_t, std::string> nomeNodo;        // ip -> "adh[3]"
    std::map<uint32_t, std::string> nomeInterfaccia; // ip -> "adh[3]%wlan0"
    bool nomiCostruiti = false;
    std::string upfRisolto;       // indirizzo a cui i gNB fanno il tunnel (resolve("upf"))
    std::string upfAnnunciato;    // x2ppp_address di gat1 (annunciato nella FANET)

    // --- viaggio di ogni pacchetto dati nella FANET (chiave: treeId) ---
    struct Viaggio {
        simtime_t ingresso;
        int hop = 0;
        std::string gnb;
        std::string percorso;
        std::string ultimaCausa;  // ultimo scarto visto per questo pacchetto
    };
    std::map<long, Viaggio> inViaggio;

    // --- contatori ---
    std::map<std::string, long> entratiPerGnb;
    std::map<std::string, long> uscitiPerGnb;
    std::map<std::string, long> scartatiPrimaFanetPerGnb;  // es. coda PPP del gNB
    std::map<int, long> istogrammaHop;
    std::map<std::string, long> percorsi;
    double sommaRitardoFanet = 0;
    long nRitardoFanet = 0;
    std::map<std::string, long> usoNextHop;            // "adh[2] -> gat1"
    std::map<std::string, long> disaccordiIpAnt2;      // nodo -> volte in cui IP != migliore Ant2
    std::map<std::string, long> scartiDatiDefinitivi;  // "adh[2] | RETRY_LIMIT_REACHED"
    std::map<std::string, long> scartiDatiCopie;       // ricezioni errate (anche ascolto)
    std::map<std::string, long> scartiControllo;       // per motivo
    std::map<std::string, long> pacchettiX2PerNodo;
    std::map<std::string, long> vociRitornoPerNodo;
    long vociRitornoSospette = 0;
    std::set<std::string> vociRitornoViste;            // "nodo|dest|nh"
    std::set<std::string> destinazioniRitorno;         // ip delle sorgenti (gNB)
    std::set<std::string> destinazioniAndata;          // ip delle destinazioni usate dai dati
    std::map<std::string, Coord> ultimaPosizione;
    long spostamenti = 0;
    std::map<std::string, std::string> cellaUe;
    std::map<std::string, long> handoverUe;
    simtime_t ultimoDato = -1;
    long inoltriDati = 0;

  public:
    virtual ~Ant2DataObserver();

    INetfilter::IHook::Result onPreRouting(NodeHook *h, Packet *p);
    INetfilter::IHook::Result onForward(NodeHook *h, Packet *p);

  protected:
    virtual int numInitStages() const override { return NUM_INIT_STAGES; }
    virtual void initialize(int stage) override;
    virtual void handleMessage(cMessage *msg) override;
    virtual void finish() override;

    using cListener::receiveSignal;
    virtual void receiveSignal(cComponent *source, simsignal_t signalID, intval_t value, cObject *details) override;
    virtual void receiveSignal(cComponent *source, simsignal_t signalID, cObject *obj, cObject *details) override;

    // --- funzioni di supporto ---
    void agganciaNodi();
    void costruisciNomi();
    std::string nome(const Ipv4Address& a, bool conInterfaccia = false);
    std::string nomeDaStringa(const std::string& ip, bool conInterfaccia = false);
    Tipo tipoDaNome(const char *n) const;
    std::string nomeFile(const char *base, const char *estensione);
    cModule *nodoDi(cComponent *c) const;
    std::string gnbDaMacId(long id) const;
    std::string candidatiAnt2(NodeHook *h, const std::string& dest, const std::string& nhScelto,
                              double& ferScelto, std::string& migliore, double& ferMigliore, int& n);
    void scriviRiepilogo();
};

} // namespace ant2
} // namespace inet

#endif
