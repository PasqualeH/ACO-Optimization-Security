//
// Ant2Trust.cc
//
// Innesto della metrica di fiducia nel protocollo. La logica sta in
// Ant2TrustCheck.h, qui ci sono soltanto il collegamento con le sette regole, la
// chiusura periodica della finestra e il registro.
//
// LA CHIAVE E' IL NOME DEL NODO, NON L'INDIRIZZO
// Ogni nodo possiede piu' indirizzi: la radio del cluster, la radio di dorsale e
// il collegamento X2. Lo stesso drone osservato attraverso due interfacce
// diverse comparirebbe come due droni distinti, e la sua fiducia si dividerebbe
// in due conti separati, ciascuno con meno campioni della soglia. E' lo stesso
// inganno che aveva prodotto migliaia di falsi positivi nella regola 6 sugli hop
// e che aveva reso inefficace il filtro per cluster nel bollettino delle
// impronte: qui si usa il nome dall'inizio.
//
#include "inet/routing/ant2/Ant2.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <vector>

namespace inet {
namespace ant2 {

using namespace ant2trust;

// ---------------------------------------------------------------------------
// Registro
// ---------------------------------------------------------------------------

std::ofstream& Ant2::trustLogFile()
{
    // Il file va riaperto quando cambia la run: OMNeT++ puo' eseguire piu' run
    // nello stesso processo, e una variabile static verrebbe inizializzata una
    // volta sola, facendo confluire tutte le esecuzioni nello stesso file. Serve
    // in particolare alle campagne che fanno variare il Delta con una variabile
    // di iterazione.
    static std::ofstream log;
    static int runAperta = -1;
    int runCorrente = getEnvir()->getConfigEx()->getActiveRunNumber();
    if (runAperta != runCorrente) {
        if (log.is_open())
            log.close();
        log.open(nomeFileRun("ant2_fiducia", ".log"), std::ios::out | std::ios::trunc);
        runAperta = runCorrente;
        log << "# Metrica di fiducia: una riga per ogni finestra chiusa che ha mosso la fiducia.\n";
        log << "#\n";
        log << "# tempo  osservatore  osservato  R  fiducia_prima -> fiducia_dopo  [per regola: R(T)]\n";
        log << "#\n";
        log << "# R e' la media pesata, sulle regole che hanno raccolto abbastanza campioni,\n";
        log << "# della frazione di controlli in cui il drone ha mentito, pesata per quanto ha\n";
        log << "# mentito. Fra parentesi, per ogni regola usata, il suo R e il numero di\n";
        log << "# controlli concludenti su cui e' calcolato.\n";
        log << "#\n";
        log << "# Esempi:  grep adh.7. ant2_fiducia*.log      tail -40 ant2_fiducia*.log\n";
    }
    return log;
}

// ---------------------------------------------------------------------------
// Alimentazione dalle sette regole
// ---------------------------------------------------------------------------

void Ant2::trustNota(const std::string& nome, int regola, bool concludente, bool violato,
                     double gravita)
{
    if (!trustEnabled || nome.empty())
        return;
    // Non si tiene la fiducia di se stessi.
    if (nome == getContainingNode(this)->getFullName())
        return;
    auto it = trustStato.find(nome);
    if (it == trustStato.end()) {
        StatoFiducia nuovo;
        nuovo.fiducia = trustParams.fiduciaIniziale;
        nuovo.minima = trustParams.fiduciaIniziale;
        it = trustStato.emplace(nome, nuovo).first;
    }
    notaEsito(it->second, regola, concludente, violato, gravita, trustParams);
}

// Versione comoda per i punti in cui si ha l'indirizzo e non il nome.
void Ant2::trustNotaAddr(const Ipv4Address& src, int regola, bool concludente, bool violato,
                         double gravita)
{
    if (!trustEnabled)
        return;
    trustNota(scenNomeDi(src), regola, concludente, violato, gravita);
}

// ---------------------------------------------------------------------------
// Fiducia di un drone
// ---------------------------------------------------------------------------

double Ant2::fiduciaDi(const std::string& nome) const
{
    if (!trustEnabled || nome.empty())
        return 1.0;
    auto it = trustStato.find(nome);
    // Un drone di cui non si sa nulla e' considerato affidabile: non si penalizza
    // chi non si e' ancora avuto occasione di controllare.
    return it == trustStato.end() ? trustParams.fiduciaIniziale : it->second.fiducia;
}

double Ant2::fiduciaDiAddr(const Ipv4Address& src) const
{
    if (!trustEnabled)
        return 1.0;
    return fiduciaDi(scenNomeDi(src));
}

// ---------------------------------------------------------------------------
// Chiusura della finestra
//
// Ogni trustWindowS secondi si chiudono tutte le finestre aperte: per ogni drone
// osservato si calcola R e si muove la fiducia. Le finestre non informative, cioe'
// quelle in cui nessuna regola ha raccolto almeno minCampioni controlli
// concludenti, lasciano la fiducia dov'era e non vengono registrate.
// ---------------------------------------------------------------------------

void Ant2::chiudiFinestreFiducia(const bool *chiude)
{
    if (!trustEnabled)
        return;
    const std::string io = getContainingNode(this)->getFullName();

    for (auto& kv : trustStato) {
        EsitoFinestra e = chiudiFinestra(kv.second, trustParams, chiude);
        trustFinestre++;
        if (!e.informativa) {
            trustFinestreVuote++;
            continue;
        }
        if (e.punita) trustPunizioni++;
        if (e.premiata) trustPremi++;

        std::ostringstream riga;
        riga << "  R " << std::fixed << std::setprecision(4) << e.r
             << "  fiducia " << std::setprecision(4) << e.fiduciaPrima
             << " -> " << e.fiduciaDopo
             << "  [" << e.regoleUsate << " regole:";
        for (int i = 0; i < R_NUMERO; i++)
            if (e.usata[i])
                riga << " " << nomeRegola(i) << " " << std::setprecision(3) << e.rRegola[i]
                     << "(" << e.tRegola[i] << ")";
        riga << "]";

        if (trustLogAll || e.punita)
            trustLogFile() << simTime() << "  " << io << "  " << kv.first << riga.str() << "\n";
        if (e.punita)
            EV_WARN << "Ant2/fiducia: " << io << " abbassa la fiducia di " << kv.first
                    << " a " << e.fiduciaDopo << " (R " << e.r << ")" << endl;
    }
    if (trustLogFile().good())
        trustLogFile().flush();
}

// ---------------------------------------------------------------------------
// Riepilogo a fine simulazione
// ---------------------------------------------------------------------------

void Ant2::trustFinish()
{
    if (!trustEnabled)
        return;
    trustLogFile();   // il file esiste anche quando nessuna finestra ha punito

    recordScalar("fiduciaFinestre", trustFinestre);
    recordScalar("fiduciaFinestreNonInformative", trustFinestreVuote);
    recordScalar("fiduciaPunizioni", trustPunizioni);
    recordScalar("fiduciaPremi", trustPremi);

    // Riepilogo per drone osservato: una riga per nodo, come per le altre regole,
    // cosi' gli script di misura lo leggono con la stessa logica.
    static std::ofstream rie;
    static int rieRun = -1;
    int runCorrente = getEnvir()->getConfigEx()->getActiveRunNumber();
    if (rieRun != runCorrente) {
        if (rie.is_open())
            rie.close();
        rie.open(nomeFileRun("ant2_fiducia_riepilogo", ".txt"), std::ios::out | std::ios::trunc);
        rieRun = runCorrente;
        rie << "# Fiducia finale verso ogni drone osservato, vista da ogni osservatore.\n";
        rie << "# drone  fiducia_finale  fiducia_minima  controlli_concludenti  somma_gravita"
               "  finestre  punizioni  premi  non_informative  osservatore\n";
    }
    const std::string io = getContainingNode(this)->getFullName();
    std::vector<std::string> nomi;
    for (auto& kv : trustStato)
        nomi.push_back(kv.first);
    std::sort(nomi.begin(), nomi.end());
    for (auto& n : nomi) {
        const StatoFiducia& s = trustStato[n];
        rie << n << "  " << std::fixed << std::setprecision(4) << s.fiducia
            << "  " << s.minima
            << "  " << s.concludentiTotali
            << "  " << std::setprecision(2) << s.gravitaTotale
            << "  " << s.finestre << "  " << s.punizioni << "  " << s.premi
            << "  " << s.nonInformative
            << "  " << io << "\n";
    }
    rie.flush();
}

}  // namespace ant2
}  // namespace inet
