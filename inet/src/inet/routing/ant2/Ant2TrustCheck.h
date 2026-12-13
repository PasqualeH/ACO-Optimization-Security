//
// Ant2TrustCheck.h
//
// Metrica di fiducia: trasforma gli esiti delle sette regole in un numero fra 0
// e 1 per ogni drone osservato, e lo usa come fattore nel punteggio di
// reclutamento.
//
// Scritto come logica pura, senza dipendenze da OMNeT++ o da INET, cosi' la
// stessa funzione usata dal protocollo puo' essere verificata dai test
// automatici in test_metrica_fiducia.cc.
//
// COME SI MISURA QUANTO UN DRONE MENTE
// Ogni nodo tiene, per ogni drone che osserva e per ogni regola, due numeri
// riferiti alla finestra temporale corrente:
//
//   T  i controlli CONCLUDENTI, cioe' superati piu' violati. I dubbi e i non
//      applicabili restano fuori: un dubbio e' assenza di prova, e far entrare
//      le assenze di prova nel denominatore vorrebbe dire ridurre la punizione
//      di chi riesce a rendersi meno verificabile.
//   W  la somma delle GRAVITA' delle violazioni certe.
//
// Il rapporto R = W/T e' quindi la frazione di controlli in cui il drone ha
// mentito, pesata per quanto ha mentito. Vale 0 per un drone sempre onesto e si
// avvicina a 1 per un drone che mente su ogni controllo in modo massimo.
//
// La gravita' non e' un parametro inventato: dove la bugia e' graduabile, la
// misura la regola stessa. Sugli hop e' la frazione di feromone rubata, cioe'
// 1 meno il rapporto fra gli hop dichiarati e il minimo possibile; sull'energia
// e' la frazione del calo obbligatorio che il drone non ha dichiarato. Dove la
// bugia non e' graduabile — una posizione incompatibile con il reclutamento, una
// disponibilita' dichiarata mentre si e' impegnati, due valori diversi per la
// stessa lettura — la gravita' vale 1, e la gradazione la porta il NUMERO di
// violazioni: con il riferimento ad ancora un drone che mente viene preso a ogni
// messaggio finche' mente, quindi il rapporto misura da se' la durata della
// bugia.
//
// IL FONDO DI GRAVITA'
// Una violazione certa con gravita' zero esiste: dichiarare PIU' hop del vero
// non ruba feromone, lo regala. Contarla con gravita' zero aprirebbe pero' un
// varco: il drone aggiungerebbe T al denominatore senza aggiungere W, e potrebbe
// annacquare le proprie bugie redditizie producendo molte bugie innocue. Per
// questo ogni violazione certa pesa almeno gravitaMinima: una bugia scoperta
// resta una bugia, anche quando quella particolare bugia non conveniva.
//
// LA SOGLIA DI CAMPIONI
// Una regola entra nel calcolo solo se nella finestra ha raccolto almeno
// minCampioni controlli concludenti. Serve perche' le sette regole hanno
// frequenze molto diverse: nelle misure sullo scenario finale gli hop danno 459
// controlli per coppia osservatore-drone, l'energia 37, la posizione 34, la
// disponibilita' 34, l'impronta 18, mentre il falso aiuto e la banda ne danno
// circa uno. Un rapporto calcolato su uno o due campioni non dice niente, e
// senza soglia una singola violazione su un singolo controllo darebbe R = 1,
// cioe' la punizione massima.
//
// Se NESSUNA regola raggiunge la soglia, la finestra e' dichiarata non
// informativa e la fiducia resta quella di prima. Non sapere non e' ne' colpa ne'
// merito, e il caso e' reale: su posizione e falso aiuto solo sette od otto droni
// su quindici producono controlli in centoventi secondi, perche' quelle regole
// si attivano solo su chi viene reclutato.
//
// COME SI AGGIORNA LA FIDUCIA
// Alla chiusura di ogni finestra gli R delle regole informative vengono
// combinati in una media pesata, e il risultato muove la fiducia:
//
//   punizione (R > 0):  T <- T * (1 - rhoPunizione * R)
//   premio    (R = 0):  T <- T + rhoPremio * (1 - T)
//
// Le due formule dicono la stessa cosa: muoviti verso il tuo limite di una
// frazione della distanza che ti resta. La punizione si avvicina a zero senza
// arrivarci, il premio si avvicina a uno senza superarlo, quindi la fiducia
// resta dentro l'intervallo senza bisogno di tagli arbitrari, e due parametri
// bastano a descrivere tutto il comportamento. Il loro rapporto dice quanto e'
// piu' facile perdere la fiducia che riguadagnarla, ed e' una scelta di progetto
// da dichiarare, non un numero nascosto.
//
// Che la fiducia non arrivi mai esattamente a zero serve a una cosa concreta:
// siccome moltiplica il punteggio di reclutamento, un drone con fiducia nulla
// avrebbe punteggio nullo, e se fosse l'unico candidato rimasto il reclutamento
// non avrebbe piu' un vincitore. Cosi' invece la rete degrada ma non si blocca.
//
// La formula del premio proposta inizialmente, T + (1-R)/T, e' stata scartata
// perche' non limitata — con T = 1 e R = 0 da' 2 — e perche' dividendo per la
// fiducia precedente rende il premio TANTO PIU' GRANDE quanto piu' bassa e' la
// fiducia, cioe' fa risalire in fretta proprio chi e' stato appena punito.
//
#ifndef __INET_ANT2TRUSTCHECK_H
#define __INET_ANT2TRUSTCHECK_H

#include <cstddef>
#include <string>
#include <vector>

namespace ant2trust {

/** Le sette regole, nell'ordine in cui compaiono nei registri. */
enum Regola {
    R_ENERGIA = 0,       // regola 1
    R_POSIZIONE,         // regola 2
    R_DISPONIBILITA,     // regola 3
    R_AIUTO,             // regola 4
    R_BANDA,             // regola 5
    R_IMPRONTA,          // regola 0
    R_HOP,               // regola 6
    R_NUMERO
};

inline const char *nomeRegola(int r)
{
    switch (r) {
        case R_ENERGIA: return "energia";
        case R_POSIZIONE: return "posizione";
        case R_DISPONIBILITA: return "disponibilita";
        case R_AIUTO: return "aiuto";
        case R_BANDA: return "banda";
        case R_IMPRONTA: return "impronta";
        case R_HOP: return "hop";
        default: return "?";
    }
}

/**
 * Come si combinano gli R delle singole regole in un unico R.
 *
 * MEDIA           media pesata. Sembra la scelta naturale ma punisce chi mente
 *                 su una dimensione sola dividendo per il numero di dimensioni
 *                 su cui e' onesto: un drone che mente solo sull'energia, con
 *                 cinque regole informative, vede il proprio R diviso per cinque.
 *                 Nelle misure un attaccante che mente in ogni messaggio otteneva
 *                 R = 0,05.
 * INDIPENDENTI    1 - prodotto di (1 - R di ogni regola). E' la combinazione di
 *                 prove indipendenti: vale esattamente R quando una sola regola
 *                 accusa, cresce quando piu' regole concordano, resta fra 0 e 1
 *                 per costruzione. Non premia l'onesta' sulle dimensioni su cui
 *                 non si e' mentito, e non moltiplica la punizione come farebbe
 *                 una somma.
 * MASSIMO         il piu' grande fra gli R: un drone e' inaffidabile quanto la
 *                 prova piu' grave contro di lui. Il piu' semplice da spiegare e
 *                 il piu' severo, ma anche il piu' esposto a un singolo falso
 *                 positivo, perche' una sola regola sbagliata determina da sola
 *                 il verdetto.
 * PESATA          media delle R con il peso di ogni regola proporzionale alle
 *                 VIOLAZIONI che quella regola ha trovato, cioe' alla sua W.
 *                 Risolve il difetto della media semplice: una regola che non ha
 *                 trovato niente ha peso zero ed esce dal conto invece di
 *                 diluire chi ha trovato la bugia. Quando una sola regola accusa
 *                 il risultato e' esattamente la sua R, cioe' lo stesso valore
 *                 che da' INDIPENDENTI; le due formule differiscono solo quando
 *                 due o piu' regole accusano insieme, dove la pesata e' piu'
 *                 prudente perche' media invece di sommare le prove.
 */
enum class Combinazione { MEDIA, INDIPENDENTI, MASSIMO, PESATA };

/**
 * Come la R combinata muove la fiducia.
 *
 * MOLTIPLICATIVA  punizione T <- T * (1 - rhoPunizione * R)
 *                 premio    T <- T + rhoPremio * (1 - T)
 *                 Ogni passo percorre una frazione della distanza dal proprio
 *                 limite, quindi la fiducia resta dentro (0,1) senza tagli e non
 *                 raggiunge mai gli estremi.
 * ADDITIVA        punizione T <- max(0, T - R)
 *                 premio    T <- min(1, T + (1 - R) / T)
 *                 I limiti sono imposti dal taglio, quindi la fiducia PUO'
 *                 valere esattamente 0 ed esattamente 1.
 *
 *                 Attenzione a come si comporta il premio, che va saputo prima
 *                 di leggere i risultati: la quantita' T + 1/T ha minimo 2 su
 *                 tutto (0,1], quindi con R = 0 il premio sfora sempre e il
 *                 taglio riporta la fiducia a 1 da qualunque valore. Una sola
 *                 finestra senza violazioni annulla qualunque punizione
 *                 precedente, anche partendo da 0,05. La dinamica che ne risulta
 *                 e' punizione violenta e perdono immediato, e la fiducia conta
 *                 solo per i reclutamenti che cadono nella finestra subito
 *                 successiva a una violazione.
 *
 *                 Con T = 0 il premio dividerebbe per zero: lo decide
 *                 zeroAssorbente. Vero significa che una fiducia azzerata resta
 *                 azzerata; falso significa prendere la formula alla lettera,
 *                 dove la divisione per zero da' infinito e il taglio porta la
 *                 fiducia da 0 a 1 in un passo.
 */
enum class Aggiornamento { MOLTIPLICATIVA, ADDITIVA };

struct TrustParams
{
    Combinazione combinazione = Combinazione::INDIPENDENTI;
    Aggiornamento aggiornamento = Aggiornamento::MOLTIPLICATIVA;
    bool zeroAssorbente = true;     // solo per ADDITIVA: una fiducia azzerata resta azzerata
    double fiduciaIniziale = 1.0;   // ogni drone parte considerato affidabile
    int minCampioni = 5;            // controlli concludenti perche' una regola conti
    // Soglia per singola regola: zero significa "usa minCampioni".
    //
    // Serve perche' due regole sono BINARIE per costruzione e non potrebbero mai
    // superare una soglia pensata per le regole graduate. Il controllo sulla
    // banda confronta la banda massima dichiarata adesso con la prima mai
    // dichiarata, e la prima dichiarazione esiste una volta sola: il controllo e'
    // concludente una volta nella vita del nodo. Il falso aiuto nasce da una
    // richiesta firmata, e di richieste ce ne sono poche per scenario.
    //
    // Sottoporle alla soglia di cinque campioni le scartava sempre, e con esse
    // la prova piu' pesante contro l'attaccante che falsifica le metriche:
    // nelle misure la sua bugia sulla banda, che e' quella che gli fa vincere i
    // reclutamenti, contribuiva ZERO alla fiducia. Con soglia 1 una violazione
    // certa su quelle regole conta per quello che e', cioe' una bugia dimostrata.
    //
    // La punizione resta proporzionata da se': siccome il controllo e'
    // concludente una volta sola, la regola porta R = 1 in UNA finestra e poi
    // torna fuori dal calcolo, quindi la fiducia riceve una botta secca nel
    // momento in cui la bugia viene provata e poi recupera gradualmente se il
    // drone non viene piu' colto.
    int minCampioniRegola[R_NUMERO] = {0, 0, 0, 0, 0, 0, 0};
    double gravitaMinima = 0.25;    // fondo di gravita' per ogni violazione certa
    double rhoPunizione = 0.5;      // quanta della distanza da zero si percorre
    double rhoPremio = 0.1;         // quanta della distanza da uno si percorre
    // Peso di ogni regola nella media. Uguali per difetto: pesi diversi vanno
    // ricavati dal vantaggio che ogni bugia procura nel reclutamento, e quella
    // misura si fa sul protocollo con i pesi del punteggio gia' corretti.
    double peso[R_NUMERO] = {1, 1, 1, 1, 1, 1, 1};
};

/** I due numeri della finestra corrente, per una regola. */
struct ContoRegola
{
    long t = 0;       // controlli concludenti
    double w = 0;     // somma delle gravita' delle violazioni certe
};

/** Stato della fiducia verso un drone osservato. */
struct StatoFiducia
{
    double fiducia = 1.0;
    ContoRegola conto[R_NUMERO];
    // Riepilogo di tutta la simulazione, per il registro.
    long finestre = 0, punizioni = 0, premi = 0, nonInformative = 0;
    double minima = 1.0;
    long concludentiTotali = 0;
    double gravitaTotale = 0;
};

/** Esito della chiusura di una finestra. */
struct EsitoFinestra
{
    bool informativa = false;
    double r = 0;                  // media pesata degli R delle regole informative
    double fiduciaPrima = 1, fiduciaDopo = 1;
    bool punita = false, premiata = false;
    int regoleUsate = 0;
    double rRegola[R_NUMERO] = {0, 0, 0, 0, 0, 0, 0};
    long tRegola[R_NUMERO] = {0, 0, 0, 0, 0, 0, 0};
    bool usata[R_NUMERO] = {false, false, false, false, false, false, false};
};

namespace det {
inline double limita01(double v)
{
    if (!(v > 0))
        return 0;
    return v > 1 ? 1 : v;
}
}  // namespace det

/**
 * Registra l'esito di un controllo nella finestra corrente.
 *
 * concludente deve essere vero solo per SUPERATO e VIOLATO: i dubbi e i non
 * applicabili non entrano nel rapporto.
 */
inline void notaEsito(StatoFiducia& s, int regola, bool concludente, bool violato,
                      double gravita, const TrustParams& p)
{
    if (regola < 0 || regola >= R_NUMERO || !concludente)
        return;
    s.conto[regola].t++;
    s.concludentiTotali++;
    if (violato) {
        double g = det::limita01(gravita);
        if (g < p.gravitaMinima)
            g = p.gravitaMinima;
        s.conto[regola].w += g;
        s.gravitaTotale += g;
    }
}

/**
 * Chiude la finestra: calcola R, aggiorna la fiducia e azzera i conti.
 *
 * chiude dice QUALI regole stanno chiudendo la propria finestra in questo
 * istante. Serve perche' le sette regole raccolgono prove a ritmi molto
 * diversi — gli hop centinaia di controlli dove l'impronta ne fa venti — e
 * pretendere lo stesso numero di campioni dentro la stessa finestra temporale
 * costringerebbe a tararla sulla regola piu' lenta, sprecando le prove delle
 * altre. Con una finestra propria per regola ciascuna chiude quando ha
 * raccolto quello che le serve.
 *
 * Le regole che non stanno chiudendo non contribuiscono a R e CONSERVANO i
 * propri conti, cosi' nessuna prova viene contata due volte in due
 * aggiornamenti diversi. Passare nullptr chiude tutte le regole insieme, che e'
 * il comportamento a finestra unica.
 */
inline EsitoFinestra chiudiFinestra(StatoFiducia& s, const TrustParams& p,
                                    const bool *chiude = nullptr)
{
    EsitoFinestra e;
    e.fiduciaPrima = s.fiducia;
    e.fiduciaDopo = s.fiducia;

    double sommaPesi = 0, sommaPesata = 0;
    // Per la combinazione PESATA il peso e' la W della regola, cioe' la somma
    // delle gravita' delle sue violazioni. Serve un accumulatore separato perche'
    // sommaPesi decide se la finestra e' informativa, e lo e' anche quando
    // nessuna regola ha trovato violazioni: in quel caso R vale 0 e scatta il
    // premio, che e' diverso dal non avere prove.
    double sommaPesiViol = 0, sommaPesataViol = 0;
    double prodotto = 1.0;    // per la combinazione di prove indipendenti
    double massimo = 0.0;
    for (int i = 0; i < R_NUMERO; i++) {
        if (chiude != nullptr && !chiude[i])
            continue;
        e.tRegola[i] = s.conto[i].t;
        const int soglia = p.minCampioniRegola[i] > 0 ? p.minCampioniRegola[i] : p.minCampioni;
        if (s.conto[i].t < soglia || p.peso[i] <= 0)
            continue;
        double r = det::limita01(s.conto[i].w / (double)s.conto[i].t);
        e.rRegola[i] = r;
        e.usata[i] = true;
        e.regoleUsate++;
        sommaPesi += p.peso[i];
        sommaPesata += p.peso[i] * r;
        // Nelle due combinazioni che non sono la media il peso scala il
        // contributo della regola invece di comparire in un denominatore, cosi'
        // un peso 1 lascia la formula nella sua forma pura e un peso minore di 1
        // attenua quella regola.
        double rp = det::limita01(p.peso[i] * r);
        prodotto *= (1.0 - rp);
        if (rp > massimo)
            massimo = rp;
        const double pesoViol = p.peso[i] * s.conto[i].w;
        if (pesoViol > 0) {
            sommaPesiViol += pesoViol;
            sommaPesataViol += pesoViol * r;
        }
    }

    s.finestre++;
    if (sommaPesi <= 0) {
        // Nessuna regola ha raccolto prove bastanti: la fiducia non si muove.
        s.nonInformative++;
    }
    else {
        e.informativa = true;
        switch (p.combinazione) {
            case Combinazione::MEDIA:
                e.r = det::limita01(sommaPesata / sommaPesi);
                break;
            case Combinazione::MASSIMO:
                e.r = det::limita01(massimo);
                break;
            case Combinazione::PESATA:
                // Nessuna violazione fra le regole informative: R vale 0 e la
                // finestra resta informativa, quindi scatta il premio.
                e.r = sommaPesiViol > 0 ? det::limita01(sommaPesataViol / sommaPesiViol) : 0.0;
                break;
            case Combinazione::INDIPENDENTI:
            default:
                e.r = det::limita01(1.0 - prodotto);
                break;
        }
        if (e.r > 0) {
            if (p.aggiornamento == Aggiornamento::ADDITIVA)
                s.fiducia = s.fiducia - e.r;              // il taglio a 0 e' sotto
            else
                s.fiducia = s.fiducia * (1.0 - p.rhoPunizione * e.r);
            e.punita = true;
            s.punizioni++;
        }
        else {
            if (p.aggiornamento == Aggiornamento::ADDITIVA) {
                if (s.fiducia > 0)
                    s.fiducia = s.fiducia + (1.0 - e.r) / s.fiducia;
                else if (!p.zeroAssorbente)
                    s.fiducia = 1.0;                      // la divisione per zero, presa alla lettera
            }
            else
                s.fiducia = s.fiducia + p.rhoPremio * (1.0 - s.fiducia);
            e.premiata = true;
            s.premi++;
        }
        s.fiducia = det::limita01(s.fiducia);
        if (s.fiducia < s.minima)
            s.minima = s.fiducia;
        e.fiduciaDopo = s.fiducia;
    }

    // Azzera solo le regole che hanno chiuso: le altre continuano ad accumulare
    // verso la propria scadenza.
    for (int i = 0; i < R_NUMERO; i++) {
        if (chiude != nullptr && !chiude[i])
            continue;
        s.conto[i].t = 0;
        s.conto[i].w = 0;
    }
    return e;
}

}  // namespace ant2trust

#endif
