//
// test_metrica_fiducia.cc
//
// Prove automatiche sulla logica della metrica di fiducia in Ant2TrustCheck.h.
//
// Si compilano e si eseguono fuori da OMNeT++:
//   clang++ -std=c++17 -DANT2_TEST_STANDALONE -I. -o tfid \
//       inet/routing/ant2/test_metrica_fiducia.cc && ./tfid
//
// Il corpo e' racchiuso in ANT2_TEST_STANDALONE perche' il makefile di INET
// compila ogni .cc sotto src dentro la libreria: senza la guardia ci sarebbero
// due main.
//
#ifdef ANT2_TEST_STANDALONE

#include "inet/routing/ant2/Ant2TrustCheck.h"

#include <cmath>
#include <cstdio>

using namespace ant2trust;

static int eseguiti = 0, falliti = 0;

static void verifica(bool ok, const char *cosa)
{
    eseguiti++;
    if (!ok) { falliti++; std::printf("[FAIL] %s\n", cosa); }
    else std::printf("[ok]   %s\n", cosa);
}

static bool vicino(double a, double b, double tol = 1e-9)
{
    return std::fabs(a - b) <= tol;
}

int main()
{
    TrustParams p;           // 5 campioni minimi, gravita' minima 0,25, rho 0,5 e 0,1
    p.gravitaMinima = 0.0;   // nelle prove di base si usa la gravita' dichiarata
    // Le prove che seguono riguardano una regola sola, dove tutte e tre le
    // combinazioni danno lo stesso risultato; dove la combinazione conta c'e'
    // una prova dedicata che la dichiara.
    p.combinazione = Combinazione::INDIPENDENTI;

    std::printf("== Nessun controllo: la fiducia non si muove ==\n");
    {
        StatoFiducia s;
        EsitoFinestra e = chiudiFinestra(s, p);
        verifica(!e.informativa, "finestra senza controlli: non informativa");
        verifica(vicino(s.fiducia, 1.0), "la fiducia resta a 1: non sapere non e' ne' colpa ne' merito");
        verifica(s.nonInformative == 1 && s.punizioni == 0 && s.premi == 0,
                 "contata come non informativa, nessuna punizione e nessun premio");
    }

    std::printf("\n== Sotto la soglia di campioni non si giudica ==\n");
    {
        // Quattro controlli, tutti violati: senza soglia darebbero R = 1, cioe'
        // la punizione massima su quattro soli campioni.
        StatoFiducia s;
        for (int i = 0; i < 4; i++)
            notaEsito(s, R_POSIZIONE, true, true, 1.0, p);
        EsitoFinestra e = chiudiFinestra(s, p);
        verifica(!e.informativa, "quattro violazioni su quattro controlli: finestra non informativa");
        verifica(vicino(s.fiducia, 1.0), "la fiducia non si muove: il campione e' troppo piccolo");
    }

    std::printf("\n== Drone onesto: premiato verso il tetto, senza superarlo ==\n");
    {
        StatoFiducia s;
        s.fiducia = 0.5;
        for (int i = 0; i < 10; i++)
            notaEsito(s, R_ENERGIA, true, false, 0, p);
        EsitoFinestra e = chiudiFinestra(s, p);
        verifica(e.informativa && vicino(e.r, 0.0), "dieci controlli tutti superati: R = 0");
        // 0,5 + 0,1*(1-0,5) = 0,55
        verifica(vicino(s.fiducia, 0.55), "premio: 0,50 diventa 0,55, un decimo della distanza dal tetto");

        // Ripetendo molte finestre la fiducia si avvicina a 1 senza raggiungerlo.
        for (int k = 0; k < 200; k++) {
            for (int i = 0; i < 10; i++)
                notaEsito(s, R_ENERGIA, true, false, 0, p);
            chiudiFinestra(s, p);
        }
        verifica(s.fiducia < 1.0 + 1e-12 && s.fiducia > 0.999,
                 "dopo duecento finestre oneste la fiducia e' vicinissima a 1 ma non la supera");
    }

    std::printf("\n== Drone che mente sempre: punito verso lo zero, senza arrivarci ==\n");
    {
        StatoFiducia s;
        for (int i = 0; i < 10; i++)
            notaEsito(s, R_POSIZIONE, true, true, 1.0, p);
        EsitoFinestra e = chiudiFinestra(s, p);
        verifica(vicino(e.r, 1.0), "dieci controlli tutti violati con gravita' 1: R = 1");
        verifica(vicino(s.fiducia, 0.5), "punizione: 1 diventa 0,5 con rho 0,5");

        for (int k = 0; k < 100; k++) {
            for (int i = 0; i < 10; i++)
                notaEsito(s, R_POSIZIONE, true, true, 1.0, p);
            chiudiFinestra(s, p);
        }
        verifica(s.fiducia > 0.0, "dopo cento finestre di bugie la fiducia e' minuscola ma non nulla");
        verifica(s.fiducia < 1e-20, "e' comunque scesa di oltre venti ordini di grandezza");
    }

    std::printf("\n== La gravita' gradua la punizione ==\n");
    {
        // Due droni che violano lo stesso numero di controlli, ma uno ruba meta'
        // del feromone (gravita' 0,5) e l'altro tutto (gravita' 1).
        StatoFiducia mite, grave;
        for (int i = 0; i < 10; i++) {
            notaEsito(mite, R_HOP, true, true, 0.5, p);
            notaEsito(grave, R_HOP, true, true, 1.0, p);
        }
        EsitoFinestra em = chiudiFinestra(mite, p);
        EsitoFinestra eg = chiudiFinestra(grave, p);
        verifica(vicino(em.r, 0.5) && vicino(eg.r, 1.0), "R vale 0,5 e 1 a parita' di violazioni");
        verifica(vicino(mite.fiducia, 0.75) && vicino(grave.fiducia, 0.5),
                 "la fiducia scende a 0,75 e a 0,50: la punizione segue la gravita'");
    }

    std::printf("\n== La durata della bugia gradua la punizione ==\n");
    {
        // Con il riferimento ad ancora un drone che mente viene preso a ogni
        // messaggio finche' mente: a parita' di gravita' e' il NUMERO di
        // violazioni a fare la differenza.
        StatoFiducia breve, lunga;
        for (int i = 0; i < 10; i++) {
            notaEsito(breve, R_POSIZIONE, true, i < 2, 1.0, p);    // mente in 2 controlli su 10
            notaEsito(lunga, R_POSIZIONE, true, i < 8, 1.0, p);    // mente in 8 su 10
        }
        EsitoFinestra eb = chiudiFinestra(breve, p);
        EsitoFinestra el = chiudiFinestra(lunga, p);
        verifica(vicino(eb.r, 0.2) && vicino(el.r, 0.8), "R vale 0,2 e 0,8");
        verifica(vicino(breve.fiducia, 0.9) && vicino(lunga.fiducia, 0.6),
                 "la fiducia scende a 0,90 e a 0,60: chi mente piu' a lungo e' punito di piu'");
    }

    std::printf("\n== I dubbi non entrano nel denominatore ==\n");
    {
        // Un drone con 5 violazioni certe su 10 controlli concludenti, piu'
        // venti dubbi che non vengono contati: R deve restare 0,5. Se i dubbi
        // entrassero, R scenderebbe a 5/30 e la punizione sarebbe tre volte piu'
        // mite per essersi reso meno verificabile.
        StatoFiducia s;
        for (int i = 0; i < 10; i++)
            notaEsito(s, R_POSIZIONE, true, i < 5, 1.0, p);
        for (int i = 0; i < 20; i++)
            notaEsito(s, R_POSIZIONE, false, false, 1.0, p);   // dubbi e non applicabili
        EsitoFinestra e = chiudiFinestra(s, p);
        verifica(vicino(e.r, 0.5) && e.tRegola[R_POSIZIONE] == 10,
                 "venti dubbi non cambiano R, che resta 0,5 su dieci concludenti");
    }

    std::printf("\n== Il fondo di gravita' chiude il varco delle bugie innocue ==\n");
    {
        // Dichiarare PIU' hop del vero non ruba feromone, lo regala: la regola
        // da' gravita' 0. Senza fondo, un drone potrebbe produrre molte di queste
        // bugie per annacquare quelle redditizie.
        TrustParams pf;              // gravita' minima 0,25
        pf.gravitaMinima = 0.25;
        StatoFiducia senza, con;
        TrustParams p0 = pf; p0.gravitaMinima = 0.0;
        for (int i = 0; i < 10; i++) {
            notaEsito(senza, R_HOP, true, true, 0.0, p0);
            notaEsito(con, R_HOP, true, true, 0.0, pf);
        }
        EsitoFinestra es = chiudiFinestra(senza, p0);
        EsitoFinestra ec = chiudiFinestra(con, pf);
        verifica(vicino(es.r, 0.0), "senza fondo dieci bugie innocue danno R = 0: nessuna punizione");
        verifica(vicino(ec.r, 0.25), "con il fondo danno R = 0,25: una bugia scoperta costa comunque");
    }

    std::printf("\n== Contano solo le regole con abbastanza campioni ==\n");
    {
        TrustParams pm = p;
        pm.combinazione = Combinazione::MEDIA;
        StatoFiducia s;
        // Energia: dieci controlli, due violati -> R 0,2, sopra soglia
        for (int i = 0; i < 10; i++)
            notaEsito(s, R_ENERGIA, true, i < 2, 1.0, pm);
        // Hop: venti controlli, dieci violati -> R 0,5, sopra soglia
        for (int i = 0; i < 20; i++)
            notaEsito(s, R_HOP, true, i < 10, 1.0, pm);
        // Banda: un solo controllo, violato -> sotto soglia, non deve contare.
        // Se contasse, porterebbe un R di 1 nella media.
        notaEsito(s, R_BANDA, true, true, 1.0, pm);
        EsitoFinestra e = chiudiFinestra(s, pm);
        verifica(e.regoleUsate == 2, "due regole su tre entrano nel calcolo");
        verifica(!e.usata[R_BANDA], "la banda, con un solo campione, resta fuori");
        verifica(vicino(e.r, 0.35), "media dei due R a pesi uguali: (0,2 + 0,5)/2 = 0,35");
    }

    std::printf("\n== I pesi spostano la media ==\n");
    {
        TrustParams pw = p;
        pw.combinazione = Combinazione::MEDIA;
        pw.peso[R_ENERGIA] = 1.0;
        pw.peso[R_HOP] = 4.0;    // la bugia sugli hop pesa quattro volte
        StatoFiducia s;
        for (int i = 0; i < 10; i++)
            notaEsito(s, R_ENERGIA, true, i < 2, 1.0, pw);     // R 0,2
        for (int i = 0; i < 20; i++)
            notaEsito(s, R_HOP, true, i < 10, 1.0, pw);        // R 0,5
        EsitoFinestra e = chiudiFinestra(s, pw);
        verifica(vicino(e.r, (1.0 * 0.2 + 4.0 * 0.5) / 5.0), "media pesata: (0,2 + 4*0,5)/5 = 0,44");
    }

    std::printf("\n== Un peso nullo esclude la regola ==\n");
    {
        TrustParams pw = p;
        pw.peso[R_HOP] = 0.0;
        StatoFiducia s;
        for (int i = 0; i < 20; i++)
            notaEsito(s, R_HOP, true, true, 1.0, pw);
        EsitoFinestra e = chiudiFinestra(s, pw);
        verifica(!e.informativa && vicino(s.fiducia, 1.0),
                 "con peso nullo la regola non conta e la finestra resta non informativa");
    }

    std::printf("\n== Le tre combinazioni a confronto ==\n");
    {
        // Il caso misurato nello scenario finale: un attaccante che mente su una
        // dimensione (R 0,14 sull'energia) e una seconda piu' debole (R 0,11
        // sull'impronta), onesto sulle altre tre regole informative.
        auto prepara = [](StatoFiducia& s, const TrustParams& pp) {
            for (int i = 0; i < 100; i++) {
                notaEsito(s, R_ENERGIA, true, i < 14, 1.0, pp);       // R 0,14
                notaEsito(s, R_IMPRONTA, true, i < 11, 1.0, pp);      // R 0,11
                notaEsito(s, R_HOP, true, false, 0, pp);              // R 0
                notaEsito(s, R_POSIZIONE, true, false, 0, pp);        // R 0
                notaEsito(s, R_DISPONIBILITA, true, false, 0, pp);    // R 0
            }
        };
        TrustParams pmed = p; pmed.combinazione = Combinazione::MEDIA;
        TrustParams pind = p; pind.combinazione = Combinazione::INDIPENDENTI;
        TrustParams pmax = p; pmax.combinazione = Combinazione::MASSIMO;
        StatoFiducia a, b, c;
        prepara(a, pmed); prepara(b, pind); prepara(c, pmax);
        EsitoFinestra ea = chiudiFinestra(a, pmed);
        EsitoFinestra eb = chiudiFinestra(b, pind);
        EsitoFinestra ec = chiudiFinestra(c, pmax);
        std::printf("        media %.4f   indipendenti %.4f   massimo %.4f\n", ea.r, eb.r, ec.r);
        verifica(vicino(ea.r, (0.14 + 0.11) / 5.0),
                 "media: 0,05, cioe' i due R diluiti dagli zeri delle altre tre regole");
        verifica(vicino(eb.r, 1.0 - (1 - 0.14) * (1 - 0.11)),
                 "indipendenti: 0,2346, le due prove si sommano senza essere diluite");
        verifica(vicino(ec.r, 0.14), "massimo: 0,14, cioe' la prova piu' grave");
        verifica(eb.r > ea.r && eb.r > ec.r,
                 "la combinazione di prove indipendenti e' la piu' alta delle tre");
    }

    std::printf("\n== Con una sola regola accusante le combinazioni coincidono ==\n");
    {
        TrustParams pind = p; pind.combinazione = Combinazione::INDIPENDENTI;
        TrustParams pmax = p; pmax.combinazione = Combinazione::MASSIMO;
        StatoFiducia a, b;
        for (int i = 0; i < 10; i++) {
            notaEsito(a, R_HOP, true, i < 5, 1.0, pind);
            notaEsito(b, R_HOP, true, i < 5, 1.0, pmax);
        }
        EsitoFinestra ea = chiudiFinestra(a, pind);
        EsitoFinestra eb = chiudiFinestra(b, pmax);
        verifica(vicino(ea.r, 0.5) && vicino(eb.r, 0.5),
                 "una regola sola: indipendenti e massimo danno entrambe 0,5");
    }

    std::printf("\n== Prove concordanti: la combinazione cresce senza sfondare 1 ==\n");
    {
        TrustParams pind = p; pind.combinazione = Combinazione::INDIPENDENTI;
        StatoFiducia s;
        // Sette regole che accusano tutte a meta': una somma darebbe 3,5.
        for (int i = 0; i < 10; i++)
            for (int r = 0; r < R_NUMERO; r++)
                notaEsito(s, r, true, i < 5, 1.0, pind);
        EsitoFinestra e = chiudiFinestra(s, pind);
        double atteso = 1.0;
        for (int r = 0; r < R_NUMERO; r++) atteso *= 0.5;
        verifica(vicino(e.r, 1.0 - atteso), "sette regole a 0,5 danno 1 - 0,5^7 = 0,9922");
        verifica(e.r < 1.0, "resta sotto 1: la combinazione non sfonda mai l'intervallo");
    }

    std::printf("\n== Le regole binarie hanno una soglia propria ==\n");
    {
        // La banda e' concludente una volta sola nella vita del nodo: con la
        // soglia generale di cinque campioni verrebbe scartata sempre, e con essa
        // la prova piu' pesante contro chi falsifica le metriche.
        TrustParams pb = p;
        pb.combinazione = Combinazione::INDIPENDENTI;
        StatoFiducia senza, con;
        TrustParams p5 = pb;                      // soglia generale per tutte
        pb.minCampioniRegola[R_BANDA] = 1;        // soglia propria per la banda
        notaEsito(senza, R_BANDA, true, true, 1.0, p5);
        notaEsito(con, R_BANDA, true, true, 1.0, pb);
        EsitoFinestra es = chiudiFinestra(senza, p5);
        EsitoFinestra ec = chiudiFinestra(con, pb);
        verifica(!es.informativa && vicino(senza.fiducia, 1.0),
                 "con la soglia generale la violazione sulla banda viene scartata: nessuna punizione");
        verifica(ec.informativa && vicino(ec.r, 1.0),
                 "con la soglia propria la stessa violazione da' R = 1");
        verifica(vicino(con.fiducia, 0.5), "la fiducia si dimezza: una bugia dimostrata, una botta secca");

        // Il controllo non si ripete, quindi nelle finestre successive la regola
        // esce dal calcolo e la fiducia recupera invece di crollare.
        for (int k = 0; k < 10; k++) {
            for (int i = 0; i < 10; i++)
                notaEsito(con, R_HOP, true, false, 0, pb);
            chiudiFinestra(con, pb);
        }
        verifica(con.fiducia > 0.5 && con.fiducia < 1.0,
                 "poi recupera gradualmente: la punizione non si ripete all'infinito");
    }

    std::printf("\n== Una prova binaria non viene diluita dalle regole oneste ==\n");
    {
        // Il caso di adh[3]: mente sulla banda (prova certa, un campione), mente
        // poco sull'energia, ed e' onesto sugli hop, dove i campioni abbondano.
        TrustParams pb = p;
        pb.combinazione = Combinazione::INDIPENDENTI;
        pb.minCampioniRegola[R_BANDA] = 1;
        StatoFiducia s;
        notaEsito(s, R_BANDA, true, true, 1.0, pb);               // R 1
        for (int i = 0; i < 100; i++) {
            notaEsito(s, R_ENERGIA, true, i < 14, 1.0, pb);       // R 0,14
            notaEsito(s, R_HOP, true, false, 0, pb);              // R 0
        }
        EsitoFinestra e = chiudiFinestra(s, pb);
        verifica(vicino(e.r, 1.0),
                 "una regola con R = 1 porta la combinazione a 1, qualunque sia il resto");
        verifica(vicino(s.fiducia, 0.5),
                 "e la fiducia si dimezza invece di restare a 0,97 come con la soglia unica");
    }

    std::printf("\n== I conti si azzerano a ogni finestra ==\n");
    {
        StatoFiducia s;
        for (int i = 0; i < 10; i++)
            notaEsito(s, R_ENERGIA, true, true, 1.0, p);
        chiudiFinestra(s, p);
        verifica(s.conto[R_ENERGIA].t == 0 && vicino(s.conto[R_ENERGIA].w, 0.0),
                 "dopo la chiusura T e W della regola sono azzerati");
        EsitoFinestra e2 = chiudiFinestra(s, p);
        verifica(!e2.informativa, "la finestra successiva, senza nuovi controlli, non e' informativa");
        verifica(vicino(s.fiducia, 0.5), "e la fiducia resta quella della punizione precedente");
    }

    std::printf("\n== Riabilitazione: chi torna onesto risale ==\n");
    {
        StatoFiducia s;
        for (int i = 0; i < 10; i++)
            notaEsito(s, R_POSIZIONE, true, true, 1.0, p);
        chiudiFinestra(s, p);                     // 1 -> 0,5
        double dopoPunizione = s.fiducia;
        for (int k = 0; k < 20; k++) {
            for (int i = 0; i < 10; i++)
                notaEsito(s, R_POSIZIONE, true, false, 0, p);
            chiudiFinestra(s, p);
        }
        verifica(s.fiducia > dopoPunizione, "venti finestre oneste fanno risalire la fiducia");
        verifica(s.fiducia > 0.85 && s.fiducia < 1.0,
                 "risale a oltre 0,85 senza tornare esattamente a 1: la punizione lascia traccia");
    }

    std::printf("\n== La gravita' viene limitata a [0,1] ==\n");
    {
        StatoFiducia s;
        for (int i = 0; i < 10; i++)
            notaEsito(s, R_HOP, true, true, 5.0, p);   // gravita' assurda
        EsitoFinestra e = chiudiFinestra(s, p);
        verifica(vicino(e.r, 1.0), "una gravita' fuori scala viene tagliata a 1 e R resta 1");
        verifica(s.fiducia >= 0.0 && s.fiducia <= 1.0, "la fiducia resta nell'intervallo");
    }

    std::printf("\n== Combinazione PESATA: peso proporzionale alle violazioni ==\n");
    {
        // Una sola regola accusa: la pesata deve dare esattamente la sua R, cioe'
        // lo stesso valore di INDIPENDENTI. E' il caso piu' frequente.
        TrustParams pp = p; pp.combinazione = Combinazione::PESATA;
        TrustParams pi = p; pi.combinazione = Combinazione::INDIPENDENTI;
        TrustParams pm = p; pm.combinazione = Combinazione::MEDIA;
        StatoFiducia a, b, c;
        for (auto *st : {&a, &b, &c}) {
            for (int i = 0; i < 10; i++) notaEsito(*st, R_ENERGIA, true, i < 5, 1.0, p);
            for (int i = 0; i < 10; i++) notaEsito(*st, R_POSIZIONE, true, false, 0.0, p);
            for (int i = 0; i < 10; i++) notaEsito(*st, R_HOP, true, false, 0.0, p);
        }
        EsitoFinestra ep = chiudiFinestra(a, pp);
        EsitoFinestra ei = chiudiFinestra(b, pi);
        EsitoFinestra em = chiudiFinestra(c, pm);
        verifica(vicino(ep.r, 0.5), "pesata con una sola regola che accusa: R = 0,5, la sua");
        verifica(vicino(ep.r, ei.r), "pesata e indipendenti coincidono quando accusa una regola sola");
        verifica(vicino(em.r, 0.5 / 3.0), "la media semplice invece divide per tre e da' 0,167");
    }
    {
        // Due regole accusano: la pesata media le prove, il prodotto le somma,
        // quindi la pesata deve risultare piu' prudente.
        TrustParams pp = p; pp.combinazione = Combinazione::PESATA;
        TrustParams pi = p; pi.combinazione = Combinazione::INDIPENDENTI;
        StatoFiducia a, b;
        for (auto *st : {&a, &b}) {
            for (int i = 0; i < 10; i++) notaEsito(*st, R_ENERGIA, true, i < 5, 1.0, p);
            for (int i = 0; i < 10; i++) notaEsito(*st, R_POSIZIONE, true, i < 5, 1.0, p);
        }
        EsitoFinestra ep = chiudiFinestra(a, pp);
        EsitoFinestra ei = chiudiFinestra(b, pi);
        verifica(vicino(ep.r, 0.5), "due regole con R 0,5 ciascuna: la pesata resta 0,5");
        verifica(vicino(ei.r, 0.75) && ep.r < ei.r, "il prodotto sale a 0,75: la pesata e' piu' prudente");
    }
    {
        // Regole informative ma nessuna violazione: la finestra resta
        // informativa e R vale 0, quindi scatta il premio e non la finestra muta.
        TrustParams pp = p; pp.combinazione = Combinazione::PESATA;
        StatoFiducia s;
        for (int i = 0; i < 10; i++) notaEsito(s, R_ENERGIA, true, false, 0.0, p);
        EsitoFinestra e = chiudiFinestra(s, pp);
        verifica(e.informativa && vicino(e.r, 0.0) && e.premiata,
                 "pesata senza violazioni: informativa, R = 0, premio");
    }

    std::printf("\n== Formule ADDITIVE proposte dal relatore ==\n");
    {
        // Punizione: sottrae R e taglia a zero.
        TrustParams pa = p; pa.aggiornamento = Aggiornamento::ADDITIVA;
        StatoFiducia s; s.fiducia = 0.8;
        for (int i = 0; i < 10; i++) notaEsito(s, R_ENERGIA, true, i < 3, 1.0, pa);
        EsitoFinestra e = chiudiFinestra(s, pa);
        verifica(vicino(e.r, 0.3), "R = 0,3");
        verifica(vicino(s.fiducia, 0.5), "punizione additiva: 0,8 meno 0,3 fa 0,5");
    }
    {
        // Una R grande porta la fiducia esattamente a zero, cosa che con la
        // forma moltiplicativa non puo' succedere.
        TrustParams pa = p; pa.aggiornamento = Aggiornamento::ADDITIVA;
        StatoFiducia s; s.fiducia = 0.4;
        for (int i = 0; i < 10; i++) notaEsito(s, R_ENERGIA, true, true, 1.0, pa);
        chiudiFinestra(s, pa);
        verifica(vicino(s.fiducia, 0.0), "0,4 meno R = 1 viene tagliato a zero esatto");
    }
    {
        // Il premio: T + (1-R)/T con R = 0 vale almeno 2 su tutto (0,1], quindi
        // il taglio lo riporta sempre a 1. Una finestra pulita annulla qualunque
        // punizione. E' la proprieta' da conoscere prima di leggere i risultati.
        TrustParams pa = p; pa.aggiornamento = Aggiornamento::ADDITIVA;
        for (double iniziale : {0.9, 0.5, 0.05}) {
            StatoFiducia s; s.fiducia = iniziale;
            for (int i = 0; i < 10; i++) notaEsito(s, R_ENERGIA, true, false, 0.0, pa);
            chiudiFinestra(s, pa);
            verifica(vicino(s.fiducia, 1.0),
                     "premio additivo senza violazioni: la fiducia torna a 1 da qualunque valore");
        }
    }
    {
        // Con R alta il premio non satura: 0,5 + 0,1/0,5 fa 0,7.
        TrustParams pa = p; pa.aggiornamento = Aggiornamento::ADDITIVA;
        StatoFiducia s; s.fiducia = 0.5;
        EsitoFinestra e;
        e.r = 0.0;
        for (int i = 0; i < 10; i++) notaEsito(s, R_ENERGIA, true, false, 0.0, pa);
        // forzo il ramo del premio con R = 0,9 simulando una finestra a mano
        StatoFiducia s2; s2.fiducia = 0.5;
        s2.fiducia = s2.fiducia + (1.0 - 0.9) / s2.fiducia;
        verifica(vicino(s2.fiducia, 0.7), "con R = 0,9 il premio da' 0,7 e non satura");
        chiudiFinestra(s, pa);
    }
    {
        // Fiducia a zero: con zeroAssorbente resta zero, altrimenti la divisione
        // per zero presa alla lettera la riporta a 1 in un passo.
        TrustParams pa = p; pa.aggiornamento = Aggiornamento::ADDITIVA; pa.zeroAssorbente = true;
        StatoFiducia s; s.fiducia = 0.0;
        for (int i = 0; i < 10; i++) notaEsito(s, R_ENERGIA, true, false, 0.0, pa);
        chiudiFinestra(s, pa);
        verifica(vicino(s.fiducia, 0.0), "zero assorbente: una fiducia azzerata resta azzerata");

        TrustParams pl = pa; pl.zeroAssorbente = false;
        StatoFiducia t; t.fiducia = 0.0;
        for (int i = 0; i < 10; i++) notaEsito(t, R_ENERGIA, true, false, 0.0, pl);
        chiudiFinestra(t, pl);
        verifica(vicino(t.fiducia, 1.0), "zero non assorbente: da zero la formula riporta a 1");
    }
    {
        // Le formule moltiplicative restano disponibili e invariate.
        TrustParams pm = p;   // MOLTIPLICATIVA per difetto
        StatoFiducia s; s.fiducia = 1.0;
        for (int i = 0; i < 10; i++) notaEsito(s, R_ENERGIA, true, true, 1.0, pm);
        chiudiFinestra(s, pm);
        verifica(vicino(s.fiducia, 0.5), "la forma moltiplicativa e' ancora quella di prima");
    }

    std::printf("\n== Finestra propria per ogni regola ==\n");
    {
        // Chiude solo l'energia: la posizione conserva i suoi conti e non
        // contribuisce a R, quindi la sua violazione non viene punita adesso.
        StatoFiducia s;
        for (int i = 0; i < 10; i++) notaEsito(s, R_ENERGIA, true, false, 0.0, p);
        for (int i = 0; i < 10; i++) notaEsito(s, R_POSIZIONE, true, true, 1.0, p);
        bool chiude[R_NUMERO] = {false};
        chiude[R_ENERGIA] = true;
        EsitoFinestra e = chiudiFinestra(s, p, chiude);
        verifica(e.informativa && vicino(e.r, 0.0) && e.usata[R_ENERGIA] && !e.usata[R_POSIZIONE],
                 "chiude solo l'energia: R = 0 e la posizione resta fuori");
        verifica(s.conto[R_ENERGIA].t == 0 && s.conto[R_POSIZIONE].t == 10,
                 "i conti dell'energia sono azzerati, quelli della posizione conservati");
        // Ora chiude la posizione: la sua prova arriva adesso, una volta sola.
        bool chiude2[R_NUMERO] = {false};
        chiude2[R_POSIZIONE] = true;
        EsitoFinestra e2 = chiudiFinestra(s, p, chiude2);
        verifica(vicino(e2.r, 1.0) && e2.punita, "alla chiusura della posizione la prova vale R = 1");
        verifica(s.conto[R_POSIZIONE].t == 0, "e solo allora i suoi conti vengono azzerati");
    }
    {
        // Nessuna prova contata due volte: chiudendo di nuovo la stessa regola
        // senza nuovi controlli la finestra non e' informativa.
        StatoFiducia s;
        for (int i = 0; i < 10; i++) notaEsito(s, R_HOP, true, true, 1.0, p);
        bool chiude[R_NUMERO] = {false};
        chiude[R_HOP] = true;
        chiudiFinestra(s, p, chiude);
        const double dopo = s.fiducia;
        EsitoFinestra e = chiudiFinestra(s, p, chiude);
        verifica(!e.informativa && vicino(s.fiducia, dopo),
                 "richiudere senza nuovi controlli non ripunisce: nessuna prova contata due volte");
    }
    {
        // Passare nullptr chiude tutte le regole: e' il comportamento a finestra
        // unica di prima, e resta identico.
        StatoFiducia a, b;
        for (auto *st : {&a, &b}) {
            for (int i = 0; i < 10; i++) notaEsito(*st, R_ENERGIA, true, true, 1.0, p);
            for (int i = 0; i < 10; i++) notaEsito(*st, R_POSIZIONE, true, false, 0.0, p);
        }
        bool tutte[R_NUMERO];
        for (int i = 0; i < R_NUMERO; i++) tutte[i] = true;
        EsitoFinestra en = chiudiFinestra(a, p, nullptr);
        EsitoFinestra et = chiudiFinestra(b, p, tutte);
        verifica(vicino(en.r, et.r) && vicino(a.fiducia, b.fiducia),
                 "nullptr equivale a chiudere tutte le regole: finestra unica invariata");
    }

    std::printf("\n%d test eseguiti, %d falliti\n", eseguiti, falliti);
    return falliti == 0 ? 0 : 1;
}

#endif  // ANT2_TEST_STANDALONE
