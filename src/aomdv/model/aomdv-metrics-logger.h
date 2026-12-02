#pragma once
#include "ns3/ipv4-address.h"
#include <fstream>
#include <string>

namespace ns3 {
namespace aomdv {

class MetricsLogger
{
  public:
    static void Init (const std::string& filename);
    static bool IsEnabled ();
    static void Log (double   t,
                     uint32_t nodeId,
                     Ipv4Address nodeAddr,
                     Ipv4Address dst,
                     Ipv4Address nextHop,
                     uint32_t hopCount,
                     double   energyFrac,
                     double   linkQuality,
                     double   congestion,
                     double   densityNorm,
                     bool     selected);
    static void Close ();

  private:
    static std::ofstream s_file;
    static bool          s_enabled;
};

} // namespace aomdv
} // namespace ns3