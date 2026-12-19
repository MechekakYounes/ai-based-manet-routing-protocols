#include "ns3/aomdv-helper.h"
#include "ns3/aomdv-routing-protocol.h"      
#include "ns3/aomdv-rtable.h"
#include "ns3/aomdv-metrics-logger.h"
#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/flow-monitor-module.h"
#include "ns3/internet-module.h"
#include "ns3/mobility-module.h"
#include "ns3/network-module.h"
#include "ns3/wifi-module.h"
#include "ns3/energy-module.h"
#include "ns3/command-line.h"
#include "ns3/wifi-radio-energy-model-helper.h"

#include <iostream>
#include <sstream>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("AomdvExample");

// Counts application packets (used for PDR).
static void CountPacket(uint64_t* counter, Ptr<const Packet>)
{
    ++(*counter);
}

// The server's Rx trace also passes the sender's address.
static void CountRx(uint64_t* counter, Ptr<const Packet>, const Address&)
{
    ++(*counter);
}

int main(int argc, char* argv[])
{
    uint32_t nNodes         = 50;
    uint32_t nFlows = 1;
    double   simTime        = 60.0;
    double   txRange        = 120.0;
    uint32_t maxPaths       = 3;
    bool     enableLog      = true;
    uint32_t seed           = 1;
    uint32_t run            = 1 ;
    double   initialEnergyJ = 150.0;
    double   areaSize       = 500.0;

    bool logMetrics = true;

    // ── Q-learning parameters ──
    bool     useQL          = true;
    double   qlAlpha        = 0.1;
    double   qlEpsilon      = 0.3;
    bool     qlEpsilonDecay = true;
    bool     qlDumpTables   = true;

    double   interval   = 0.1;
    uint32_t packetSize = 512;

    CommandLine cmd(__FILE__);
    cmd.AddValue("interval",   "Packet interval (s)", interval);
    cmd.AddValue("packetSize", "Payload size (bytes)", packetSize);
    cmd.AddValue("nNodes",         "Number of nodes",           nNodes);
    cmd.AddValue("simTime",        "Simulation time (s)",       simTime);
    cmd.AddValue("txRange",        "Transmission range (m)",    txRange);
    cmd.AddValue("maxPaths",       "Max alternate AOMDV paths", maxPaths);
    cmd.AddValue("enableLog",      "Enable NS_LOG output",      enableLog);
    cmd.AddValue("seed",           "RNG seed",                  seed);
    cmd.AddValue("run",            "RNG run counter",           run);
    cmd.AddValue("initialEnergyJ", "Initial energy (J)",        initialEnergyJ);
    cmd.AddValue("areaSize",       "Deployment area side (m)",  areaSize);
    cmd.AddValue("nFlows",         "Number of flows",           nFlows);    
    cmd.AddValue ("logMetrics", "Write per-candidate metrics to aomdv-metrics.csv", logMetrics);
    // ── Q-learning CLI flags ──
    cmd.AddValue("qlearning",      "Enable Q-learning path selection", useQL);
    cmd.AddValue("qlAlpha",        "Q-learning alpha",          qlAlpha);
    cmd.AddValue("qlEpsilon",      "Initial epsilon",           qlEpsilon);
    cmd.AddValue("qlEpsilonDecay", "Decay epsilon during sim",  qlEpsilonDecay);
    cmd.AddValue("qlDumpTables",   "Dump Q-tables at end",      qlDumpTables);
    cmd.Parse(argc, argv);

    RngSeedManager::SetSeed(seed);
    RngSeedManager::SetRun(run);
    if (logMetrics)
    ns3::aomdv::MetricsLogger::Init("aomdv-metrics.csv"); 

    if (enableLog)
    {
        LogComponentEnable("AomdvRoutingProtocol", LOG_LEVEL_INFO);
        LogComponentEnable("AomdvRoutingTable",    LOG_LEVEL_DEBUG);
    }
 
    std::cout << "Running AOMDV: " << nNodes << " nodes, " << simTime << " s, "
              << "maxPaths=" << maxPaths << ", initE=" << initialEnergyJ << " J, "
              << "txRange=" << txRange << " m, area=" << areaSize << " m, "
              << "seed=" << seed << ", run=" << run << "\n";
    std::cout << "Q-Learning: " << (useQL ? "ENABLED" : "DISABLED")
              << " (alpha=" << qlAlpha
              << ", epsilon=" << qlEpsilon
              << ", decay=" << (qlEpsilonDecay ? "yes" : "no") << ")\n";

    //Nodes
    NodeContainer nodes;
    nodes.Create(nNodes);

    // WiFi 
    WifiHelper wifi;
    wifi.SetStandard(WIFI_STANDARD_80211b);
    wifi.SetRemoteStationManager("ns3::ConstantRateWifiManager",
                                 "DataMode",    StringValue("DsssRate1Mbps"),
                                 "ControlMode", StringValue("DsssRate1Mbps"));

    WifiMacHelper wifiMac;
    wifiMac.SetType("ns3::AdhocWifiMac");

    YansWifiChannelHelper wifiChannel;
    wifiChannel.SetPropagationDelay("ns3::ConstantSpeedPropagationDelayModel");
    wifiChannel.AddPropagationLoss("ns3::RangePropagationLossModel","MaxRange", DoubleValue(txRange));

    YansWifiPhyHelper wifiPhy;
    wifiPhy.SetChannel(wifiChannel.Create());

    NetDeviceContainer devices = wifi.Install(wifiPhy, wifiMac, nodes);

    // Energy model 
    BasicEnergySourceHelper basicSourceHelper;
    basicSourceHelper.Set("BasicEnergySourceInitialEnergyJ", DoubleValue(initialEnergyJ));
    ns3::energy::EnergySourceContainer sources = basicSourceHelper.Install (nodes);
 
    WifiRadioEnergyModelHelper wifiRadioEnergyHelper;
    wifiRadioEnergyHelper.Set("TxCurrentA",   DoubleValue(0.6));  
    wifiRadioEnergyHelper.Set("RxCurrentA",   DoubleValue(0.4));  
    wifiRadioEnergyHelper.Set("IdleCurrentA", DoubleValue(0.2));   
    wifiRadioEnergyHelper.Set("SleepCurrentA",DoubleValue(0.1));   
    ns3::energy::DeviceEnergyModelContainer radioModels = wifiRadioEnergyHelper.Install(devices, sources);
    ns3::aomdv::RoutingTable::SetGlobalEnergySources (sources);

    // Mobility 
    std::ostringstream xRangeS, yRangeS;
    xRangeS << "ns3::UniformRandomVariable[Min=0|Max=" << areaSize << "]";
    yRangeS << "ns3::UniformRandomVariable[Min=0|Max=" << areaSize << "]";
    const std::string xRange = xRangeS.str();
    const std::string yRange = yRangeS.str();

    MobilityHelper mobility;
    mobility.SetPositionAllocator(
        "ns3::RandomRectanglePositionAllocator",
        "X", StringValue(xRange),
        "Y", StringValue(yRange));

    Ptr<RandomRectanglePositionAllocator> waypointAlloc =
        CreateObject<RandomRectanglePositionAllocator>();
    waypointAlloc->SetAttribute("X", StringValue(xRange));
    waypointAlloc->SetAttribute("Y", StringValue(yRange));

    mobility.SetMobilityModel(
        "ns3::RandomWaypointMobilityModel",
        "Speed",             StringValue("ns3::UniformRandomVariable[Min=1|Max=20]"),
        "Pause",             StringValue("ns3::ConstantRandomVariable[Constant=2]"),
        "PositionAllocator", PointerValue(waypointAlloc));
    mobility.Install(nodes);

    // AOMDV routing 
    AomdvHelper aomdv;
    aomdv.Set("MaxPaths",           UintegerValue(maxPaths));
    aomdv.Set("TxRangeMeters",      DoubleValue(txRange));
    aomdv.Set("ActiveRouteTimeout", TimeValue(Seconds(10)));
    aomdv.Set("EnableHello",        BooleanValue(true));
    aomdv.Set("HelloInterval",      TimeValue(Seconds(0.3)));

    // ── Q-learning attributes ──
    aomdv.Set("EnableQLearning",       BooleanValue(useQL));
    aomdv.Set("QLearningAlpha",        DoubleValue(qlAlpha));
    aomdv.Set("QLearningEpsilon",      DoubleValue(qlEpsilon));
    aomdv.Set("QLearningEpsilonDecay", BooleanValue(qlEpsilonDecay));

    InternetStackHelper internet;
    internet.SetRoutingHelper(aomdv);
    internet.Install(nodes);

    Ipv4AddressHelper address;
    address.SetBase("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer interfaces = address.Assign(devices);
    
    const uint16_t basePort = 9;

    uint64_t appTx = 0;
    uint64_t appRx = 0;

    for (uint32_t f = 0; f < nFlows; ++f)
    {
        uint32_t srcNode = f;
        uint32_t dstNode = nNodes - 1 - f;
        uint16_t port    = basePort;   // RouteInput only rewards replies from port 9

        if (srcNode == dstNode) continue;   // guard against edge case

        UdpEchoServerHelper server (port);
        ApplicationContainer serverApps = server.Install (nodes.Get (dstNode));
        serverApps.Start (Seconds (1.0 + 0.1 * f));   // stagger to avoid burst
        serverApps.Stop  (Seconds (simTime));
        serverApps.Get (0)->TraceConnectWithoutContext ("Rx", MakeBoundCallback (&CountRx, &appRx));

        UdpEchoClientHelper client (interfaces.GetAddress (dstNode), port);
        client.SetAttribute ("MaxPackets", UintegerValue (100000));
        client.SetAttribute ("Interval",   TimeValue (Seconds (interval)));
        client.SetAttribute ("PacketSize", UintegerValue (packetSize));

        ApplicationContainer clientApps = client.Install (nodes.Get (srcNode));
        clientApps.Start (Seconds (2.0 + 0.1 * f));
        clientApps.Stop  (Seconds (simTime));
        clientApps.Get (0)->TraceConnectWithoutContext ("Tx", MakeBoundCallback (&CountPacket, &appTx));

        std::cout << "  Flow " << f << ": node " << srcNode
                << " → node " << dstNode
                << " (port " << port << ")\n";
    }


    // Flow monitor 
    FlowMonitorHelper flowmon;
    Ptr<FlowMonitor> monitor = flowmon.InstallAll();

    // Periodic routing table dumps 
    Ptr<OutputStreamWrapper> routingStream =
        Create<OutputStreamWrapper>("aomdv.routes", std::ios::out);
    for (double t = 5.0; t <= simTime; t += 5.0)
        aomdv.PrintRoutingTableAllAt(Seconds(t), routingStream);

    // Periodic per-node energy
    for (double t = 2.0; t <= simTime; t += 5.0)
    {
        Simulator::Schedule(Seconds(t), [&sources]() {
            std::cout << "--- Node energy @ t="
                      << Simulator::Now().GetSeconds() << " s ---\n";
            for (uint32_t i = 0; i < sources.GetN(); ++i)
            {
                Ptr<ns3::energy::EnergySource> src = sources.Get(i);
                if (src)
                    std::cout << "  Node " << i << " : "
                              << (src->GetEnergyFraction() * 100.0) << "%\n";
            }
        });
    }

    wifiPhy.EnablePcapAll("aomdv");

    Simulator::Stop(Seconds(simTime));
    Simulator::Run();

    // Final energy snapshot
    std::cout << "\n=== Final node energies ===\n";
    for (uint32_t i = 0; i < sources.GetN(); ++i)
    {
        Ptr<ns3::energy::EnergySource> src = sources.Get(i);
        std::cout << "  Node " << i << " : "
                  << (src->GetEnergyFraction() * 100.0) << "% remaining\n";
    }

    // Q-table dump
    if (useQL && qlDumpTables)
    {
        std::cout << "\n========== Q-Table Summary ==========\n";
        std::ofstream qTableFile("aomdv-qtables.txt");
        for (uint32_t i = 0; i < nodes.GetN(); ++i)
        {
            Ptr<Ipv4> ipv4 = nodes.Get(i)->GetObject<Ipv4>();
            if (!ipv4) continue;
            Ptr<ns3::aomdv::RoutingProtocol> rp =
                DynamicCast<ns3::aomdv::RoutingProtocol>(ipv4->GetRoutingProtocol());
            if (!rp) continue;
            std::cout << "Node " << i << ":\n";
            rp->DumpQTables(std::cout);
            if (qTableFile.is_open())
            {
                qTableFile << "Node " << i << ":\n";
                rp->DumpQTables(qTableFile);
            }
        }
        if (qTableFile.is_open()) qTableFile.close();
    }

    // Flow statistics 
    monitor->CheckForLostPackets();
    Ptr<Ipv4FlowClassifier> classifier =
        DynamicCast<Ipv4FlowClassifier>(flowmon.GetClassifier());
    auto stats = monitor->GetFlowStats();

    double totalPDR = 0, totalDelay = 0, totalTput = 0;
    int flowCount = 0;

    std::cout << "\n========== Flow Statistics ==========\n";
    for (auto& [id, fs] : stats)
    { 
        auto t = classifier->FindFlow(id);
        double pdr   = (fs.txPackets > 0) ? 100.0 * fs.rxPackets / fs.txPackets : 0.0;
        double delay = (fs.rxPackets > 0) ? fs.delaySum.GetSeconds() / fs.rxPackets * 1000.0 : 0.0;
        double tput  = fs.rxBytes * 8.0 / simTime / 1000.0;

        std::cout << "Flow " << id << "  " << t.sourceAddress << " -> " << t.destinationAddress << "\n"
                  << "  Tx Packets : " << fs.txPackets << "\n"
                  << "  Rx Packets : " << fs.rxPackets << "\n"
                  << "  PDR        : " << pdr << " %\n"
                  << "  Mean Delay : " << delay << " ms\n"
                  << "  Throughput : " << tput << " kbps\n\n";

        if (fs.txPackets > 1)
        {
            totalPDR   += pdr;
            totalDelay += delay;
            totalTput  += tput;
            flowCount++;
        }
    }

    if (flowCount > 0)
    {
        std::cout << "======= Averages across " << flowCount << " flows =======\n"
                  << "PDR       : " << totalPDR / flowCount << " %\n"
                  << "Delay     : " << totalDelay / flowCount << " ms\n"
                  << "Throughput: " << totalTput / flowCount << " kbps\n";
    }

    // Data packets only (client -> server), for the experiment script.
    double   delaySum = 0.0;
    uint64_t received = 0;
    for (auto& [id, fs] : stats)
    {
        if (classifier->FindFlow(id).destinationPort == basePort)
        {
            delaySum += fs.delaySum.GetSeconds();
            received += fs.rxPackets;
        }
    }
    double dataPdr   = appTx > 0 ? 100.0 * appRx / appTx : 0.0;
    double dataDelay = received > 0 ? 1000.0 * delaySum / received : 0.0;
    std::cout << "RESULT," << appTx << "," << appRx << "," << dataPdr << "," << dataDelay << std::endl;

    Simulator::Destroy();

    if (logMetrics)
       ns3::aomdv::MetricsLogger::Close();                        

    return 0;
}