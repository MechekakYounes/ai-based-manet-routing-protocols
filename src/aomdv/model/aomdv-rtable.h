#pragma once

#include "ns3/ipv4-address.h"
#include "ns3/nstime.h"
#include "ns3/output-stream-wrapper.h"
#include "ns3/ptr.h"
#include "ns3/node.h"  

#include <list>
#include <map>
#include <utility>
#include <vector>

namespace ns3
{                
class WifiNetDevice; 
namespace energy {
class EnergySourceContainer; 
}
namespace aomdv
{
double EnergyFractionOfAddress (Ipv4Address addr); 
double LinkQuality (Ipv4Address a, Ipv4Address b, double txRange);
double Congestion (Ipv4Address addr);
double Density (Ptr<Node> self, double txRange);

struct AomdvPath
{
    Ipv4Address nextHop;
    uint32_t hopCount;
    Time expireTime;
    std::vector<Ipv4Address>  hops;
    double minEnergyFraction = 1.0;
    bool valid;

    AomdvPath(Ipv4Address nh, uint32_t hc, Time exp)
        : nextHop(nh),
          hopCount(hc),
          expireTime(exp),
          valid(true)
    {
    }
};

class RoutingTableEntry
{
  public:
    RoutingTableEntry(Ipv4Address dst = Ipv4Address(), uint32_t seqNo = 0);

    Ipv4Address GetDestination() const;
    uint32_t GetSeqNo() const;
    void SetSeqNo(uint32_t s);

    bool AddPath(Ipv4Address nextHop, uint32_t hopCount, Time expire,const std::vector<Ipv4Address>& hops = {});
    bool GetBestPath(AomdvPath& path) const;
    std::list<AomdvPath> GetAllPaths() const;
    bool Purge();
    uint32_t InvalidatePaths(Ipv4Address brokenNextHop);
    void InvalidateAllPaths();

    uint32_t GetAdvertisedHopCount() const;
    void SetAdvertisedHopCount(uint32_t h);

  private:
    Ipv4Address m_dst;
    uint32_t m_seqNo;
    uint32_t m_advertisedHopCount;
    std::list<AomdvPath> m_paths;
};

class RoutingTable
{
  public:
    bool AddEntry(RoutingTableEntry& entry);
    bool DeleteEntry(Ipv4Address dst);
    bool LookupRoute(Ipv4Address dst, RoutingTableEntry& entry);
    bool Update(RoutingTableEntry& entry);
    void Purge();
    void Print(Ptr<OutputStreamWrapper> stream) const;
    void PrintWithEnergy (Ptr<OutputStreamWrapper> stream) const;
    double GetLinkQuality (Ipv4Address from, Ipv4Address to) const {
        return ::ns3::aomdv::LinkQuality (from, to, m_txRange);
    }
    double GetDensity (Ptr<Node> self) const {
        return ::ns3::aomdv::Density (self, m_txRange);
    }


    std::vector<std::pair<Ipv4Address, uint32_t>> InvalidateRoutesWithNextHop(Ipv4Address brokenNextHop);
    bool InvalidateRoute(Ipv4Address dst, uint32_t seqNo);
    void LogMetricsForDestination (Ipv4Address dst) const;
    void SetLoggingContext (Ptr<Node> node, Ipv4Address selfAddr, double txRange);
    static void SetGlobalEnergySources (const ns3::energy::EnergySourceContainer& sources);

  private:
    std::map<Ipv4Address, RoutingTableEntry> m_ipv4AddressEntry;
    Ptr<Node>    m_node;
    Ipv4Address  m_selfAddr;
    double       m_txRange = 150.0;
};

} // namespace aomdv
} // namespace ns3
