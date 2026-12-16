package samples.sim_1;
import inet.networklayer.configurator.ipv4.Ipv4NetworkConfigurator;
import inet.networklayer.ipv4.RoutingTableRecorder;
import inet.node.ethernet.Eth10G;
import inet.node.inet.Router;
import inet.node.inet.StandardHost;
import simu5g.common.binder.Binder;
import simu5g.common.carrierAggregation.CarrierAggregation;
import simu5g.nodes.Upf;
import simu5g.nodes.NR.gNodeB;
import simu5g.nodes.NR.NRUe;
import simu5g.nodes.backgroundCell.BackgroundCell;
import simu5g.world.radio.LteChannelControl;
import inet.routing.ant2.Ant2KeyAuthority;
import inet.routing.ant2.Ant2DataObserver;


// ADDED
import inet.physicallayer.wireless.ieee80211.packetlevel.Ieee80211ScalarRadioMedium;
import inet.node.inet.AdhocHost;
import inet.mobility.static.StationaryMobility;
import inet.node.inet.ManetRouter;
import inet.visualizer.common.IntegratedMultiVisualizer;
import inet.visualizer.canvas.integrated.IntegratedCanvasVisualizer;

// ADDED FOR SATELLITE
import scs.base.LaserSatellite2;
import scs.base.GroundStation;
import inet.physicallayer.wireless.common.contract.packetlevel.IRadioMedium;
import inet.physicallayer.wireless.apsk.packetlevel.ApskScalarRadioMedium;
import inet_leosatellites.networklayer.configurator.ipv4.SatelliteNetworkConfiguratorScs;
import inet.networklayer.configurator.ipv4.Ipv4NetworkConfigurator;
import inet.visualizer.contract.IIntegratedVisualizer;

import inet.common.geometry.common.SimpleGeographicCoordinateSystem;
import inet.common.geometry.common.OsgGeographicCoordinateSystem;
import inet.environment.objectcache.GridObjectCache;

import inet_scs.physicallayer.apskradio.SatelliteScalarRadioMedium;
import inet.node.wireless.AccessPoint;
import inet.node.inet.Router;
import inet.node.ethernet.Eth10G;
import inet.node.inet.StandardHost;
import scs.common.binder.SBinder;
import scs_utils.converter.PositionConverter;


// SingleCell_standalone
//
// This network represents the deployment option 3 in 3GPP 38.801
//

network sim1
{
    parameters:
        int numUe = default(0); // Number of users
        int numS = default(0); // Number of servers
        int numBgCells = default(0);
        int numgNb = default(0); // Number of total UAVs (15)
        int numOfSats = default(1); // Number of satellites
        // Capacita' del collegamento PPP gNodeB <-> drone (adh). 0.4Mbps = valore originale;
        // il paper (Tabella 5, "Max UAV rate") usa 1Mbps. Si cambia dall'omnetpp.ini:
        //   *.gnbAdhDatarate = 1Mbps
        double gnbAdhDatarate @unit(bps) = default(0.4Mbps);

        @display("bgi=background_earth;bgb=2160,1080");

    submodules:
        dataObserver: Ant2DataObserver {
            @display("p=50,325;is=s");
        }
        
        channelControl: LteChannelControl {
            @display("p=50,25;is=s");
        }
        routingRecorder: RoutingTableRecorder {
            @display("p=50,75;is=s");
        }
        configurator: Ipv4NetworkConfigurator {
            @display("p=50,125");
        }
        binder: Binder {
            @display("p=50,175;is=s");
        }
        carrierAggregation: CarrierAggregation {
            @display("p=50.993748,258.7;is=s");
        }
        server1[numS]: StandardHost {
            @display("p=212,118;is=n;i=device/server");
        }
        server2[numS]: StandardHost {
            @display("p=212,118;is=n;i=device/server");
        }
        router: Router {
            @display("p=363.175,115.66875;i=device/smallrouter");
        }
        upf: Upf {
            @display("p=527.35,116.9125");
        }
        iUpf: Upf {
            @display("p=725,118");
        }
        gnb0: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb1: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb2: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb3: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb4: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb5: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb6: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb7: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb8: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb9: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb10: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb11: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb12: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb13: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        gnb14: gNodeB {
            @display("p=726.35,277.35626;i=device/antennatower");
        }
        bgCell[numBgCells]: BackgroundCell {
            @display("p=416,277;is=vl");
        }
        ue1[numUe]: NRUe {
            @display("p=628.09375,411.68124");
        }
        ue2[numUe]: NRUe {
            @display("p=628.09375,411.68124");
        }

        radioMedium: Ieee80211ScalarRadioMedium {
            @display("p=100,100");
        }
        adh[numgNb]: ManetRouter {
            @display("p=557.23,273.205;i=device/smallrouter");
        }
        gat1: ManetRouter {
            @display("p=825,118;i=device/antennatower");
        }
        gat2: ManetRouter {
            @display("p=825,118;i=device/antennatower");
        }
        gat3: ManetRouter {
            @display("p=825,118;i=device/antennatower");
        }

        visualizer: IntegratedCanvasVisualizer {
            @display("p=38.461544,106.50889");
        }

        // Added for cubesat support
        satellite[numOfSats]: LaserSatellite2 {
            parameters:
                @display("p=797.72003,93.24;i=os3/satellit_blue");
        }
        Pos: PositionConverter {
            parameters:
                @display("p=40,0;i=onedot");
        }
        
        keyAuthority: Ant2KeyAuthority;


    connections:
        router.pppg++ <--> Eth10G <--> upf.filterGate;
        upf.pppg++ <--> Eth10G <--> iUpf.pppg++;
        iUpf.pppg++ <--> Eth10G <--> gat1.pppg++;

        gnb0.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[0].pppg++;
        gnb0.x2++ <--> Eth10G <--> adh[0].pppg++;

        gnb1.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[1].pppg++;
        gnb1.x2++ <--> Eth10G <--> adh[1].pppg++;

        gnb2.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[2].pppg++;
        gnb2.x2++ <--> Eth10G <--> adh[2].pppg++;

        gnb3.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[3].pppg++;
        gnb3.x2++ <--> Eth10G <--> adh[3].pppg++;

        gnb4.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[4].pppg++;
        gnb4.x2++ <--> Eth10G <--> adh[4].pppg++;

        gnb5.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[5].pppg++;
        gnb5.x2++ <--> Eth10G <--> adh[5].pppg++;

        gnb6.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[6].pppg++;
        gnb6.x2++ <--> Eth10G <--> adh[6].pppg++;

        gnb7.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[7].pppg++;
        gnb7.x2++ <--> Eth10G <--> adh[7].pppg++;

        gnb8.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[8].pppg++;
        gnb8.x2++ <--> Eth10G <--> adh[8].pppg++;

        gnb9.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[9].pppg++;
        gnb9.x2++ <--> Eth10G <--> adh[9].pppg++;

        gnb10.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[10].pppg++;
        gnb10.x2++ <--> Eth10G <--> adh[10].pppg++;

        gnb11.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[11].pppg++;
        gnb11.x2++ <--> Eth10G <--> adh[11].pppg++;

        gnb12.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[12].pppg++;
        gnb12.x2++ <--> Eth10G <--> adh[12].pppg++;

        gnb13.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[13].pppg++;
        gnb13.x2++ <--> Eth10G <--> adh[13].pppg++;

        gnb14.ppp <--> {  datarate = parent.gnbAdhDatarate; } <--> adh[14].pppg++;
        gnb14.x2++ <--> Eth10G <--> adh[14].pppg++;

        for i=0..numS-1 {
            server1[i].pppg++ <--> Eth10G <--> router.pppg++;
        }
        for i=0..numS-1 {
            server2[i].pppg++ <--> Eth10G <--> router.pppg++;
        }
}
@license(LGPL);