//
// Involucro di protezione dei pacchetti dati degli utenti (traffico GTP-U
// gNB -> UPF) mentre attraversano la FANET.
//
// Il drone di ingresso (l'adh collegato al gNB da cui entra il pacchetto)
// cifra e autentica con AEAD tutto il contenuto IP (UDP + GTP-U + pacchetto
// dell'utente) e lo sostituisce con:
//
//   [intestazione IPv4 esterna, protocollo 253] [DatiM2] [contenuto cifrato]
//
// L'intestazione IPv4 esterna resta in chiaro (serve per l'instradamento) ma
// i suoi indirizzi sono autenticati (dati associati dell'AEAD). I droni
// intermedi inoltrano senza poter leggere ne' modificare il contenuto; la GCS
// collegata al core verifica, decifra e rimette il pacchetto originale.
//

import inet.common.INETDefs;
import inet.common.packet.chunk.Chunk;
import inet.networklayer.contract.ipv4.Ipv4Address;

namespace inet;

class DatiM2 extends FieldsChunk
{
    // --- In chiaro, autenticati (dati associati dell'AEAD) ---
    Ipv4Address ingresso;          // drone di ingresso: identifica la chiave usata
    uint64_t contatore;            // numero progressivo del drone: nonce e anti-replay
    uint8_t protocolloOriginale;   // protocollo IP del contenuto (17 = UDP)
    bool modellato;                // true: contenuto non serializzabile, cifrata una sua descrizione

    // --- Tag di autenticazione dell'AEAD (16 byte; 8 per TinyJAMBU) ---
    uint8_t tag[16];

    // --- Contenuto cifrato. La sua lunghezza in bit e' quella del chunk
    // EncryptedChunk che segue questo, quindi non e' contata qui.
    uint8_t cifrato[];

    // --- Metadati di simulazione, NON trasmessi: le etichette con l'istante
    // di creazione dei pacchetti (servono alle statistiche di ritardo delle
    // applicazioni e andrebbero perse quando il contenuto viene sostituito).
    double tempoCreazione[];
    int64_t tagInizio[];
    int64_t tagLunghezza[];
}
