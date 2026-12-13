//
// Ant2DataObserver: osservatore in sola lettura del percorso dei pacchetti
// dati degli utenti (VoIP e UDP) nella FANET. Vedi Ant2DataObserver.h.
//
// Va messo come PRIMO sottomodulo della rete, cosi' si iscrive ai segnali
// prima che gli UE emettano la cella servente iniziale.
//

package inet.routing.ant2;

simple Ant2DataObserver
{
    parameters:
        @class("ant2::Ant2DataObserver");
        @display("i=block/cogwheel");
        // spento di default: si accende solo nelle configurazioni di verifica
        bool enabled = default(false);
        // una riga per ogni inoltro di un pacchetto dati (file grande ma utile)
        bool logHops = default(true);
        // scrive nel file eventi anche gli scarti dei pacchetti di controllo Ant2
        bool logControlDrops = default(false);
        // prefissi dei nomi dei pacchetti degli utenti (SimpleVoipSender, UdpBasicApp)
        string dataNamePrefixes = default("VoIP UdpBasicAppData");
}
