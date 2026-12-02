#include "aomdv-rtable.h"

#include "aomdv-rtable.h"
#include "aomdv-metrics-logger.h"       // ← ADD

#include "ns3/log.h"
#include "ns3/simulator.h"
#include "ns3/ipv4-address.h"
#include "ns3/ipv4.h"
#include "ns3/node.h"                   // ← ADD
#include "ns3/node-list.h"              // ← ADD (already there if you used NodeList)
#include "ns3/mobility-model.h"         // ← ADD (for GetDistanceFrom)
#include "ns3/queue.h"                  // ← ADD
#include "ns3/packet.h"                 // ← ADD
#include "ns3/energy-source.h"          // ← ADD
#include "ns3/energy-source-container.h"
#include "ns3/ptr.h"
#include "ns3/wifi-net-device.h"
#include "ns3/wifi-mac.h"
#include "ns3/wifi-mac-queue.h"      
#include "ns3/qos-utils.h"   
#include "ns3/basic-energy-source.h"     


#include <cmath>
#include <unordered_map>  
      
namespace ns3
{
    namespace {

std::unordered_map<uint32_t, Ptr<ns3::energy::EnergySource>> g_energyByNodeId;

// ─── KEEP your existing NodeMap() — user confirmed it works ───
// (don't touch it, it builds Ipv4Address → Ptr<Node> correctly)

} // anon namespace
namespace aomdv
{

NS_LOG_COMPONENT_DEFINE("AomdvRoutingTable");

RoutingTableEntry::RoutingTableEntry(Ipv4Address dst, uint32_t seqNo)
    : m_dst(dst),
      m_seqNo(seqNo),
      m_advertisedHopCount(0)
{
}

Ipv4Address
RoutingTableEntry::GetDestination() const
{
    return m_dst;
}

uint32_t
RoutingTableEntry::GetSeqNo() const
{
    return m_seqNo;
}

void
RoutingTableEntry::SetSeqNo(uint32_t s)
{
    m_seqNo = s;
}
/*
namespace {

// Link quality = max(0, 1 - distance/range). Returns 1.0 if positions unknown.
double
LinkQuality (Ipv4Address a, Ipv4Address b, double txRange)
{
    if (txRange <= 0.0) return 1.0;
    Ptr<Node> na =  a
    Ptr<Node> nb = ...;
    if (!na || !nb) return 1.0;
    Ptr<MobilityModel> ma = na->GetObject<MobilityModel> ();
    Ptr<MobilityModel> mb = nb->GetObject<MobilityModel> ();
    if (!ma || !mb) return 1.0;
    double d = ma->GetDistanceFrom (mb);
    return std::max (0.0, 1.0 - d / txRange);
}

// Congestion = queue occupancy / max queue size, in [0,1].
double
Congestion (Ipv4Address addr)
{
    Ptr<Node> n = 
    if (!n) return 0.0;
    for (uint32_t i = 0; i < n->GetNDevices (); ++i)
    {
        Ptr<WifiNetDevice> wd = DynamicCast<WifiNetDevice> (n->GetDevice (i));
        if (!wd) continue;
        Ptr<WifiMac> mac = wd->GetMac ();
        if (!mac) continue;
        Ptr<Queue<Packet>> q = mac->GetQueue ();
        if (!q) continue;
        double max = q->GetMaxSize ().GetValue ();
        if (max <= 0.0) return 0.0;
        return std::min (1.0, q->GetNPackets () / max);
    }
    return 0.0;
}

// Density = neighbors within range / (N-1).
double
Density (Ptr<Node> self, double txRange)
{
    Ptr<MobilityModel> myMm = self->GetObject<MobilityModel> ();
    if (!myMm || txRange <= 0.0) return 0.0;
    uint32_t n = NodeList::GetNNodes ();
    if (n <= 1) return 0.0;
    uint32_t neighbors = 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        Ptr<Node> other = NodeList::GetNode (i);
        if (other == self) continue;
        Ptr<MobilityModel> mm = other->GetObject<MobilityModel> ();
        if (!mm) continue;
        if (myMm->GetDistanceFrom (mm) <= txRange) ++neighbors;
    }
    return static_cast<double> (neighbors) / (n - 1);
}

} // anon namespace
*/


bool
RoutingTableEntry::AddPath (Ipv4Address nextHop,
                            uint32_t    hopCount,
                            Time        expire,
                            const std::vector<Ipv4Address>& hops)
{
    if (m_paths.empty ())
    {
        m_advertisedHopCount = hopCount;
    }
    else if (hopCount > m_advertisedHopCount + 2)
    {
        NS_LOG_DEBUG ("AOMDV rejected path via " << nextHop
                      << " hopCount=" << hopCount
                      << " advertisedHopCount=" << m_advertisedHopCount);
        return false;
    }

    for (auto& p : m_paths)
    {
        if (p.nextHop == nextHop)
        {
            p.hopCount   = hopCount;
            p.expireTime = expire;
            p.valid      = true;
            if (!hops.empty ())
                p.hops = hops;          
            return true;
        }
    }

    AomdvPath p (nextHop, hopCount, expire);
    p.valid = true;

    if (hops.empty ())
        p.hops.push_back (nextHop);
    else
        p.hops = hops;

    m_paths.push_back (p);              // ← ONE insertion only (emplace_back removed)

    if (hopCount > m_advertisedHopCount)
        m_advertisedHopCount = hopCount;

    return true;
}


static const std::unordered_map<uint32_t, Ptr<Node>>&
NodeMap ()
{
    static bool built = false;
    static std::unordered_map<uint32_t, Ptr<Node>> map;
    if (!built)
    {
        for (uint32_t i = 0; i < NodeList::GetNNodes (); ++i)
        {
            Ptr<Node> node = NodeList::GetNode (i);
            Ptr<Ipv4> ipv4 = node->GetObject<Ipv4> ();
            if (!ipv4) continue;
            for (uint32_t j = 1; j < ipv4->GetNInterfaces (); ++j)   // j=1 skips loopback
                for (uint32_t k = 0; k < ipv4->GetNAddresses (j); ++k)
                {
                    Ipv4Address a = ipv4->GetAddress (j, k).GetLocal ();
                    if (a.IsAny () || a.IsBroadcast () || a.IsMulticast ())
                        continue;
                    map[a.Get ()] = node;
                }
        }
        built = true;
    }
    return map;
}

void
RoutingTable::SetGlobalEnergySources (const ns3::energy::EnergySourceContainer& sources)
{
    g_energyByNodeId.clear ();
    for (uint32_t i = 0; i < sources.GetN (); ++i)
    {
        Ptr<ns3::energy::EnergySource> src = sources.Get (i);
        if (!src) continue;

        Ptr<Node> node = src->GetNode ();
        if (!node) continue;

        g_energyByNodeId[node->GetId ()] = src;
    }
    NS_LOG_UNCOND ("Energy cache: " << g_energyByNodeId.size () << " nodes");
}
double
EnergyFractionOfAddress (Ipv4Address addr)
{
    // 1. Resolve IPv4 → Ptr<Node> via NodeMap() (this works)
    const auto& nodeMap = NodeMap ();
    auto it = nodeMap.find (addr.Get ());
    if (it == nodeMap.end ()) return 1.0;

    Ptr<Node> node = it->second;
    if (!node) return 1.0;

    // 2. Resolve nodeId → Ptr<EnergySource> via the cache (this works)
    auto eIt = g_energyByNodeId.find (node->GetId ());
    if (eIt == g_energyByNodeId.end ()) return 1.0;

    Ptr<ns3::energy::EnergySource> src = eIt->second;
    if (!src) return 1.0;

    // 3. Read the value
    double f = src->GetEnergyFraction ();
    if (std::isnan (f) || f < 0.0) f = 0.0;
    if (f > 1.0)                   f = 1.0;
    return f;
}
double
LinkQuality (Ipv4Address a, Ipv4Address b, double txRange)
{
    if (txRange <= 0.0) return 1.0;
    Ptr<Node> na = NodeMap ().at (a.Get ());
    Ptr<Node> nb = NodeMap ().at (b.Get ());
    if (!na || !nb) return 1.0;
    Ptr<MobilityModel> ma = na->GetObject<MobilityModel> ();
    Ptr<MobilityModel> mb = nb->GetObject<MobilityModel> ();
    if (!ma || !mb) return 1.0;
    double d = ma->GetDistanceFrom (mb);
    return std::max (0.0, 1.0 - d / txRange);
}

double
Congestion (Ipv4Address addr)
{
    const auto& map = NodeMap ();
    auto it = map.find (addr.Get ());
    if (it == map.end ()) return 0.0;

    Ptr<Node> n = it->second;
    if (!n) return 0.0;

    for (uint32_t i = 0; i < n->GetNDevices (); ++i)
    {
        Ptr<WifiNetDevice> wd = DynamicCast<WifiNetDevice> (n->GetDevice (i));
        if (!wd) continue;

        Ptr<WifiMac> mac = wd->GetMac ();
        if (!mac) continue;

        // The return type of GetTxopQueue is Ptr<WifiMacQueue>, NOT Queue<Packet>.
        Ptr<WifiMacQueue> q = mac->GetTxopQueue (AC_BE);
        if (!q) continue;

        uint32_t nPkts = q->GetNPackets ();
        QueueSize maxSize = q->GetMaxSize ();

        double used = 0.0;
        double capacity = 0.0;

        if (maxSize.GetUnit () == QueueSizeUnit::PACKETS)
        {
            used     = static_cast<double> (nPkts);
            capacity = static_cast<double> (maxSize.GetValue ());
        }
        else
        {
            // Bytes-based limit: assume average 512-byte packets.
            used     = static_cast<double> (nPkts) * 512.0;
            capacity = static_cast<double> (maxSize.GetValue ());
        }

        if (capacity <= 0.0) continue;
        return std::min (1.0, used / capacity);
    }
    return 0.0;
}
double
Density (Ptr<Node> self, double txRange)
{
    Ptr<MobilityModel> myMm = self->GetObject<MobilityModel> ();
    if (!myMm || txRange <= 0.0) return 0.0;
    uint32_t n = NodeList::GetNNodes ();
    if (n <= 1) return 0.0;
    uint32_t neighbors = 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        Ptr<Node> other = NodeList::GetNode (i);
        if (other == self) continue;
        Ptr<MobilityModel> mm = other->GetObject<MobilityModel> ();
        if (!mm) continue;
        if (myMm->GetDistanceFrom (mm) <= txRange) ++neighbors;
    }
    return static_cast<double> (neighbors) / (n - 1);
}

void
RoutingTable::SetLoggingContext (Ptr<Node> node, Ipv4Address selfAddr, double txRange)
{
    m_node     = node;
    m_selfAddr = selfAddr;
    m_txRange  = txRange;
}

void
RoutingTable::LogMetricsForDestination (Ipv4Address dst) const
{
    if (!MetricsLogger::IsEnabled () || !m_node) return;

    auto it = m_ipv4AddressEntry.find (dst);
    if (it == m_ipv4AddressEntry.end ()) return;

    auto paths = it->second.GetAllPaths ();
    if (paths.empty ()) return;

    // Ask GetBestPath which one is selected (single call — no double work).
    AomdvPath chosen (Ipv4Address (), 0, Time ());
    bool haveChosen = it->second.GetBestPath (chosen);

    uint32_t nodeId = m_node->GetId ();
    double   density = Density (m_node, m_txRange);

    for (const auto& p : paths)
    {
        // Energy: min over hops, same as GetBestPath.
        double energy = 1.0;
        static uint32_t s_pathDiag = 0;
        if (s_pathDiag++ < 20)
            NS_LOG_UNCOND ("PathDump: nextHop=" << p.nextHop
                        << " hopCount=" << p.hopCount
                        << " p.hops.size()=" << p.hops.size ());
        for (const auto& h : p.hops)
            energy = std::min (energy, EnergyFractionOfAddress (h));

        double link = LinkQuality (m_selfAddr, p.nextHop, m_txRange);
        double cong = Congestion (p.nextHop);
        bool   sel  = haveChosen && (p.nextHop == chosen.nextHop);

        MetricsLogger::Log (Simulator::Now ().GetSeconds (),
                            nodeId, m_selfAddr, dst, p.nextHop, p.hopCount,
                            energy, link, cong, density, sel);
    }
}
void
RoutingTable::PrintWithEnergy (Ptr<OutputStreamWrapper> stream) const
{
    std::ostream* os = stream->GetStream ();
    *os << "\n===== AOMDV paths + energies at t="
        << Simulator::Now ().GetSeconds () << " s =====\n";

    for (const auto& [dst, entry] : m_ipv4AddressEntry)
    {
        *os << "Dest " << dst << ":\n";
        auto paths = entry.GetAllPaths ();
        if (paths.empty ())
        {
            *os << "  (no valid paths)\n";
            continue;
        }
        for (const auto& p : paths)
        {
            double minE = 1.0;
            *os << "  via " << p.nextHop
                << "  hops=" << p.hopCount
                << "  nodes: ";
            for (const auto& h : p.hops)
            {
                double e = EnergyFractionOfAddress (h);
                minE = std::min (minE, e);
                *os << h << "(" << (e * 100.0) << "%) ";
            }
            *os << " -> bottleneck=" << (minE * 100.0) << "%\n";
        }
    }
    *os << "\n";
}
/*
bool RoutingTableEntry::GetBestPath(AomdvPath& best) const
{
    bool found = false;
    for (const auto& p : m_paths)
    {
        if (!p.valid || Simulator::Now() >= p.expireTime)
        {
            continue;
        }

        if (!found || p.hopCount < best.hopCount)
        {
            best = p;
            found = true;
        }
    }
    return found;
}
*/
bool
RoutingTableEntry::GetBestPath (AomdvPath& best) const
{
    bool found = false;
    for (const auto& p : m_paths)
    {
        if (!p.valid || Simulator::Now () >= p.expireTime)
            continue;

        double energy = 1.0;
        for (const auto& hop : p.hops){
            energy = std::min (energy, EnergyFractionOfAddress (hop));
            NS_LOG_DEBUG ("GetBestPath: candidate via " << p.nextHop
              << " hopCount=" << p.hopCount
              << " p.hops.size()=" << p.hops.size()
              << " bottleneck=" << (energy * 100.0) << "%");
              }

        NS_LOG_DEBUG ("GetBestPath: candidate via " << p.nextHop
                      << " hops=" << p.hopCount
                      << " bottleneck=" << (energy * 100.0) << "%"
                      << (found && energy > best.minEnergyFraction ? "  ← new best" : ""));

        if (!found || energy > best.minEnergyFraction)
        {
            best = p;
            best.minEnergyFraction = energy;
            found = true;
        }
    }

    NS_LOG_DEBUG ("GetBestPath: selected via "
                  << (found ? best.nextHop : Ipv4Address ("0.0.0.0"))
                  << " bottleneck="
                  << (found ? best.minEnergyFraction * 100.0 : 0.0) << "%");

    return found;
}


std::list<AomdvPath>
RoutingTableEntry::GetAllPaths() const
{
    std::list<AomdvPath> valid;
    for (const auto& p : m_paths)
    {
        if (p.valid && Simulator::Now() < p.expireTime)
        {
            valid.push_back(p);
        }
    }
    return valid;
}

bool
RoutingTableEntry::Purge()
{
    m_paths.remove_if([](const AomdvPath& p) { return !p.valid || Simulator::Now() >= p.expireTime; });
    return !m_paths.empty();
}

uint32_t
RoutingTableEntry::InvalidatePaths(Ipv4Address brokenNextHop)
{
    uint32_t invalidated = 0;
    for (auto& p : m_paths)
    {
        if (p.nextHop == brokenNextHop && p.valid)
        {
            p.valid = false;
            invalidated++;
        }
    }
    return invalidated;
}

void
RoutingTableEntry::InvalidateAllPaths()
{
    for (auto& p : m_paths)
    {
        p.valid = false;
    }
}

uint32_t
RoutingTableEntry::GetAdvertisedHopCount() const
{
    return m_advertisedHopCount;
}

void
RoutingTableEntry::SetAdvertisedHopCount(uint32_t h)
{
    m_advertisedHopCount = h;
}

bool
RoutingTable::AddEntry(RoutingTableEntry& entry)
{
    auto result = m_ipv4AddressEntry.emplace(entry.GetDestination(), entry);
    return result.second;
}

bool
RoutingTable::DeleteEntry(Ipv4Address dst)
{
    return m_ipv4AddressEntry.erase(dst) != 0;
}

bool
RoutingTable::LookupRoute(Ipv4Address dst, RoutingTableEntry& entry)
{
    auto it = m_ipv4AddressEntry.find(dst);
    if (it == m_ipv4AddressEntry.end())
    {
        return false;
    }

    entry = it->second;
    return true;
}

bool
RoutingTable::Update(RoutingTableEntry& entry)
{
    auto it = m_ipv4AddressEntry.find(entry.GetDestination());
    if (it == m_ipv4AddressEntry.end())
    {
        return false;
    }

    it->second = entry;
    return true;
}

void
RoutingTable::Purge()
{
    for (auto it = m_ipv4AddressEntry.begin(); it != m_ipv4AddressEntry.end();)
    {
        if (!it->second.Purge())
        {
            it = m_ipv4AddressEntry.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

std::vector<std::pair<Ipv4Address, uint32_t>>
RoutingTable::InvalidateRoutesWithNextHop(Ipv4Address brokenNextHop)
{
    std::vector<std::pair<Ipv4Address, uint32_t>> affected;
    for (auto& [dst, entry] : m_ipv4AddressEntry)
    {
        if (entry.InvalidatePaths(brokenNextHop) > 0)
        {
            affected.emplace_back(dst, entry.GetSeqNo());
        }
    }
    return affected;
}

bool
RoutingTable::InvalidateRoute(Ipv4Address dst, uint32_t seqNo)
{
    auto it = m_ipv4AddressEntry.find(dst);
    if (it == m_ipv4AddressEntry.end())
    {
        return false;
    }

    it->second.SetSeqNo(std::max(it->second.GetSeqNo(), seqNo));
    it->second.InvalidateAllPaths();
    return true;
}

/*void
RoutingTable::Print(Ptr<OutputStreamWrapper> stream) const
{
    *stream->GetStream() << "\nAOMDV Routing Table\nDestination\tSeqNo\tPaths\n";

    for (const auto& [addr, entry] : m_ipv4AddressEntry)
    {
        auto paths = entry.GetAllPaths();
        *stream->GetStream() << addr << "\t" << entry.GetSeqNo() << "\t" << paths.size() << " path(s)\n";
        int i = 1;
        for (const auto& p : paths)
        {
            *stream->GetStream() << "  Path " << i++ << ": NextHop=" << p.nextHop << " Hops=" << p.hopCount
                                 << " Expires=" << p.expireTime.GetSeconds() << "s\n";
        }
    }
}
*/
void
RoutingTable::Print (Ptr<OutputStreamWrapper> stream) const
{
    PrintWithEnergy (stream);   // was: the original tabular print
}
} // namespace aomdv
} // namespace ns3
