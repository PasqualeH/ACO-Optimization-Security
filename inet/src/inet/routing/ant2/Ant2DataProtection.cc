// Ant2DataProtection.cc
//
// Protezione dei pacchetti dati degli utenti mentre attraversano la FANET.
//
// Cosa viaggia senza protezione
// -----------------------------
// Il traffico degli utenti entra nella FANET dal gNB del drone (collegamento
// PPP gNB -> adh) come tunnel GTP-U verso la UPF:
//
//   [IPv4 gNB -> UPF][UDP porta 31][GTP-U][IPv4 UE -> server][UDP][dati]
//
// Tutto e' in chiaro: qualunque drone che inoltra (o che ascolta la radio)
// legge indirizzi degli utenti, porte e contenuto, e un drone compromesso puo'
// modificarli o iniettarne di nuovi senza che la UPF se ne accorga.
//
// Cosa fa questo file
// -------------------
// 1. Ingresso (adh che riceve il pacchetto dal PPP del proprio gNB):
//    il contenuto IP (UDP + GTP-U + pacchetto dell'utente) viene cifrato e
//    autenticato con AEAD e sostituito da
//
//      [IPv4 gNB -> UPF, protocollo 253][DatiM2][contenuto cifrato]
//
//    DatiM2 porta: drone di ingresso, contatore, protocollo originale, tag.
//    L'intestazione IPv4 esterna resta in chiaro (serve per l'instradamento),
//    ma sorgente e destinazione sono dati associati dell'AEAD: cambiarle
//    invalida il tag.
// 2. Inoltro: i droni intermedi instradano sull'intestazione esterna, come
//    prima. Non hanno la chiave: non leggono e non possono modificare senza
//    essere scoperti.
// 3. Uscita (GCS la cui rotta verso la destinazione esce da un'interfaccia
//    non radio, cioe' verso il core): verifica del tag, controllo anti-replay,
//    decifratura; il pacchetto originale prosegue verso la UPF. Se un
//    controllo fallisce il pacchetto viene scartato.
//
// Chiavi
// ------
// Una chiave per drone di ingresso: K_i = SHA-512("ANT2-DATI" | chiave madre |
// indirizzo_i), troncata alla lunghezza dell'AEAD. La chiave madre la
// conoscono solo l'autorita' e le GCS (dataCoreNode = true). Ogni drone riceve
// soltanto la propria K_i: un drone compromesso non legge il traffico entrato
// da altri droni e non puo' fingersi un altro drone di ingresso.
//
// Nonce: indirizzo del drone (4 byte) | contatore (8 byte) | "DATI" (4 byte).
// Il contatore non si ripete mai per lo stesso drone, quindi il nonce e' unico
// per ogni chiave. La GCS tiene per ogni drone una finestra di 64 contatori
// (come IPsec): un pacchetto gia' visto, o troppo vecchio, viene scartato.
//
// Rappresentazione in simulazione
// -------------------------------
// I byte cifrati sono quelli VERI del contenuto (serializzato con i
// serializzatori di INET e Simu5G): si cifrano e si decifrano davvero, e il
// tag li protegge davvero. Per non perdere gli oggetti C++ del pacchetto
// (che servono ai moduli successivi) il contenuto originale viaggia dentro un
// EncryptedChunk di INET: occupa sul canale la lunghezza del cifrato ma non e'
// leggibile dagli altri moduli. All'uscita, dopo la verifica, si controlla
// anche che il testo decifrato coincida byte per byte con quel contenuto.
// Se il contenuto non e' serializzabile (CRC "dichiarati" invece che
// calcolati, vedi omnetpp.ini) si cifra una sua descrizione testuale
// (DatiM2.modellato = true, scalare datiModellati): la protezione resta
// effettiva sul pacchetto, ma i byte cifrati non sono quelli del canale.

#include "inet/routing/ant2/Ant2.h"
#include "inet/routing/ant2/DatiM2_m.h"

#include "inet/common/MemoryOutputStream.h"
#include "inet/common/TimeTag_m.h"
#include "inet/common/checksum/TcpIpChecksum.h"
#include "inet/common/packet/chunk/EncryptedChunk.h"
#include "inet/common/packet/chunk/SequenceChunk.h"
#include "inet/linklayer/common/InterfaceTag_m.h"
#include "inet/transportlayer/udp/UdpHeader_m.h"

namespace inet {
namespace ant2 {

namespace {

void scriviIntero(std::vector<uint8_t>& v, uint64_t x, int byte)
{
    for (int i = byte - 1; i >= 0; i--)
        v.push_back((x >> (8 * i)) & 0xff);
}

void nonceDati(uint32_t ingresso, uint64_t contatore, uint8_t out[16])
{
    for (int i = 0; i < 4; i++)
        out[i] = (ingresso >> (8 * (3 - i))) & 0xff;
    for (int i = 0; i < 8; i++)
        out[4 + i] = (contatore >> (8 * (7 - i))) & 0xff;
    out[12] = 'D'; out[13] = 'A'; out[14] = 'T'; out[15] = 'I';
}

std::vector<uint8_t> datiAssociati(const Ipv4Header& ip, uint32_t ingresso, uint64_t contatore,
                                   uint8_t protocollo, bool modellato)
{
    std::vector<uint8_t> a;
    scriviIntero(a, ip.getSrcAddress().getInt(), 4);
    scriviIntero(a, ip.getDestAddress().getInt(), 4);
    scriviIntero(a, ingresso, 4);
    scriviIntero(a, contatore, 8);
    a.push_back(protocollo);
    a.push_back(modellato ? 1 : 0);
    return a;
}

// Byte del contenuto: quelli veri se serializzabile, altrimenti la sua
// descrizione testuale (vedi intestazione del file).
std::vector<uint8_t> bytesDelContenuto(const Ptr<const Chunk>& contenuto, bool& modellato)
{
    modellato = false;
    try {
        MemoryOutputStream stream;
        Chunk::serialize(stream, contenuto);
        return stream.getData();
    }
    catch (std::exception& e) {
        modellato = true;
        std::string d = contenuto->str();
        return std::vector<uint8_t>(d.begin(), d.end());
    }
}

void aggiornaCrc(const Ptr<Ipv4Header>& ip)
{
    if (ip->getCrcMode() != CRC_COMPUTED)
        return;   // CRC dichiarato: non serve calcolarlo
    ip->setCrc(0);
    MemoryOutputStream stream;
    Chunk::serialize(stream, ip);
    ip->setCrc(TcpIpChecksum::checksum(stream.getData()));
}

} // namespace

void Ant2::inizializzaProtezioneDati()
{
    if (!dataProtection)
        return;
    cModule *m = getSimulation()->getSystemModule()->getSubmodule(par("keyAuthorityName").stringValue());
    dataAuthority = dynamic_cast<ant2::Ant2KeyAuthority *>(m);
    if (dataAuthority == nullptr)
        throw cRuntimeError("Ant2: dataProtection = true richiede il modulo '%s' (Ant2KeyAuthority) nella rete",
                            par("keyAuthorityName").stringValue());
    if (!ant2aead::parseName(par("aeadAlgorithm").stdstringValue(), dataAead))
        throw cRuntimeError("Ant2: aeadAlgorithm '%s' non riconosciuto", par("aeadAlgorithm").stringValue());
    dataOwnAddress = interface80211ptr->getProtocolData<Ipv4InterfaceData>()->getIPAddress().getInt();
    // Ogni nodo che puo' fare da ingresso riceve SOLO la propria chiave.
    if (!dataCoreNode)
        dataAuthority->deriveDataKey(dataOwnAddress, ant2aead::keyLen(dataAead), dataOwnKey);
    EV_INFO << "Ant2: protezione dei dati attiva (" << ant2aead::name(dataAead)
            << (dataCoreNode ? ", nodo del core" : ", nodo di ingresso") << ")" << endl;
}

bool Ant2::interfacciaWireless(int interfaceId) const
{
    const NetworkInterface *ie = ift->findInterfaceById(interfaceId);
    return ie != nullptr && ie->isWireless();
}

void Ant2::scartaDato(Packet *datagram, const char *motivo)
{
    EV_WARN << "Ant2: pacchetto dati scartato (" << motivo << ")" << endl;
    PacketDropDetails details;
    details.setReason(OTHER_PACKET_DROP);
    emit(packetDroppedSignal, datagram, &details);
}

INetfilter::IHook::Result Ant2::gestisciDatiUtente(Packet *datagram)
{
    Ptr<const Ipv4Header> ip;
    try {
        ip = datagram->peekAtFront<Ipv4Header>();
    }
    catch (std::exception& e) {
        return INetfilter::IHook::ACCEPT;
    }
    auto ind = datagram->findTag<InterfaceInd>();
    bool daRadio = ind != nullptr && interfacciaWireless(ind->getInterfaceId());
    bool daCavo = ind != nullptr && !daRadio;

    // --- Pacchetto gia' protetto ---
    if ((int)ip->getProtocolId() == dataProtocolId) {
        if (!daRadio)
            return INetfilter::IHook::ACCEPT;
        Ipv4Route *r = rt->findBestMatchingRoute(ip->getDestAddress());
        bool uscita = r != nullptr && r->getInterface() != nullptr && !r->getInterface()->isWireless();
        if (uscita)
            return verificaDato(datagram);
        // inoltro: il nodo vede solo il contenuto cifrato
        if (dataSnoop)
            datiOpachi++;
        if (dataTamperProbability > 0 && uniform(0, 1) < dataTamperProbability)
            manomettiDato(datagram);
        return INetfilter::IHook::ACCEPT;
    }

    // --- Pacchetto in chiaro: e' traffico GTP-U degli utenti? ---
    if (ip->getProtocolId() != IP_PROT_UDP)
        return INetfilter::IHook::ACCEPT;
    Ptr<const UdpHeader> udp;
    try {
        // peekDataAt e non peekAt: nel pre-routing il pacchetto contiene ancora,
        // prima dell'intestazione IP, l'intestazione del livello di collegamento
        // (PPP o 802.11) gia' letta ma non tolta. peekAt conta dall'inizio del
        // contenuto e finirebbe nel punto sbagliato; peekDataAt conta da dove
        // inizia l'intestazione IP.
        udp = datagram->peekDataAt<UdpHeader>(ip->getChunkLength(), b(-1), Chunk::PF_ALLOW_NULLPTR);
    }
    catch (std::exception& e) {
        return INetfilter::IHook::ACCEPT;
    }
    if (udp == nullptr || (int)udp->getDestPort() != dataGtpPort)
        return INetfilter::IHook::ACCEPT;

    if (daCavo && dataProtection && !dataCoreNode) {
        proteggiDato(datagram);   // ingresso nella FANET dal proprio gNB
        return INetfilter::IHook::ACCEPT;
    }
    if (daRadio) {
        if (dataSnoop)
            datiLeggibili++;      // inoltrato in chiaro: il nodo lo puo' leggere
        if (dataProtection && dataCoreNode && dataRequireProtection) {
            Ipv4Route *r = rt->findBestMatchingRoute(ip->getDestAddress());
            if (r != nullptr && r->getInterface() != nullptr && !r->getInterface()->isWireless()) {
                // dati utente arrivati in chiaro dalla FANET: non autenticati
                datiRifiutatiInChiaro++;
                scartaDato(datagram, "dati in chiaro");
                return INetfilter::IHook::DROP;
            }
        }
    }
    return INetfilter::IHook::ACCEPT;
}

void Ant2::proteggiDato(Packet *datagram)
{
    // toglie le intestazioni del livello di collegamento gia' lette (vedi
    // gestisciDatiUtente): da qui il contenuto inizia con l'intestazione IP
    datagram->trim();
    auto ip = datagram->removeAtFront<Ipv4Header>();
    b lunghezza = datagram->getDataLength();
    auto contenuto = datagram->peekData();

    // etichette con l'istante di creazione (statistiche di ritardo delle app)
    std::vector<double> tempi;
    std::vector<int64_t> inizi, lunghezze;
    datagram->mapAllRegionTags<CreationTimeTag>(b(0), lunghezza,
        [&](b inizio, b lung, const Ptr<const CreationTimeTag>& t) {
            tempi.push_back(t->getCreationTime().dbl());
            inizi.push_back(inizio.get());
            lunghezze.push_back(lung.get());
        });

    bool modellato = false;
    std::vector<uint8_t> chiaro = bytesDelContenuto(contenuto, modellato);
    if (modellato)
        datiModellati++;

    dataCounter++;
    uint8_t protocollo = (uint8_t)ip->getProtocolId();
    uint8_t nonce[16];
    nonceDati(dataOwnAddress, dataCounter, nonce);
    std::vector<uint8_t> aad = datiAssociati(*ip, dataOwnAddress, dataCounter, protocollo, modellato);
    std::vector<uint8_t> cifrato(chiaro.size());
    uint8_t tag[ant2aead::MAX_TAG_LEN] = {0};
    if (!ant2aead::encrypt(dataAead, dataOwnKey.data(), nonce, aad.data(), aad.size(),
                           chiaro.data(), chiaro.size(), cifrato.data(), tag))
        throw cRuntimeError("Ant2: cifratura dei dati fallita");

    auto d = makeShared<DatiM2>();
    d->setIngresso(Ipv4Address(dataOwnAddress));
    d->setContatore(dataCounter);
    d->setProtocolloOriginale(protocollo);
    d->setModellato(modellato);
    for (int i = 0; i < ant2aead::tagLen(dataAead); i++)
        d->setTag(i, tag[i]);
    d->setCifratoArraySize(cifrato.size());
    for (size_t i = 0; i < cifrato.size(); i++)
        d->setCifrato(i, cifrato[i]);
    d->setTempoCreazioneArraySize(tempi.size());
    d->setTagInizioArraySize(tempi.size());
    d->setTagLunghezzaArraySize(tempi.size());
    for (size_t i = 0; i < tempi.size(); i++) {
        d->setTempoCreazione(i, tempi[i]);
        d->setTagInizio(i, inizi[i]);
        d->setTagLunghezza(i, lunghezze[i]);
    }
    // sul canale: ingresso 4 B + contatore 8 B + protocollo 1 B + tag
    d->setChunkLength(B(13 + ant2aead::tagLen(dataAead)));

    datagram->eraseAll();
    datagram->insertAtBack(d);
    datagram->insertAtBack(makeShared<EncryptedChunk>(constPtrCast<Chunk>(contenuto), lunghezza));

    ip->setProtocolId((IpProtocolId)dataProtocolId);
    ip->setTotalLengthField(B(ip->getChunkLength() + datagram->getDataLength()));
    aggiornaCrc(ip);
    datagram->insertAtFront(ip);
    datiProtetti++;
}

INetfilter::IHook::Result Ant2::verificaDato(Packet *datagram)
{
    // toglie le intestazioni del livello di collegamento gia' lette (vedi
    // gestisciDatiUtente): da qui il contenuto inizia con l'intestazione IP
    datagram->trim();
    auto ip = datagram->removeAtFront<Ipv4Header>();
    auto d = datagram->removeAtFront<DatiM2>();
    Ptr<const EncryptedChunk> involucro = dynamicPtrCast<const EncryptedChunk>(datagram->peekData());
    if (involucro == nullptr) {
        auto seq = dynamicPtrCast<const SequenceChunk>(datagram->peekData());
        if (seq != nullptr && seq->getChunks().size() == 1)
            involucro = dynamicPtrCast<const EncryptedChunk>(seq->getChunks().front());
    }
    // si rimette tutto com'era prima di decidere (serve per lo scarto)
    auto rimetti = [&]() {
        datagram->insertAtFront(d);
        datagram->insertAtFront(ip);
    };

    if (!dataCoreNode || dataAuthority == nullptr) {
        datiRifiutatiChiave++;
        rimetti();
        scartaDato(datagram, "nessuna chiave per decifrare");
        return INetfilter::IHook::DROP;
    }
    if (involucro == nullptr) {
        datiRifiutatiIncoerenti++;
        rimetti();
        scartaDato(datagram, "contenuto non riconosciuto");
        return INetfilter::IHook::DROP;
    }

    uint32_t ingresso = d->getIngresso().getInt();
    uint64_t contatore = d->getContatore();
    auto k = dataKeyCache.find(ingresso);
    if (k == dataKeyCache.end()) {
        std::vector<uint8_t> chiave;
        dataAuthority->deriveDataKey(ingresso, ant2aead::keyLen(dataAead), chiave);
        k = dataKeyCache.emplace(ingresso, chiave).first;
    }

    // 1) autenticita' e integrita' (tag AEAD)
    uint8_t nonce[16];
    nonceDati(ingresso, contatore, nonce);
    std::vector<uint8_t> aad = datiAssociati(*ip, ingresso, contatore, d->getProtocolloOriginale(), d->getModellato());
    std::vector<uint8_t> cifrato(d->getCifratoArraySize());
    for (size_t i = 0; i < cifrato.size(); i++)
        cifrato[i] = d->getCifrato(i);
    uint8_t tag[ant2aead::MAX_TAG_LEN] = {0};
    for (int i = 0; i < ant2aead::tagLen(dataAead); i++)
        tag[i] = d->getTag(i);
    std::vector<uint8_t> chiaro(cifrato.size());
    if (!ant2aead::decrypt(dataAead, k->second.data(), nonce, aad.data(), aad.size(),
                           cifrato.data(), cifrato.size(), tag, chiaro.data())) {
        datiRifiutatiTag++;
        rimetti();
        scartaDato(datagram, "tag non valido: pacchetto manomesso o non autentico");
        return INetfilter::IHook::DROP;
    }

    // 2) ripetizioni: finestra di 64 contatori per drone di ingresso
    FinestraReplay& f = dataReplay[ingresso];
    if (contatore > f.massimo) {
        uint64_t salto = contatore - f.massimo;
        f.bitmap = salto >= 64 ? 0 : (f.bitmap << salto);
        f.bitmap |= 1;
        f.massimo = contatore;
    }
    else {
        uint64_t distanza = f.massimo - contatore;
        if (distanza >= 64 || ((f.bitmap >> distanza) & 1)) {
            datiRifiutatiReplay++;
            rimetti();
            scartaDato(datagram, "pacchetto ripetuto o troppo vecchio");
            return INetfilter::IHook::DROP;
        }
        f.bitmap |= (uint64_t)1 << distanza;
    }

    // 3) il testo decifrato deve coincidere con il contenuto trasportato
    const Ptr<Chunk>& originale = involucro->getChunk();
    bool modellato = false;
    std::vector<uint8_t> atteso = bytesDelContenuto(originale, modellato);
    if (modellato != d->getModellato() || atteso != chiaro) {
        datiRifiutatiIncoerenti++;
        rimetti();
        scartaDato(datagram, "contenuto decifrato diverso da quello trasportato");
        return INetfilter::IHook::DROP;
    }

    // 4) si rimette il pacchetto originale
    datagram->eraseAll();
    datagram->insertAtBack(originale);
    for (size_t i = 0; i < d->getTempoCreazioneArraySize(); i++) {
        auto t = datagram->addRegionTag<CreationTimeTag>(b(d->getTagInizio(i)), b(d->getTagLunghezza(i)));
        t->setCreationTime(d->getTempoCreazione(i));
    }
    ip->setProtocolId((IpProtocolId)d->getProtocolloOriginale());
    ip->setTotalLengthField(B(ip->getChunkLength() + datagram->getDataLength()));
    aggiornaCrc(ip);
    datagram->insertAtFront(ip);
    datiVerificati++;
    return INetfilter::IHook::ACCEPT;
}

// Nodo malevolo (solo per le prove): cambia un bit del contenuto cifrato del
// pacchetto che sta inoltrando. Senza la chiave non puo' ricalcolare il tag,
// quindi la GCS se ne accorge e scarta il pacchetto.
void Ant2::manomettiDato(Packet *datagram)
{
    // toglie le intestazioni del livello di collegamento gia' lette (vedi
    // gestisciDatiUtente): da qui il contenuto inizia con l'intestazione IP
    datagram->trim();
    auto ip = datagram->removeAtFront<Ipv4Header>();
    auto d = datagram->removeAtFront<DatiM2>();
    if (d->getCifratoArraySize() > 0) {
        size_t i = intuniform(0, d->getCifratoArraySize() - 1);
        d->setCifrato(i, d->getCifrato(i) ^ 0x01);
        datiManomessi++;
    }
    datagram->insertAtFront(d);
    datagram->insertAtFront(ip);
}

void Ant2::registraScalariDati()
{
    if (!dataProtection && !dataSnoop && dataTamperProbability <= 0)
        return;
    recordScalar("datiProtetti", datiProtetti);                    // ingresso: pacchetti cifrati
    recordScalar("datiVerificati", datiVerificati);                // GCS: verificati e decifrati
    recordScalar("datiModellati", datiModellati);                  // ingresso: contenuto non serializzabile
    recordScalar("datiRifiutatiTag", datiRifiutatiTag);            // GCS: tag non valido
    recordScalar("datiRifiutatiReplay", datiRifiutatiReplay);      // GCS: ripetuti
    recordScalar("datiRifiutatiChiave", datiRifiutatiChiave);      // uscita senza chiave
    recordScalar("datiRifiutatiIncoerenti", datiRifiutatiIncoerenti);
    recordScalar("datiRifiutatiInChiaro", datiRifiutatiInChiaro);  // GCS: arrivati senza protezione
    recordScalar("datiLeggibili", datiLeggibili);                  // ascolto: dati inoltrati in chiaro
    recordScalar("datiOpachi", datiOpachi);                        // ascolto: dati inoltrati cifrati
    recordScalar("datiManomessi", datiManomessi);                  // attaccante: dati modificati
}

} // namespace ant2
} // namespace inet
