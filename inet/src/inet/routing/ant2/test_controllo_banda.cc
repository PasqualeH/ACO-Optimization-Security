//
// test_controllo_banda.cc
//
// Test automatici della regola 5 della metrica di trust (controllo sulla banda
// massima dichiarata). Verificano la logica pura di Ant2BandCheck.h, senza
// OMNeT++ e senza INET.
//
// Compilazione ed esecuzione, dalla cartella radice del progetto:
//   g++ -std=c++17 -DANT2_TEST_STANDALONE -I inet/src \
//       inet/src/inet/routing/ant2/test_controllo_banda.cc -o test_controllo_banda
//   ./test_controllo_banda
//
// Il corpo e' racchiuso in ANT2_TEST_STANDALONE perche' il makefile di INET
// compila tutti i .cc sotto src dentro libINET: senza questa protezione il main()
// di questo file finirebbe nella libreria e il collegamento fallirebbe.
#ifdef ANT2_TEST_STANDALONE

#include <cstdio>

#include "inet/routing/ant2/Ant2BandCheck.h"

using namespace ant2band;

static int eseguiti = 0, falliti = 0;

static void verifica(bool condizione, const char *descrizione)
{
    eseguiti++;
    if (condizione)
        std::printf("[ OK ] %s\n", descrizione);
    else {
        falliti++;
        std::printf("[FAIL] %s\n", descrizione);
    }
}

static void stampa(const std::vector<BandOutcome>& r)
{
    for (auto& o : r)
        std::printf("        %s  %s  %s\n", o.controllo.c_str(), esitoStr(o.esito), o.dettaglio.c_str());
}

static Esito esitoDi(const std::vector<BandOutcome>& r)
{
    return r.empty() ? Esito::NON_APPLICABILE : r[0].esito;
}

static bool vuoto(const std::vector<BandOutcome>& r) { return r.empty(); }

static BandSample S(double t, double maxBand, double throughput, double energia)
{
    BandSample s;
    s.t = t; s.maxBand = maxBand; s.throughput = throughput; s.energia = energia;
    return s;
}

int main()
{
    BandCheckParams p;
    const double BANDA = 0.40;      // Mbps, il valore dello scenario

    std::printf("Scenario: banda massima 0,40 Mbps, letta all'avvio e mai piu' modificata\n\n");

    std::printf("== La banda massima non cambia ==\n");
    {
        BandObservedState st;
        auto r = checkBand(st, S(5.0, BANDA, 0.10, 90.0), p); stampa(r);
        verifica(esitoDi(r) == Esito::SUPERATO, "prima dichiarazione: SUPERATO, diventa il riferimento");

        // Ogni dichiarazione coincidente con la prima e' un controllo superato,
        // non un esito da sopprimere: il riferimento e' esterno al drone, quindi
        // chi mente non puo' superarlo, e contarli tutti porta la regola a
        // raccogliere tanti campioni quanti sono i BANT invece di uno solo in
        // tutta la vita del nodo.
        int superati = 0, sospetti = 0;
        double t = 5.0;
        for (int i = 0; i < 20; i++) {
            t += 2.5;
            for (auto& e : checkBand(st, S(t, BANDA, 0.10 + 0.01 * i, 90.0 - 0.2 * i), p)) {
                if (e.esito == Esito::SUPERATO) superati++;
                else if (e.esito == Esito::VIOLATO) sospetti++;
            }
        }
        std::printf("        superati %d, violazioni %d in altre 20 dichiarazioni con la stessa banda\n",
                    superati, sospetti);
        verifica(superati == 20 && sospetti == 0,
                 "banda invariata: un controllo superato per dichiarazione, nessuna violazione");

        r = checkBand(st, S(60.0, BANDA * 2, 0.10, 80.0), p); stampa(r);
        verifica(esitoDi(r) == Esito::VIOLATO, "banda dichiarata raddoppiata: VIOLATO certo");
    }
    {
        // Anche una diminuzione e' una violazione: la banda massima non cambia.
        BandObservedState st;
        checkBand(st, S(5.0, BANDA, 0.10, 90.0), p);
        auto r = checkBand(st, S(8.0, 0.20, 0.10, 90.0), p); stampa(r);
        verifica(esitoDi(r) == Esito::VIOLATO, "banda dichiarata dimezzata: VIOLATO certo");
    }
    {
        BandObservedState st;
        auto r = checkBand(st, S(-1.0, BANDA, 0.10, 90.0), p);
        verifica(vuoto(r), "misura mai eseguita (timbro negativo): nessun esito");
    }

    std::printf("\n== Drone onesto per 120 s (nessun falso positivo) ==\n");
    {
        BandObservedState st;
        int negativi = 0;
        double t = 0;
        for (int i = 0; i < 50; i++) {
            t += 2.4;
            // throughput e energia variano, la banda massima no
            double th = 0.05 + 0.004 * ((i * 7) % 60);
            for (auto& o : checkBand(st, S(t, BANDA, th, 95.0 - 0.07 * t), p))
                if (o.esito == Esito::VIOLATO)
                    negativi++;
        }
        verifica(negativi == 0, "50 misure con throughput ed energia variabili: nessuna violazione");
    }

    std::printf("\n== La bugia viene colta a ogni messaggio, non una volta sola ==\n");
    {
        // Il drone dichiara la banda vera e poi, dal timbro 20, il doppio, e la
        // ripete coerentemente. Con il confronto sull'ultima dichiarazione
        // veniva colto una volta e poi mai piu'; con il confronto sulla prima
        // viene colto sempre, finche' mente.
        BandObservedState st;
        checkBand(st, S(5.0, BANDA, 0.10, 90.0), p);
        int violati = 0, superati = 0;
        double t = 20.0;
        for (int i = 0; i < 15; i++) {
            t += 2.5;
            for (auto& e : checkBand(st, S(t, BANDA * 2, 0.10, 85.0), p)) {
                if (e.esito == Esito::VIOLATO) violati++;
                else if (e.esito == Esito::SUPERATO) superati++;
            }
        }
        std::printf("        violazioni %d, superati %d su 15 dichiarazioni false\n", violati, superati);
        verifica(violati == 15 && superati == 0,
                 "quindici dichiarazioni false danno quindici violazioni: la punizione dura quanto la bugia");

        // E se torna al valore vero il controllo torna a essere superato.
        auto r = checkBand(st, S(t + 2.5, BANDA, 0.10, 84.0), p);
        verifica(esitoDi(r) == Esito::SUPERATO, "tornato al valore vero: SUPERATO, la punizione si ferma");
    }

    std::printf("\n== Le misure ripetute non si contano ==\n");
    {
        BandObservedState st;
        checkBand(st, S(5.0, BANDA, 0.10, 90.0), p);
        auto r = checkBand(st, S(5.0, BANDA, 0.10, 90.0), p); stampa(r);
        verifica(esitoDi(r) == Esito::NON_APPLICABILE,
                 "stesso timbro una seconda volta: NON_APPLICABILE, non e un controllo nuovo");
        r = checkBand(st, S(3.0, BANDA, 0.10, 90.0), p);
        verifica(esitoDi(r) == Esito::NON_APPLICABILE, "timbro piu vecchio: NON_APPLICABILE");
        r = checkBand(st, S(7.5, BANDA, 0.10, 90.0), p);
        verifica(esitoDi(r) == Esito::SUPERATO, "timbro nuovo: il controllo si fa");

        // Lo stesso BANT inoltrato piu volte non deve gonfiare i conteggi.
        BandObservedState st2;
        int concludenti = 0;
        double t = 10.0;
        for (int i = 0; i < 20; i++) {
            if (i % 4 == 0) t += 2.5;          // una lettura nuova ogni quattro copie
            for (auto& e : checkBand(st2, S(t, BANDA, 0.10, 90.0), p))
                if (e.esito == Esito::SUPERATO || e.esito == Esito::VIOLATO) concludenti++;
        }
        std::printf("        controlli concludenti su 20 messaggi con 5 letture distinte: %d\n", concludenti);
        verifica(concludenti == 5, "venti messaggi con cinque letture danno cinque controlli, non venti");
    }

    std::printf("\n%d test eseguiti, %d falliti\n", eseguiti, falliti);
    return falliti == 0 ? 0 : 1;
}

#endif // ANT2_TEST_STANDALONE
