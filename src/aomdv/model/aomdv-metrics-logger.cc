#include "aomdv-metrics-logger.h"
#include "ns3/log.h"

namespace ns3 {
namespace aomdv {

std::ofstream MetricsLogger::s_file;
bool          MetricsLogger::s_enabled = false;

NS_LOG_COMPONENT_DEFINE ("AomdvMetricsLogger");   

void
MetricsLogger::Init (const std::string& filename)
{
    s_file.open (filename);
    if (!s_file.is_open ())
    {
        NS_LOG_WARN ("MetricsLogger: cannot open " << filename);
        return;
    }
    s_file << "time,node_id,node_addr,dst,next_hop,hop_count,"
           << "energy_frac,link_quality,congestion,density_norm,selected\n";
    s_enabled = true;
}

bool
MetricsLogger::IsEnabled ()
{
    return s_enabled;
}

void
MetricsLogger::Log (double     t,
                    uint32_t   nodeId,
                    Ipv4Address nodeAddr,
                    Ipv4Address dst,
                    Ipv4Address nextHop,
                    uint32_t   hopCount,
                    double     energyFrac,
                    double     linkQuality,
                    double     congestion,
                    double     densityNorm,
                    bool       selected)
{
    if (!s_enabled) return;
    s_file << t            << ','
           << nodeId       << ','
           << nodeAddr     << ','
           << dst          << ','
           << nextHop      << ','
           << hopCount     << ','
           << energyFrac   << ','
           << linkQuality  << ','
           << congestion   << ','
           << densityNorm  << ','
           << (selected ? 1 : 0) << '\n';
}

void
MetricsLogger::Close ()
{
    if (s_file.is_open ()) s_file.close ();
    s_enabled = false;
}

}} // ns3::aomdv