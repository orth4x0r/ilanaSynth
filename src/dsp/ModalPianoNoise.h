#pragma once

#include <array>
#include <cmath>
#include <complex>
#include <mutex>
#include <vector>
#include <juce_core/juce_core.h>

#include "ModalPianoTable.h"

// The Modal Piano's noise between the partials: white noise through one
// filter per band (a low-pass, then band-passes), each two biquads deep:
// the bass's noise is ~50 dB above the treble's, and a second-order skirt
// would leak more than that into the top bands. (Moved out of
// ModalPiano.h, 2026-12-08, with version 7's finer bank.)
struct ModalNoiseBand
{
    struct State { float x1 = 0, x2 = 0, y1 = 0, y2 = 0, u1 = 0, u2 = 0, z1 = 0, z2 = 0; };
    float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    State left, right;
    float gain = 0, step = 0;

    float filter (State& st, float white)
    {
        const auto y = b0 * white + b1 * st.x1 + b2 * st.x2 - a1 * st.y1 - a2 * st.y2;
        st.x2 = st.x1; st.x1 = white;
        st.y2 = st.y1; st.y1 = y;
        const auto z = b0 * y + b1 * st.u1 + b2 * st.u2 - a1 * st.z1 - a2 * st.z2;
        st.u2 = st.u1; st.u1 = y;
        st.z2 = st.z1; st.z1 = z;
        return z;
    }
};

// A bank of N band filters and the numbers that drive it, which depend on the
// sample rate alone: designed once per rate and copied to every voice (each
// voice designing its own made a plugin load or rate change take seconds).
// Band 0 is a low-pass at lowRatio x its top; the others are band-passes of
// Q q at their middles.
template <int N>
struct ModalNoiseDesign
{
    double rate = 0.0;
    float coefs[N][5] {};
    float leak[N][N] {};   // leak[b][j]: band j's filter's mean power gain over band b (log-spaced points)
    float median[N] {};    // 1 over the median, over evenly spaced Hz in band b, of the bank's power when every band asks for 1
    float gain[N] {};      // band j's filter's output variance for white noise of 1

    // (A copy: the cache may move while another voice reads it.)
    static ModalNoiseDesign shared (double sampleRate, const float (*edges)[2], double lowRatio, double q)
    {
        static std::mutex lock;
        static std::vector<ModalNoiseDesign> designs;
        const std::lock_guard<std::mutex> hold (lock);
        for (const auto& d : designs)
            if (d.rate == sampleRate)
                return d;
        ModalNoiseDesign d;
        d.design (sampleRate, edges, lowRatio, q);
        if (designs.size() >= 8)
            designs.erase (designs.begin());
        designs.push_back (d);
        return d;
    }

    void apply (std::array<ModalNoiseBand, N>& bands, float (&leakOut)[N][N], float (&medianOut)[N], float (&gainOut)[N]) const
    {
        for (int j = 0; j < N; ++j)
        {
            auto& f = bands[(size_t) j];
            f.b0 = coefs[j][0]; f.b1 = coefs[j][1]; f.b2 = coefs[j][2]; f.a1 = coefs[j][3]; f.a2 = coefs[j][4];
            for (int b = 0; b < N; ++b)
                leakOut[j][b] = leak[j][b];
            medianOut[j] = median[j];
            gainOut[j] = gain[j];
        }
    }

    static std::complex<double> response (const float* c, std::complex<double> z)
    {
        return ((double) c[0] + (double) c[1] * z + (double) c[2] * z * z) / (1.0 + (double) c[3] * z + (double) c[4] * z * z);
    }

    void design (double sampleRate, const float (*edges)[2], double lowRatio, double q)
    {
        rate = sampleRate;
        const auto nyquist = 0.49 * sampleRate;
        for (int j = 0; j < N; ++j)
        {
            const auto lo = (double) edges[j][0], hi = juce::jmin ((double) edges[j][1], nyquist);
            auto* f = coefs[j];
            if (j == 0)
            {
                // Below the band's top: the bass's noise falls ~30 dB by the
                // next band, and the skirt must be well down by then.
                const auto w = juce::MathConstants<double>::twoPi * lowRatio * hi / sampleRate, alpha = std::sin (w) / (2.0 * 0.7071), c = std::cos (w);
                const auto a0 = 1.0 + alpha;
                f[0] = f[2] = (float) ((1.0 - c) / 2.0 / a0);
                f[1] = (float) ((1.0 - c) / a0);
                f[3] = (float) (-2.0 * c / a0);
                f[4] = (float) ((1.0 - alpha) / a0);
            }
            else
            {
                const auto centre = std::sqrt (lo * juce::jmax (lo * 1.01, hi));
                const auto w = juce::MathConstants<double>::twoPi * centre / sampleRate, alpha = std::sin (w) / (2.0 * q), c = std::cos (w);
                const auto a0 = 1.0 + alpha;
                f[0] = (float) (alpha / a0);
                f[1] = 0.0f;
                f[2] = (float) (-alpha / a0);
                f[3] = (float) (-2.0 * c / a0);
                f[4] = (float) ((1.0 - alpha) / a0);
            }
        }

        for (int b = 0; b < N; ++b)
        {
            const auto lo = juce::jmax (20.0, (double) edges[b][0]);
            const auto hi = juce::jmin ((double) edges[b][1], nyquist);
            for (int j = 0; j < N; ++j)
            {
                auto sum = 0.0;
                constexpr int points = 48;
                for (int i = 0; i < points; ++i)
                {
                    const auto hz = lo * std::pow (hi / lo, (i + 0.5) / points);
                    const auto h = response (coefs[j], std::polar (1.0, -juce::MathConstants<double>::twoPi * hz / sampleRate));
                    sum += std::norm (h) * std::norm (h); // (two stages)
                }
                leak[b][j] = (float) (hi > lo ? sum / points : (b == j ? 1.0 : 0.0));
            }
            leak[b][b] = juce::jmax (1.0e-6f, leak[b][b]);
        }

        double power[N] {};
        for (int pass = 0; pass < 60; ++pass)
            for (int b = 0; b < N; ++b)
            {
                auto others = 0.0;
                for (int j = 0; j < N; ++j)
                    if (j != b)
                        others += leak[b][j] * power[j];
                power[b] = juce::jmax (0.0, (1.0 - others) / leak[b][b]);
            }
        for (int b = 0; b < N; ++b)
        {
            const auto lo = juce::jmax (20.0, (double) edges[b][0]);
            const auto hi = juce::jmin ((double) edges[b][1], nyquist);
            constexpr int points = 255;
            std::array<double, points> psd {};
            for (int i = 0; i < points; ++i)
            {
                const auto hz = lo + (hi - lo) * (i + 0.5) / points;
                const auto z = std::polar (1.0, -juce::MathConstants<double>::twoPi * hz / sampleRate);
                for (int j = 0; j < N; ++j)
                {
                    const auto h = response (coefs[j], z);
                    psd[(size_t) i] += power[j] * std::norm (h) * std::norm (h);
                }
            }
            std::nth_element (psd.begin(), psd.begin() + points / 2, psd.end());
            median[b] = hi > lo && psd[points / 2] > 0.0 ? (float) (1.0 / psd[points / 2]) : 1.0f;
        }

        for (int j = 0; j < N; ++j)
        {
            auto sum = 0.0;
            constexpr int points = 2048;
            for (int i = 0; i < points; ++i)
            {
                const auto h = response (coefs[j], std::polar (1.0, -juce::MathConstants<double>::pi * (i + 0.5) / points));
                sum += std::norm (h) * std::norm (h);
            }
            gain[j] = (float) juce::jmax (1.0e-9, sum / points);
        }
    }
};

// Version 7 (2026-12-08; ilana: "give finer bands"): the noise also in
// half-octave bands (ModalPianoTable::fineBands). The octave bands' machinery
// stays as it is (each band's level over time, the burst and its fall, the
// key-off, the release drop, SIZE's board and wash); this bank takes each
// octave band's variance and shares it among its half-octave bands as the
// table's fine levels say (their dB over the octave band's at the same time),
// then plays those instead. The octave bank's filters are narrow peaks at each
// band's middle (Q 4): the knock was six bumps with holes between them. These
// are Q 1.5, about 1.4 dB of ripple where they meet.
struct ModalFineNoise
{
    static constexpr int count = ModalPianoTable::fineBandCount;
    std::array<ModalNoiseBand, count> bands {};
    float leak[count][count] {}, median[count] {}, gain[count] {};
    float levelA[count] {}, levelB[count] {}, burstRel[count] {}, steadyRel[count] {};
    std::array<float, count> variance {}, power {};
    bool on = false;

    void design (double sampleRate)
    {
        ModalNoiseDesign<count>::shared (sampleRate, ModalPianoTable::fineBands, 0.6, 1.5).apply (bands, leak, median, gain);
    }

    template <typename Corners>
    void start (bool use, const Corners& at)
    {
        on = use;
        for (auto& b : bands)
        {
            b.left = b.right = {};
            b.gain = b.step = 0.0f;
        }
        power.fill (0.0f);
        std::fill (std::begin (steadyRel), std::end (steadyRel), 1.0f);
        if (! on)
            return;
        for (int k = 0; k < count; ++k)
        {
            const auto parent = (size_t) ModalPianoTable::fineParent[k];
            auto db = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                const auto& e = *at.entries[(size_t) i];
                const auto coarse = parent < e.burstDb.size() ? e.burstDb[parent] : -160.0f;
                db += at.weights[(size_t) i] * ((size_t) k < e.fineBurstDb.size() ? e.fineBurstDb[(size_t) k] - coarse : 0.0f);
            }
            burstRel[k] = std::pow (10.0f, juce::jlimit (-40.0f, 40.0f, db) / 10.0f);
        }
    }

    // (A new segment of the table's times: each fine band's dB at both ends.)
    template <typename Corners>
    void segment (const Corners& at, int s, int times, float levelOffset)
    {
        if (! on)
            return;
        for (int k = 0; k < count; ++k)
        {
            auto a = 0.0f, c = 0.0f;
            for (int i = 0; i < 4; ++i)
            {
                const auto& e = *at.entries[(size_t) i];
                a += at.weights[(size_t) i] * e.fineNoiseLevels[(size_t) (k * times + s)];
                c += at.weights[(size_t) i] * e.fineNoiseLevels[(size_t) (k * times + s + 1)];
            }
            levelA[k] = a + levelOffset;
            levelB[k] = c + levelOffset;
        }
    }

    // Each block: the octave bands' steady variance (before the guitar's
    // median scaling) shared out at the table's shape at u between the times.
    void steady (const float* octaveVariance, const float* octaveA, const float* octaveB, float u, bool pluckNoise)
    {
        for (int k = 0; k < count; ++k)
        {
            const auto b = ModalPianoTable::fineParent[k];
            const auto rel = levelA[k] + u * (levelB[k] - levelA[k]) - (octaveA[b] + u * (octaveB[b] - octaveA[b]));
            steadyRel[k] = std::pow (10.0f, juce::jlimit (-60.0f, 60.0f, rel) / 10.0f);
            variance[(size_t) k] = octaveVariance[b] * steadyRel[k] * (pluckNoise ? median[k] : 1.0f);
        }
    }

    // Key-up: the key-off noise joins the burst (ModalPianoRelease), in the
    // shape the noise has then, not the pluck's.
    void keyUp()
    {
        for (int k = 0; k < count; ++k)
            burstRel[k] = steadyRel[k];
    }

    void addBurst (int octave, float burstVariance)
    {
        for (int k = 0; k < count; ++k)
            if (ModalPianoTable::fineParent[k] == octave)
                variance[(size_t) k] += burstVariance * burstRel[k];
    }

    // The powers that come closest (Gauss-Seidel, as the octave bank's), and
    // the bands' ramps to them; the wash (SIZE past x2) split evenly.
    void setSteps (const float* octaveWashDb, bool washOn, int blockSize)
    {
        for (int pass = 0; pass < 6; ++pass)
            for (int b = 0; b < count; ++b)
            {
                auto others = 0.0f;
                for (int j = 0; j < count; ++j)
                    if (j != b)
                        others += leak[b][j] * power[(size_t) j];
                power[(size_t) b] = juce::jmax (0.0f, (variance[(size_t) b] - others) / leak[b][b]);
            }
        for (int k = 0; k < count; ++k)
        {
            auto p = power[(size_t) k];
            const auto parent = ModalPianoTable::fineParent[k];
            if (washOn && parent > 0 && octaveWashDb[parent] > -140.0f)
                p += 0.5f * std::pow (10.0f, octaveWashDb[parent] / 10.0f) / gain[k] / 2.0f;
            auto& band = bands[(size_t) k];
            band.step = (std::sqrt (p) - band.gain) / (float) blockSize;
        }
    }

    float mono (float white)
    {
        auto sum = 0.0f;
        for (auto& band : bands)
        {
            sum += band.gain * band.filter (band.left, white);
            band.gain += band.step;
        }
        return sum;
    }

    void stereo (float whiteLeft, float whiteRight, float& left, float& right)
    {
        for (auto& band : bands)
        {
            left += band.gain * band.filter (band.left, whiteLeft);
            right += band.gain * band.filter (band.right, whiteRight);
            band.gain += band.step;
        }
    }
};
