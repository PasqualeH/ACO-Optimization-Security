// Ant2KeyAuthority.h
//
// APPROCCIO ALTERNATIVO al provisioning offline (vedi Ant2Crypto::loadGroupKey /
// loadOwnKeypair / loadFleetRoster). Qui le chiavi non vengono generate da uno
// strumento esterno prima della run: le genera questo modulo, DENTRO la
// simulazione, la prima volta che un nodo le richiede ("provisioning lazy").
//
// Modello di fiducia diverso e da dichiarare esplicitamente: si assume
// l'esistenza di un'autorita' centrale fidata (l'operatore della flotta) che
// genera e distribuisce le chiavi -- analogo a un server di fleet-management
// che emette certificati ad ogni drone al momento del provisioning reale.
//
// Vantaggio pratico: essendo nello stesso processo, non serve conoscere in
// anticipo gli indirizzi IP assegnati dal configuratore (vedi discussione):
// ogni nodo, nel proprio initialize(), chiede le chiavi passando il PROPRIO
// indirizzo nel momento stesso in cui lo conosce.

#ifndef __INET_ANT2KEYAUTHORITY_H
#define __INET_ANT2KEYAUTHORITY_H

#include <omnetpp.h>
#include <cstdint>
#include <vector>
#include <unordered_map>

using namespace omnetpp;

namespace inet {
namespace ant2 {

class Ant2KeyAuthority : public cSimpleModule
{
  public:
    // Chiamato da ogni nodo nel proprio initialize(), passando il proprio
    // indirizzo. Se e' la prima volta che si vede questo indirizzo, l'autorita'
    // genera al volo una coppia di chiavi Ed25519 per quel nodo (e, se non
    // esiste ancora, anche la chiave di gruppo Ascon, condivisa da tutti).
    // Riempie i tre buffer di output con le chiavi in chiaro, pronte per essere
    // caricate in un Ant2Crypto locale al nodo chiamante.
    // 'groupKeyLen' e' il numero di byte di chiave di gruppo richiesti dal
    // nodo chiamante, e dipende dall'algoritmo AEAD configurato (16 per
    // Ascon/AES-128, 24 per AES-192, 32 per AES-256/ChaCha20). L'autorita'
    // genera sempre 32 byte casuali una volta sola e ne restituisce il
    // prefisso richiesto, cosi' tutti i nodi condividono la stessa chiave.
    // Se due nodi chiedono lunghezze diverse la simulazione si ferma: e'
    // sintomo di un .ini incoerente (algoritmi diversi sullo stesso scenario).
    // 'signAlg' e' il valore numerico di ant2sign::Algorithm richiesto dal
    // nodo: determina il tipo di coppia di chiavi generata. Come per la chiave
    // di gruppo, tutti i nodi devono chiedere lo stesso algoritmo.
    void provisionNode(uint32_t address,
                        size_t groupKeyLen,
                        int signAlg,
                        std::vector<uint8_t>& outGroupKey,
                        std::vector<uint8_t>& outOwnPublicKey,
                        std::vector<uint8_t>& outOwnPrivateKey);

    // Chiamato da Ant2Crypto::verify() quando lavora in modalita' "autorita'
    // centrale": invece di consultare un roster caricato una volta da file,
    // chiede qui, in tempo reale, la chiave pubblica del mittente da verificare.
    bool lookupPublicKey(uint32_t address, std::vector<uint8_t>& outPublicKey) const;

    // Registra un indirizzo ALIAS come appartenente allo stesso nodo di
    // 'primaryAddress' (stessa identita', stessa chiave pubblica).
    // Serve perche' un nodo puo' avere piu' interfacce e quindi piu' indirizzi
    // IP (es. wlan verso la FANET e X2/PPP verso il proprio gNodeB): il
    // protocollo Ant2 invia messaggi usando l'uno o l'altro come srcAddress,
    // e senza questa mappatura i messaggi inviati con il secondo indirizzo
    // verrebbero scartati come provenienti da un mittente sconosciuto.
    void registerAlias(uint32_t alias, uint32_t primaryAddress);

    // Tutte le chiavi pubbliche associate a un indirizzo. Di norma una sola;
    // piu' di una quando lo stesso alias e' dichiarato da nodi diversi (le
    // tre GCS collegate al core annunciano tutte l'indirizzo della UPF).
    bool lookupPublicKeys(uint32_t address, std::vector<std::vector<uint8_t>>& outPublicKeys) const;

    // --- Protezione dei pacchetti dati degli utenti ---
    // Chiave madre dei dati: generata una volta, la conoscono solo l'autorita'
    // e i nodi del core (le GCS). Da essa si ricava la chiave di ogni drone di
    // ingresso: K_i = SHA-512("ANT2-DATI" | chiave madre | indirizzo_i), troncata
    // alla lunghezza richiesta dall'AEAD. Un drone riceve SOLO la propria K_i:
    // non puo' leggere ne' falsificare il traffico entrato da un altro drone.
    void deriveDataKey(uint32_t ingressAddress, size_t keyLen, std::vector<uint8_t>& outKey);

  protected:
    virtual void initialize(int stage) override;
    virtual int numInitStages() const override { return 1; }

  private:
    bool groupKeyGenerated = false;
    uint8_t groupKey[32] = {0};      // caso peggiore: AES-256 / ChaCha20
    size_t  groupKeyLenInUse = 0;    // lunghezza richiesta dal primo nodo
    int     signAlgInUse = -1;       // algoritmo di firma richiesto dal primo nodo

    std::unordered_map<uint32_t, std::vector<uint8_t>> publicKeys;   // indirizzo -> chiave pubblica (32B)
    std::unordered_map<uint32_t, std::vector<std::vector<uint8_t>>> extraAliasKeys;   // alias condivisi
    bool dataMasterGenerated = false;
    uint8_t dataMasterKey[32] = {0};
    std::unordered_map<uint32_t, std::vector<uint8_t>> privateKeys;  // indirizzo -> chiave privata (64B)
};

} // namespace ant2
} // namespace inet

#endif
