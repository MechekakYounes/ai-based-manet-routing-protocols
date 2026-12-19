#include "aomdv-routing-protocol.h"

#include "ns3/boolean.h"
#include "ns3/inet-socket-address.h"
#include "ns3/ipv4-l3-protocol.h"
#include "ns3/log.h"
#include "ns3/node.h"
#include "ns3/packet.h"
#include "ns3/pointer.h"
#include "ns3/simulator.h"
#include "ns3/socket-factory.h"
#include "ns3/nstime.h"
#include "ns3/udp-socket-factory.h"
#include "ns3/uinteger.h"
#include "ns3/double.h"       
#include "ns3/boolean.h"      
#include "ns3/uinteger.h"    
#include "aomdv-metrics-logger.h"  
#include "ns3/energy-source.h" 
#include "ns3/udp-header.h"

namespace ns3
{
namespace aomdv
{

NS_LOG_COMPONENT_DEFINE("AomdvRoutingProtocol");
NS_OBJECT_ENSURE_REGISTERED(RoutingProtocol);

TypeId
RoutingProtocol::GetTypeId()
{
    static TypeId tid = TypeId("ns3::aomdv::RoutingProtocol")
                            .SetParent<Ipv4RoutingProtocol>()
                            .SetGroupName("Aomdv")
                            .AddConstructor<RoutingProtocol>()
                            .AddAttribute("MaxPaths",
                                          "Maximum number of alternate paths per destination",
                                          UintegerValue(3),
                                          MakeUintegerAccessor(&RoutingProtocol::m_maxPaths),
                                          MakeUintegerChecker<uint32_t>(1, 8))
                            .AddAttribute("TxRangeMeters",
                                          "Transmission range in meters",
                                          DoubleValue(150.0),
                                          MakeDoubleAccessor(&RoutingProtocol::m_txRange),
                                          MakeDoubleChecker<double>(0.0))
                            .AddAttribute("ActiveRouteTimeout",
                                          "Period of time a route is considered valid",
                                          TimeValue(Seconds(30)),
                                          MakeTimeAccessor(&RoutingProtocol::m_activeRouteTimeout),
                                          MakeTimeChecker())
                            .AddAttribute("PathDiscoveryTime",
                                          "Upper bound on route discovery time",
                                          TimeValue(Seconds(5)),
                                          MakeTimeAccessor(&RoutingProtocol::m_pathDiscoveryTime),
                                          MakeTimeChecker())
                            .AddAttribute("HelloInterval",
                                          "HELLO messages emission interval",
                                          TimeValue(Seconds(1)),
                                          MakeTimeAccessor(&RoutingProtocol::m_helloInterval),
                                          MakeTimeChecker())
                            .AddAttribute("EnableHello",
                                          "Enable/disable HELLO messages",
                                          BooleanValue(false),
                                          MakeBooleanAccessor(&RoutingProtocol::m_enableHello),
                                          MakeBooleanChecker())
                            .AddAttribute ("EnableQLearning",           // ← ADD
                                            "Enable Q-learning path selection (true) vs. plain energy-aware AOMDV (false)",
                                            BooleanValue (true),
                                            MakeBooleanAccessor (&RoutingProtocol::m_qlearningEnabled),
                                            MakeBooleanChecker ())
                            .AddAttribute ("QLearningAlpha",            
                                "Q-learning learning rate",
                                DoubleValue (0.1),
                                MakeDoubleAccessor (&RoutingProtocol::m_qlAlpha),
                                MakeDoubleChecker<double> (0.0, 1.0))
                            .AddAttribute ("QLearningEpsilon",          // ← ADD
                                "Q-learning initial exploration rate",
                                DoubleValue (0.3),
                                MakeDoubleAccessor (&RoutingProtocol::m_qlEpsilonInitial),
                                MakeDoubleChecker<double> (0.0, 1.0))
                            .AddAttribute ("QLearningEpsilonDecay",     // ← ADD
                                "Linearly decay epsilon to 0.05 over 60 s",
                                BooleanValue (true),
                                MakeBooleanAccessor (&RoutingProtocol::m_qlEpsilonDecay),
                                MakeBooleanChecker ())
                            .AddAttribute("MaxQueueLen",
                                          "Maximum number of packets to queue while discovering route",
                                          UintegerValue(64),
                                          MakeUintegerAccessor(&RoutingProtocol::m_maxQueueLen),
                                          MakeUintegerChecker<uint32_t>());
    return tid;
}

RoutingProtocol::RoutingProtocol()
{
    m_uniformRandomVariable = CreateObject<UniformRandomVariable>();
}

RoutingProtocol::~RoutingProtocol() = default;

void
RoutingProtocol::SetIpv4(Ptr<Ipv4> ipv4)
{
    NS_ASSERT(ipv4);
    NS_ASSERT(!m_ipv4);
    m_ipv4 = ipv4;
    Simulator::ScheduleNow(&RoutingProtocol::Start, this);
}

void
RoutingProtocol::Start()
{
    NS_LOG_FUNCTION(this);
    if (m_enableHello)
    {
        ScheduleHello();
    }
    SchedulePurge();
    m_routingTable.SetLoggingContext (GetObject<Node> (),
                                  m_ipv4->GetAddress (1, 0).GetLocal (),
                                  m_txRange);

    Ptr<Node> localNode = GetObject<Node> ();
    Ipv4Address selfAddr = m_ipv4->GetAddress (1, 0).GetLocal ();
    m_routingTable.SetLoggingContext (localNode, selfAddr, m_txRange);

}

Ptr<Ipv4Route>
RoutingProtocol::RouteOutput(Ptr<Packet> p,const Ipv4Header& header,
    Ptr<NetDevice> oif,Socket::SocketErrno& sockerr)
{
    (void)p;
    Ipv4Address dst = header.GetDestination();

    // Only AOMDV's own sockets are bound to a device. Their packets (HELLO,
    // RREP) are one-hop: send directly, with no lookup, discovery or Q-learning.
    if (oif)
    {
        int32_t ifIndex = m_ipv4->GetInterfaceForDevice(oif);
        Ptr<Ipv4Route> route = Create<Ipv4Route>();
        route->SetDestination(dst);
        route->SetGateway(Ipv4Address::GetZero());
        route->SetSource(m_ipv4->GetAddress(ifIndex, 0).GetLocal());
        route->SetOutputDevice(oif);
        sockerr = Socket::ERROR_NOTERROR;
        return route;
    }

    if (dst.IsMulticast() || dst.IsBroadcast())
    {
        sockerr = Socket::ERROR_NOROUTETOHOST;
        return nullptr;
    }

    m_qTables.try_emplace (dst.Get (), m_qlAlpha, m_qlEpsilonInitial);

    if (m_qlEpsilonDecay)
    {
        double now = Simulator::Now ().GetSeconds ();
        double eps = std::max (0.05,
                    m_qlEpsilonInitial
                    - (m_qlEpsilonInitial - 0.05) * std::min (now, 60.0) / 60.0);
        m_qTables[dst.Get ()].SetEpsilon (eps);
    }

    RoutingTableEntry entry;
    if (m_routingTable.LookupRoute(dst, entry))
    {
        
        AomdvPath best(Ipv4Address::GetZero(), 0, Seconds(0));
        auto paths = entry.GetAllPaths ();                // std::list<AomdvPath>
        bool found = false;

        // ── Q-learning path selection ──
        if (m_qlearningEnabled && !paths.empty ())
        {
            std::vector<AomdvPath> cand (paths.begin (), paths.end ());
            std::vector<uint32_t>  bins;

            Ipv4Address localAddr = m_ipv4->GetAddress (1, 0).GetLocal ();
            for (const auto& p : cand)
            {
                float raw[ENC_N_FEATURES], latent[ENC_LATENT];
                // Feature order MUST match Python training
                // [energy_frac, link_quality, density_norm, hop_count_n]
                // (autoencoder.py prints KEEP order — adapt here if it changes)
                int idx = 0;
                // energy_frac (bottleneck)
                float en = 1.0f;
                for (const auto& h : p.hops)
                    en = std::min (en, (float)EnergyFractionOfAddress (h));
                raw[idx++] = en;                                            // energy
                raw[idx++] = (float)m_routingTable.GetLinkQuality (localAddr, p.nextHop); // link
                raw[idx++] = (float)m_routingTable.GetDensity (GetObject<Node> ());    // density
                raw[idx++] = std::min (1.0f, (float)p.hopCount / ENC_MAX_HOPS);    // hop

                StateEncoder::Encode (raw, latent);
                bins.push_back (StateEncoder::ToBin (latent));
                NS_LOG_UNCOND ("[QL-BIN] dst=" << dst << " nCand=" << cand.size ()
                               << " via=" << p.nextHop
                               << " energy=" << raw[0] << " link=" << raw[1]
                               << " density=" << raw[2] << " hop=" << raw[3]
                               << " bin=" << bins.back ());
            }

            uint32_t chosenIdx = m_qTables[dst.Get ()].Select (bins);
            best = cand[chosenIdx];
            found = true;

            // Record pending decision + schedule timeout
            PendingDecision pd;
            pd.dst          = dst;
            pd.nextHop      = best.nextHop;
            pd.bin          = bins[chosenIdx];
            pd.sentTime     = Simulator::Now ();
            pd.timeoutEvent = Simulator::Schedule (Seconds (m_qTimeoutSeconds),
                                                &RoutingProtocol::OnDeliveryTimeout,
                                                this, dst.Get ());
            m_pending[dst.Get ()].push_back (pd);

            NS_LOG_DEBUG ("QL select: dst=" << dst << " bin=" << pd.bin
                        << " q=" << m_qTables[dst.Get ()].GetQ (pd.bin)
                        << " (of " << cand.size () << " candidates)");
            NS_LOG_UNCOND ("[QL] dst=" << dst
                        << " candidates=" << cand.size ());
        }
        else
        {
            found = entry.GetBestPath (best);
        }

        if (found) {
         
            Ptr<Ipv4Route> route = BuildRoute(dst, best);
            sockerr = Socket::ERROR_NOTERROR;
            if (MetricsLogger::IsEnabled ())
            {
                m_routingTable.LogMetricsForDestination (dst);
            }
            return route;
        }

    }

    RequestRouteDiscovery(dst);
    sockerr = Socket::ERROR_NOROUTETOHOST;

    return nullptr;
}

bool
RoutingProtocol::RouteInput(Ptr<const Packet> p,const Ipv4Header& header, Ptr<const NetDevice> idev,
    const UnicastForwardCallback& ucb,const MulticastForwardCallback& mcb,const LocalDeliverCallback& lcb,
    const ErrorCallback& ecb)
{
    (void)mcb;
    (void)ecb;
    
    // (The reply packet arrives at this node destined to itself.)
        if (m_qlearningEnabled &&
            p->GetSize () > 0 &&
            header.GetDestination () == m_ipv4->GetAddress (1, 0).GetLocal ())
        {
            // Peek at UDP source port to confirm it's a reply (port 9 = echo server)
            Ptr<Packet> copy = p->Copy ();
            if (header.GetProtocol () == 17)   // UDP
            {
                UdpHeader udp;
                copy->RemoveHeader (udp);
                if (udp.GetSourcePort () == 9)
                {
                    ProcessFeedback (header.GetSource ()); // RTT in seconds
                }
            }
        }

    Ipv4Address dst = header.GetDestination();
    uint32_t iif = m_ipv4->GetInterfaceForDevice(idev);

    if (m_ipv4->IsDestinationAddress(dst, iif))
    {
        lcb(p, header, iif);
        return true;
    }

    RoutingTableEntry entry;
    if (m_routingTable.LookupRoute(dst, entry))
    {
        AomdvPath best(Ipv4Address::GetZero(), 0, Seconds(0));
        if (entry.GetBestPath(best))
        {
            Ptr<Ipv4Route> route = BuildRoute(dst, best);
            ucb(route, p, header);
            return true;
        }
    }

    RequestRouteDiscovery(dst);
    return false;
}

void
RoutingProtocol::ProcessRreq(const RreqHeader& rreqHeader, Ipv4Address receiver, Ipv4Address src)
{
    // Loop check: ignore a RREQ that has already been through this node
    // (this includes the origin hearing its own RREQ rebroadcast).
    for (const auto& hop : rreqHeader.GetHopList())
    {
        if (IsMyOwnAddress(hop))
        {
            return;
        }
    }

    auto key = std::make_pair(rreqHeader.GetOrigin(), rreqHeader.GetId());
    auto it = m_rreqSeenTable.find(key);
    bool duplicate = it != m_rreqSeenTable.end() && Simulator::Now() < it->second;
    bool isDestination = IsMyOwnAddress(rreqHeader.GetDst());

    // Intermediate nodes use only the first copy. The destination also
    // examines later copies, to find alternate paths.
    if (duplicate && !isDestination)
    {
        return;
    }
    m_rreqSeenTable[key] = Simulator::Now() + m_pathDiscoveryTime;

    if (isDestination)
    {
        const auto& path = rreqHeader.GetHopList(); // origin ... previous node
        if (path.empty())
        {
            return;
        }
        Ipv4Address firstHop = path.size() > 1 ? path[1] : receiver;

        // Accept at most m_maxPaths copies, each with a different first hop
        // (next to the origin) and last hop (next to this node).
        auto& used = m_replyTable[key];
        if (used.size() >= m_maxPaths)
        {
            return;
        }
        for (const auto& [first, last] : used)
        {
            if (first == firstHop || last == src)
            {
                return;
            }
        }
        used.emplace_back(firstHop, src);
    }

    RreqHeader rreqCopy = rreqHeader;
    rreqCopy.IncrementHopCount();
    
    RoutingTableEntry toOrigin;
    bool found = m_routingTable.LookupRoute(rreqCopy.GetOrigin(), toOrigin);
    if (!found)
    {
        toOrigin = RoutingTableEntry(rreqCopy.GetOrigin(), rreqCopy.GetOriginSeqNo());
    }
    else if (rreqCopy.GetOriginSeqNo() > toOrigin.GetSeqNo())
    {
        toOrigin.SetSeqNo(rreqCopy.GetOriginSeqNo());
        toOrigin.InvalidateAllPaths(); // newer request: drop the old paths
        toOrigin.SetAdvertisedHopCount(rreqCopy.GetHopCount());
    }

    Time expire = Simulator::Now() + m_activeRouteTimeout;
    toOrigin.AddPath(src, rreqCopy.GetHopCount(), expire, rreqCopy.GetHopList());
    if (found)
    {
        m_routingTable.Update(toOrigin);
    }
    else
    {
        m_routingTable.AddEntry(toOrigin);
    }

    if (isDestination)
    {
        // One new sequence number per request, shared by all its replies.
        if (m_replyTable[key].size() == 1)
        {
            if (rreqCopy.GetDstSeqNo() > m_seqNo)
            {
                m_seqNo = rreqCopy.GetDstSeqNo();
            }
            m_seqNo++;
        }
        SendReply(rreqCopy, toOrigin);
        return;
    }

    // Only the destination replies: a cached route does not carry the full
    // hop list, so an intermediate reply would report a wrong path.

    // Add this node before the next one receives the RREQ.
    rreqCopy.AddHop(receiver);

    for (auto& [socket, iface] : m_socketAddresses)
    {
        (void)iface;
        Ptr<Packet> packet = Create<Packet>();
        packet->AddHeader(rreqCopy);
        packet->AddHeader(TypeHeader(AOMDVTYPE_RREQ));
        // Random delay so that neighbours do not rebroadcast at the same instant.
        Ptr<Socket> out = socket;
        Simulator::Schedule(MilliSeconds(m_uniformRandomVariable->GetInteger(0, 10)),
                            [out, packet]() {
                                out->SendTo(packet,
                                            0,
                                            InetSocketAddress(Ipv4Address("255.255.255.255"),
                                                              AOMDV_PORT));
                            });
    }
}

void
RoutingProtocol::ProcessRrep(RrepHeader rrepHeader, Ipv4Address receiver, Ipv4Address src)
{
    NS_LOG_UNCOND ("[FIX-TRACE-3 ProcessRrep ENTER] size="
               << rrepHeader.GetHopList ().size ());
    Ipv4Address dst = rrepHeader.GetDst();
    Ipv4Address origin = rrepHeader.GetOrigin();

    rrepHeader.IncrementHopCount();

    RoutingTableEntry toDst;
    bool found = m_routingTable.LookupRoute(dst, toDst);
    if (!found)
    {
        toDst = RoutingTableEntry(dst, rrepHeader.GetDstSeqNo());
    }
    else if (rrepHeader.GetDstSeqNo() > toDst.GetSeqNo())
    {
        toDst.SetSeqNo(rrepHeader.GetDstSeqNo());
        toDst.InvalidateAllPaths(); // newer reply: drop the old paths
        toDst.SetAdvertisedHopCount(rrepHeader.GetHopCount());
    }

    Time expire = Simulator::Now() + rrepHeader.GetLifeTime();
    toDst.AddPath(src, rrepHeader.GetHopCount(), expire,rrepHeader.GetHopList());
    NS_LOG_UNCOND ("[TRACE-4 ProcessRrep->AddPath] dst=" << rrepHeader.GetDst ()
               << " hopList.size()=" << rrepHeader.GetHopList ().size ()
               << " hopCount=" << rrepHeader.GetHopCount ());

    if (found)
    {
        m_routingTable.Update(toDst);
    }
    else
    {
        m_routingTable.AddEntry(toDst);
    }

    if (IsMyOwnAddress(origin))
    {
        NS_LOG_INFO("AOMDV installed path to " << dst << " via " << src);
        return;
    }

    // Send the reply back along the route its request took.
    const auto& route = rrepHeader.GetRoute();
    Ipv4Address nextHop = Ipv4Address::GetZero();
    for (std::size_t k = 1; k < route.size(); ++k)
    {
        if (route[k] == receiver)
        {
            nextHop = route[k - 1];
            break;
        }
    }
    if (nextHop == Ipv4Address::GetZero())
    {
        return;
    }
    // Add this node only now, so it is not part of its own stored path.
    rrepHeader.AddHop(receiver);

    ForwardReply(rrepHeader, nextHop, receiver);
}

void
RoutingProtocol::ProcessRerr(const RerrHeader& rerrHeader, Ipv4Address src)
{
    RerrHeader propagate;

    for (const auto& [dst, seq] : rerrHeader.GetUnreachableNodes())
    {
        if (m_routingTable.InvalidateRoute(dst, seq))
        {
            propagate.AddUnreachableNode(dst, seq);
        }
    }

    auto brokenAffected = m_routingTable.InvalidateRoutesWithNextHop(src);
    for (const auto& [dst, seq] : brokenAffected)
    {
        propagate.AddUnreachableNode(dst, seq);
    }

    if (propagate.IsEmpty())
    {
        return;
    }

    Ptr<Packet> packet = Create<Packet>();
    packet->AddHeader(propagate);
    packet->AddHeader(TypeHeader(AOMDVTYPE_RERR));

    for (auto& [socket, iface] : m_socketAddresses)
    {
        (void)iface;
        socket->SendTo(packet->Copy(),
                       0,
                       InetSocketAddress(Ipv4Address("255.255.255.255"), AOMDV_PORT));
    }
}

void
RoutingProtocol::SendReply(const RreqHeader& rreqHeader, RoutingTableEntry& toOrigin)
{
    RrepHeader rrep;
    rrep.SetDst(rreqHeader.GetDst());
    rrep.SetOrigin(rreqHeader.GetOrigin());
    rrep.SetDstSeqNo(m_seqNo);
    rrep.SetHopCount(0);
    rrep.SetLifeTime(m_myRouteTimeout);
    rrep.AddHop (rreqHeader.GetDst());
    rrep.SetRoute (rreqHeader.GetHopList ());
    NS_LOG_UNCOND ("[FIX-TRACE-1 SendReply] after AddHop: size="
                << rrep.GetHopList ().size ()
                << " hopCount=" << rrep.GetHopCount ()
                << " dst=" << rrep.GetDst ());
    

    (void)toOrigin;
    if (rreqHeader.GetHopList().empty())
    {
        return;
    }
    // The neighbour this copy of the request came from.
    Ipv4Address nextHop = rreqHeader.GetHopList().back();

    for (auto& [socket, iface] : m_socketAddresses)
    {
        (void)iface;
        Ptr<Packet> packet = Create<Packet>();
        packet->AddHeader(rrep);
        packet->AddHeader(TypeHeader(AOMDVTYPE_RREP));
        socket->SendTo(packet, 0, InetSocketAddress(nextHop, AOMDV_PORT));
        break;
    }
}

void
RoutingProtocol::ForwardReply(RrepHeader& rrepHeader, Ipv4Address nextHop,Ipv4Address localAddress)
{

        NS_LOG_UNCOND ("[FIX-TRACE-4 ForwardReply ENTER] size="
                   << rrepHeader.GetHopList ().size ());

    for (auto& [socket, iface] : m_socketAddresses)
    {
                NS_LOG_UNCOND ("[TRACE-3 ForwardReply] forwarding via " << nextHop
               << " hopList.size()=" << rrepHeader.GetHopList ().size ()
               << " hopCount=" << rrepHeader.GetHopCount ());
        Ptr<Packet> packet = Create<Packet>();
        packet->AddHeader(rrepHeader);
        packet->AddHeader(TypeHeader(AOMDVTYPE_RREP));
        socket->SendTo(packet, 0, InetSocketAddress(nextHop, AOMDV_PORT));
        break;
    }
}

void
RoutingProtocol::SendRerr(Ipv4Address brokenLink)
{
    RerrHeader rerr;
    auto affected = m_routingTable.InvalidateRoutesWithNextHop(brokenLink);
    for (const auto& [dst, seq] : affected)
    {
        rerr.AddUnreachableNode(dst, seq);
    }

    if (rerr.IsEmpty())
    {
        return;
    }

    Ptr<Packet> packet = Create<Packet>();
    packet->AddHeader(rerr);
    packet->AddHeader(TypeHeader(AOMDVTYPE_RERR));

    for (auto& [socket, iface] : m_socketAddresses)
    {
        (void)iface;
        socket->SendTo(packet->Copy(),
                       0,
                       InetSocketAddress(Ipv4Address("255.255.255.255"), AOMDV_PORT));
    }
}

void
RoutingProtocol::SendHello()
{
    for (auto& [socket, iface] : m_socketAddresses)
    {
        RrepHeader hello;
        hello.SetDst(iface.GetLocal());
        hello.SetOrigin(iface.GetLocal());
        hello.SetDstSeqNo(m_seqNo);
        hello.SetHopCount(0);
        hello.SetLifeTime(Seconds(1.5) * m_helloInterval.GetSeconds());

        Ptr<Packet> packet = Create<Packet>();
        packet->AddHeader(hello);
        packet->AddHeader(TypeHeader(AOMDVTYPE_HELLO));
        socket->SendTo(packet, 0, InetSocketAddress(iface.GetBroadcast(), AOMDV_PORT));
    }
}

void
RoutingProtocol::RecvAomdv(Ptr<Socket> socket)
{
    Address sourceAddress;
    Ptr<Packet> packet = socket->RecvFrom(sourceAddress);
    InetSocketAddress inetSrc = InetSocketAddress::ConvertFrom(sourceAddress);
    Ipv4Address src = inetSrc.GetIpv4();
    m_lastHeard[src] = Simulator::Now(); // any AOMDV packet proves the link is up

    Ipv4InterfaceAddress iface;
    auto it = m_socketAddresses.find(socket);
    if (it != m_socketAddresses.end())
    {
        iface = it->second;
    }

    TypeHeader typeHdr;
    packet->RemoveHeader(typeHdr);
    if (!typeHdr.IsValid())
    {
        return;
    }

    switch (typeHdr.Get())
    {
    case AOMDVTYPE_RREQ:
    {
        RreqHeader rreq;
        packet->RemoveHeader(rreq);
        ProcessRreq(rreq, iface.GetLocal(), src);
        break;
    }
    case AOMDVTYPE_RREP:
    {
        RrepHeader rrep;
        packet->RemoveHeader(rrep);
        NS_LOG_UNCOND ("[FIX-TRACE-2 RecvRREP] after deserialize: size="
                    << rrep.GetHopList ().size ()
                    << " hopCount=" << rrep.GetHopCount ());
        ProcessRrep(rrep, iface.GetLocal(), src);
        break;
    }
    case AOMDVTYPE_HELLO:
    {
        RrepHeader hello;
        packet->RemoveHeader(hello);

        RoutingTableEntry oneHop;
        bool found = m_routingTable.LookupRoute(src, oneHop);
        if (!found)
        {
            oneHop = RoutingTableEntry(src, hello.GetDstSeqNo());
        }
        else if (hello.GetDstSeqNo() > oneHop.GetSeqNo())
        {
            oneHop.SetSeqNo(hello.GetDstSeqNo());
        }

        oneHop.AddPath(src, 1, Simulator::Now() + hello.GetLifeTime(), hello.GetHopList());
        if (found)
        {
            m_routingTable.Update(oneHop);
        }
        else
        {
            m_routingTable.AddEntry(oneHop);
        }
        break;
    }
    case AOMDVTYPE_RERR:
    {
        RerrHeader rerr;
        packet->RemoveHeader(rerr);
        ProcessRerr(rerr, src);
        break;
    }
    default:
        break;
    }
}

void
RoutingProtocol::SendRequest(Ipv4Address dst)
{
    m_seqNo++;
    m_requestId++;

    RreqHeader rreq;
    rreq.SetDst(dst);
    rreq.SetDstSeqNo(0);
    rreq.SetId(m_requestId);
    rreq.SetHopCount(0);


    for (const auto& [socket, iface] : m_socketAddresses)
    {
        (void)socket;
        rreq.SetOrigin(iface.GetLocal());
        rreq.SetOriginSeqNo(m_seqNo);
        rreq.AddHop(iface.GetLocal()); // the origin is the first entry
        break;
    }

    for (auto& [socket, iface] : m_socketAddresses)
    {
        (void)iface;
        Ptr<Packet> packet = Create<Packet>();
        packet->AddHeader(rreq);
        packet->AddHeader(TypeHeader(AOMDVTYPE_RREQ));
        socket->SendTo(packet, 0, InetSocketAddress(Ipv4Address("255.255.255.255"), AOMDV_PORT));
    }

    NS_LOG_INFO("AOMDV sent RREQ for " << dst << " id=" << m_requestId);
}

void
RoutingProtocol::RequestRouteDiscovery(Ipv4Address dst)
{
    auto it = m_lastRreqTime.find(dst);
    if (it != m_lastRreqTime.end() && (Simulator::Now() - it->second) < MilliSeconds(50))
    {
        return;
    }

    m_lastRreqTime[dst] = Simulator::Now();
    SendRequest(dst);
}

void
RoutingProtocol::NotifyInterfaceUp(uint32_t iface)
{
    Ptr<Ipv4L3Protocol> l3 = m_ipv4->GetObject<Ipv4L3Protocol>();
    if (l3->GetNAddresses(iface) == 0)
    {
        return;
    }

    Ipv4InterfaceAddress ifaceAddr = l3->GetAddress(iface, 0);
    if (ifaceAddr.GetLocal() == Ipv4Address("127.0.0.1"))
    {
        return;
    }

    Ptr<Socket> socket = Socket::CreateSocket(m_ipv4->GetObject<Node>(), UdpSocketFactory::GetTypeId());
    socket->SetAllowBroadcast(true);
    socket->BindToNetDevice(l3->GetNetDevice(iface));
    socket->Bind(InetSocketAddress(Ipv4Address::GetAny(), AOMDV_PORT));
    socket->SetRecvCallback(MakeCallback(&RoutingProtocol::RecvAomdv, this));

    m_socketAddresses.emplace(socket, ifaceAddr);
}

void
RoutingProtocol::NotifyInterfaceDown(uint32_t iface)
{
    Ptr<Ipv4L3Protocol> l3 = m_ipv4->GetObject<Ipv4L3Protocol>();
    for (auto it = m_socketAddresses.begin(); it != m_socketAddresses.end(); ++it)
    {
        if (l3->GetInterfaceForAddress(it->second.GetLocal()) == static_cast<int32_t>(iface))
        {
            it->first->Close();
            m_socketAddresses.erase(it);
            break;
        }
    }
}

void
RoutingProtocol::NotifyAddAddress(uint32_t iface, Ipv4InterfaceAddress address)
{
    (void)iface;
    (void)address;
}

void
RoutingProtocol::NotifyRemoveAddress(uint32_t iface, Ipv4InterfaceAddress address)
{
    (void)iface;
    (void)address;
}

void
RoutingProtocol::PrintRoutingTable(Ptr<OutputStreamWrapper> stream, Time::Unit unit) const
{
    (void)unit;
    m_routingTable.Print(stream);
}

bool
RoutingProtocol::IsMyOwnAddress(Ipv4Address src) const
{
    for (const auto& [socket, iface] : m_socketAddresses)
    {
        (void)socket;
        if (iface.GetLocal() == src)
        {
            return true;
        }
    }
    return false;
}

Ipv4Address
RoutingProtocol::GetLocalAddress(Ptr<Socket> socket) const
{
    auto it = m_socketAddresses.find(socket);
    if (it != m_socketAddresses.end())
    {
        return it->second.GetLocal();
    }
    return Ipv4Address::GetZero();
}

Ptr<Ipv4Route>
RoutingProtocol::BuildRoute(Ipv4Address dst, const AomdvPath& path) const
{
    Ptr<Ipv4Route> route = Create<Ipv4Route>();
    route->SetDestination(dst);
    route->SetGateway(path.nextHop);

    for (const auto& [socket, iface] : m_socketAddresses)
    {
        (void)socket;
        int32_t ifIndex = m_ipv4->GetInterfaceForAddress(iface.GetLocal());
        if (ifIndex >= 0)
        {
            route->SetSource(iface.GetLocal());
            route->SetOutputDevice(m_ipv4->GetNetDevice(static_cast<uint32_t>(ifIndex)));
            break;
        }
    }

    return route;
}

void
RoutingProtocol::ScheduleHello()
{
    m_helloTimer.SetFunction(&RoutingProtocol::HelloTimerExpire, this);
    // Random offset so that all nodes do not send HELLOs at the same instant.
    m_helloTimer.Schedule(m_helloInterval +
                          MilliSeconds(m_uniformRandomVariable->GetInteger(0, 100)));
}

void
RoutingProtocol::HelloTimerExpire()
{
    SendHello();
    m_helloTimer.Cancel();
    ScheduleHello();
}

void
RoutingProtocol::SchedulePurge()
{
    m_purgeTimer.SetFunction(&RoutingProtocol::PurgeTimerExpire, this);
    m_purgeTimer.Schedule(MilliSeconds(300));
}

void
RoutingProtocol::PurgeTimerExpire()
{
    // A neighbour silent for several HELLO intervals is gone: stop using it.
    if (m_enableHello)
    {
        for (auto it = m_lastHeard.begin(); it != m_lastHeard.end();)
        {
            if (Simulator::Now() - it->second > MilliSeconds(1200))
            {
                m_routingTable.InvalidateRoutesWithNextHop(it->first);
                it = m_lastHeard.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
    m_routingTable.Purge();
    m_purgeTimer.Cancel();
    SchedulePurge();
}

int64_t
RoutingProtocol::AssignStreams(int64_t stream)
{
    m_uniformRandomVariable->SetStream(stream);
    return 1;
}

// called when a pending decision times out (= no reply arrived)
void
RoutingProtocol::OnDeliveryTimeout (uint32_t dstKey)
{
    auto it = m_pending.find (dstKey);
    if (it == m_pending.end () || it->second.empty ()) return;

    PendingDecision pd = it->second.front ();
    it->second.pop_front ();

    // Negative reward: -1.0 for loss
    m_qTables[dstKey].Update (pd.bin, -1.0);

    NS_LOG_DEBUG ("QL timeout: dst=" << pd.dst << " bin=" << pd.bin
                  << " reward=-1.0 q=" << m_qTables[dstKey].GetQ (pd.bin));
}

// called when a reply arrives (delivery confirmed)
void
RoutingProtocol::ProcessFeedback (Ipv4Address from)
{
    uint32_t key = from.Get ();
    auto it = m_pending.find (key);
    if (it == m_pending.end () || it->second.empty ()) return;

    PendingDecision pd = it->second.front ();
    it->second.pop_front ();
    Simulator::Cancel (pd.timeoutEvent);

    Time rtt = Simulator::Now () - pd.sentTime;
    double delay_s = rtt.GetSeconds ();
    double reward  = 1.0 - 0.3 * std::min (delay_s, 0.5) / 0.5;

    m_qTables[key].Update (pd.bin, reward);

    NS_LOG_DEBUG ("QL feedback: from=" << from << " bin=" << pd.bin
                  << " rtt=" << delay_s << "s reward=" << reward
                  << " q=" << m_qTables[key].GetQ (pd.bin));
}

void
RoutingProtocol::DumpQTables (std::ostream& os) const
{
    if (m_qTables.empty ())
    {
        os << "  (no Q-tables built — no decisions made)\n";
        return;
    }

    for (const auto& [dstKey, ql] : m_qTables)
    {
        Ipv4Address dst (dstKey);
        os << "  to " << dst
           << "  binsVisited=" << ql.Size ()
           << "  epsilon=" << ql.GetEpsilon () << "\n";
    }
}

} // namespace aomdv
} // namespace ns3