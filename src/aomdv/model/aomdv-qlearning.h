#pragma once

#include "encoder_weights.h"
#include "ns3/object.h"
#include "ns3/random-variable-stream.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ns3 {
namespace aomdv {

// ─────────────────────────────────────────────────────────────────────
// StateEncoder — turns raw metrics into a discrete latent bin.
// Reproduces the Python training pipeline exactly:
//   x_norm = x * scaler_scale + scaler_min   (sklearn MinMaxScaler)
//   h      = ReLU(W1 · x_norm + b1)
//   z      = ReLU(W2 · h + b2)
//   bin    = sum over dims of bin(z_d)
// ─────────────────────────────────────────────────────────────────────
class StateEncoder
{
  public:
    static void Encode (const float raw[ENC_N_FEATURES],
                        float latent[ENC_LATENT])
    {
        float xnorm[ENC_N_FEATURES];
        for (int i = 0; i < ENC_N_FEATURES; ++i)
            xnorm[i] = raw[i] * ENC_SCALER_SCALE[i] + ENC_SCALER_MIN[i];

        float hidden[ENC_HIDDEN];
        for (int h = 0; h < ENC_HIDDEN; ++h)
        {
            float sum = ENC_B1[h];
            for (int i = 0; i < ENC_N_FEATURES; ++i)
                sum += ENC_W1[h][i] * xnorm[i];
            hidden[h] = std::max (0.0f, sum);
        }

        for (int d = 0; d < ENC_LATENT; ++d)
        {
            float sum = ENC_B2[d];
            for (int h = 0; h < ENC_HIDDEN; ++h)
                sum += ENC_W2[d][h] * hidden[h];
            latent[d] = std::max (0.0f, sum);
        }
    }

    // Discretize latent vector into a single uint32 key.
    // BINS values per dim to BINS^LATENT total possible keys.
    static uint32_t ToBin (const float latent[ENC_LATENT])
    {
        const float span = std::max (ENC_LATENT_MAX - ENC_LATENT_MIN, 1e-6f);
        uint32_t key = 0;
        for (int d = 0; d < ENC_LATENT; ++d)
        {
            float norm = (latent[d] - ENC_LATENT_MIN) / span;
            int b = static_cast<int> (norm * ENC_BINS);
            b = std::clamp (b, 0, ENC_BINS - 1);
            key = key * ENC_BINS + static_cast<uint32_t> (b);
        }
        return key;
    }
};

// ─────────────────────────────────────────────────────────────────────
// QLearner — per-destination Q-table over latent bins.
//
// Design notes:
//   - We index Q by bin only (no action dimension) because the action IS
//     "pick a path whose latent code falls in this bin." Two different
//     paths that map to the same bin are treated as the same action —
//     this is intentional: the autoencoder was trained precisely so that
//     "similar paths have similar value."
//   - Update rule: Q(bin) += alpha * (reward - Q(bin))   [TD(0), no bootstrap]
//   - No bootstrap because the "next state" after a forwarding decision
//     isn't well-defined in a per-packet routing MDP.
// ─────────────────────────────────────────────────────────────────────
class QLearner
{
  public:
    QLearner (double alpha = 0.1, double epsilon = 0.3)
        : m_alpha (alpha), m_epsilon (epsilon),
          m_rng (CreateObject<UniformRandomVariable> ()) // follows --seed and --run
    {}

    double GetQ (uint32_t bin) const
    {
        auto it = m_qTable.find (bin);
        return (it == m_qTable.end ()) ? 0.0 : it->second;
    }

    // epsilon-greedy selection returns index into `bins`.
    // If `bins` is empty, returns 0.
    uint32_t Select (const std::vector<uint32_t>& bins)
    {
        if (bins.empty ()) return 0;

        if (m_rng->GetValue (0.0, 1.0) < m_epsilon)
        {
            return m_rng->GetInteger (0, static_cast<uint32_t> (bins.size ()) - 1);
        }

        uint32_t bestIdx = 0;
        double   bestQ   = GetQ (bins[0]);
        for (uint32_t i = 1; i < bins.size (); ++i)
        {
            double q = GetQ (bins[i]);
            if (q > bestQ)
            {
                bestQ   = q;
                bestIdx = i;
            }
        }
        return bestIdx;
    }

    void Update (uint32_t bin, double reward)
    {
        double q = GetQ (bin);
        m_qTable[bin] = q + m_alpha * (reward - q);
    }

    void SetEpsilon (double e) { m_epsilon = std::clamp (e, 0.0, 1.0); }
    double GetEpsilon () const { return m_epsilon; }
    size_t Size () const { return m_qTable.size (); }

  private:
    std::unordered_map<uint32_t, double> m_qTable;
    double m_alpha;
    double m_epsilon;
    Ptr<UniformRandomVariable> m_rng;
};

}} // namespace ns3::aomdv