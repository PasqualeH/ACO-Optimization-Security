package samples.sim_1;

import inet.node.ethernet.Eth10G;

//
// Stessa rete di sim1 (package.ned), con le tre GCS collegate al core.
//
// In sim1 solo gat1 e' collegata a iUpf (e quindi alla UPF): il traffico
// degli utenti dei cluster 2 e 3 deve raggiungere gat1 attraverso la FANET,
// e nel cluster 3 passa per il satellite (gat3 > satellite > gat1), un
// canale 802.11b condiviso che non regge il carico (vedi il documento delle
// correzioni, sezione "Risultati della seconda versione").
//
// Qui anche gat2 e gat3 hanno un collegamento a iUpf. Ogni GCS annuncia nella
// FANET l'indirizzo della UPF (lo prende dalla propria rotta statica verso la
// UPF, nel file configuration_*_tregcs.xml), quindi ogni drone impara la
// strada verso la GCS piu' conveniente e il traffico esce dalla FANET dal
// cluster in cui entra.
//
// Interfacce che si aggiungono (dopo quelle di sim1):
//   iUpf%ppp2 <--> gat2%ppp0
//   iUpf%ppp3 <--> gat3%ppp0
//
network sim1TreGcs extends sim1
{
    connections:
        iUpf.pppg++ <--> Eth10G <--> gat2.pppg++;
        iUpf.pppg++ <--> Eth10G <--> gat3.pppg++;
}
