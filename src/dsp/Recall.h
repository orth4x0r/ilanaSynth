#pragma once

#include "Wavetable.h"

#include "../../third_party/pffft/pffft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#if defined(_M_X64) || defined(__x86_64__) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2) || defined(__SSE2__)
 #define ILANA_RECALL_SSE 1
 #include <emmintrin.h>
#else
 #define ILANA_RECALL_SSE 0
#endif

// FRAME BLEND Recall: the oscillator remembers the table's frames instead of
// playing them.
//
// The wave is a set of harmonics that each have their own level and phase.
// The table's frames are its memories (an associative memory: a softmax over
// how much the wave looks like each frame). Every few milliseconds the wave
// is compared with the memories, and each harmonic is pulled towards what the
// winning memory says it should be:
//
//   GRIP    how hard the memory pulls the harmonics back into place.
//   DRIFT   how far the harmonics run off on their own (each at its own pace).
//   MEMORY  how much the wave believes itself over the FRAME knob. FRAME is
//           only a hint: at 0 the wave follows it, higher up it holds on to
//           what it is until the hint is far enough away, so a sweep up and a
//           sweep down flip at different places.
namespace Recall
{
inline constexpr int maxMemories = 12;
inline constexpr int maxHarmonics = 512;
inline constexpr int memoryLevels = 64; // the lower harmonics Nomad's travel between
inline constexpr int rowSize = Wavetable::frameSize + 3; // as Wavetable's rows: one guard sample before, two after

// The real FFT every wave is drawn with. Made the first time it is asked for
// (building the memories and preparing an oscillator ask; never the audio
// thread) and then only read.
inline const PFFFT_Setup* fftSetup()
{
    struct Holder
    {
        PFFFT_Setup* setup = pffft_new_setup (Wavetable::frameSize, PFFFT_REAL);
        ~Holder() { pffft_destroy_setup (setup); }
    };
    static const Holder holder;
    return holder.setup;
}

// Four floats at a time.
struct Four
{
   #if ILANA_RECALL_SSE
    __m128 v;
    static Four load (const float* p) noexcept { return { _mm_load_ps (p) }; }
    static Four all (float x) noexcept { return { _mm_set1_ps (x) }; }
    void store (float* p) const noexcept { _mm_store_ps (p, v); }
    friend Four operator+ (Four a, Four b) noexcept { return { _mm_add_ps (a.v, b.v) }; }
    friend Four operator- (Four a, Four b) noexcept { return { _mm_sub_ps (a.v, b.v) }; }
    friend Four operator* (Four a, Four b) noexcept { return { _mm_mul_ps (a.v, b.v) }; }
    friend Four operator/ (Four a, Four b) noexcept { return { _mm_div_ps (a.v, b.v) }; }
    Four root() const noexcept { return { _mm_sqrt_ps (v) }; }
   #else
    float v[4];
    static Four load (const float* p) noexcept { return { { p[0], p[1], p[2], p[3] } }; }
    static Four all (float x) noexcept { return { { x, x, x, x } }; }
    void store (float* p) const noexcept { for (int i = 0; i < 4; ++i) p[i] = v[i]; }
    friend Four operator+ (Four a, Four b) noexcept { for (int i = 0; i < 4; ++i) a.v[i] += b.v[i]; return a; }
    friend Four operator- (Four a, Four b) noexcept { for (int i = 0; i < 4; ++i) a.v[i] -= b.v[i]; return a; }
    friend Four operator* (Four a, Four b) noexcept { for (int i = 0; i < 4; ++i) a.v[i] *= b.v[i]; return a; }
    friend Four operator/ (Four a, Four b) noexcept { for (int i = 0; i < 4; ++i) a.v[i] /= b.v[i]; return a; }
    Four root() const noexcept { Four r {}; for (int i = 0; i < 4; ++i) r.v[i] = std::sqrt (v[i]); return r; }
   #endif
    float sum() const noexcept
    {
        alignas (16) float x[4];
        store (x);
        return (x[0] + x[1]) + (x[2] + x[3]);
    }
};

// The frames a table is remembered by: up to twelve that differ most, in
// table order. Harmonic h is at index h - 1, scaled so that the inverse FFT
// gives back the frame.
struct Memories
{
    int count = 0;
    std::array<float, maxMemories> position {}; // 0..1, where FRAME finds it
    alignas (16) float re[maxMemories][maxHarmonics] {};
    alignas (16) float im[maxMemories][maxHarmonics] {};

    // The lower harmonics' levels alone, for FRAME BLEND Nomad.
    alignas (16) float level[maxMemories][memoryLevels] {};

    std::uint32_t id = 0; // another number for every table's (an address can come round again)

    void measureLevels()
    {
        static std::atomic<std::uint32_t> ids { 0 };
        id = ++ids;
        for (int m = 0; m < count; ++m)
            for (int h = 0; h < memoryLevels; ++h)
                level[m][h] = std::sqrt (re[m][h] * re[m][h] + im[m][h] * im[m][h]);
    }

    // FRAME 0..1 on the memories' own scale (0..count - 1).
    float stepFor (float frame) const noexcept
    {
        for (int m = 1; m < count; ++m)
            if (frame < position[(size_t) m])
            {
                const auto from = position[(size_t) m - 1];
                return (float) (m - 1) + juce::jmax (0.0f, (frame - from) / (position[(size_t) m] - from));
            }

        return (float) juce::jmax (0, count - 1);
    }
};

// A table that plays by recall: only the remembered frames, with the
// memories attached (Wavetable::getMemories). nullptr when the table is
// silent: it then plays as it is. Not for the audio thread.
inline std::unique_ptr<Wavetable> makeTable (const Wavetable& source)
{
    const auto numFrames = source.getNumFrames();
    if (numFrames < 1)
        return nullptr;

    constexpr auto size = Wavetable::frameSize;
    std::vector<float> buffer ((size_t) size * 3 + 8);
    auto* aligned = buffer.data();
    while ((reinterpret_cast<std::uintptr_t> (aligned) & 15u) != 0)
        ++aligned;
    auto* time = aligned;
    auto* spectrum = aligned + size;
    auto* work = aligned + 2 * size;

    std::vector<std::vector<float>> spectra ((size_t) numFrames, std::vector<float> ((size_t) maxHarmonics * 2));
    std::vector<double> norms ((size_t) numFrames, 0.0);
    auto loudest = 0.0;

    for (int frame = 0; frame < numFrames; ++frame)
    {
        const auto* data = source.getFrameData (0, frame) + 1;
        std::copy (data, data + size, time);
        pffft_transform_ordered (const_cast<PFFFT_Setup*> (fftSetup()), time, spectrum, work, PFFFT_FORWARD);

        for (int i = 0; i < maxHarmonics * 2; ++i)
        {
            const auto value = spectrum[i + 2] / (float) size;
            spectra[(size_t) frame][(size_t) i] = value;
            norms[(size_t) frame] += (double) value * value;
        }
        norms[(size_t) frame] = std::sqrt (norms[(size_t) frame]);
        loudest = juce::jmax (loudest, norms[(size_t) frame]);
    }

    if (loudest < 1.0e-6)
        return nullptr;

    // How alike two frames are, 0..1, as the oscillator compares its wave.
    const auto likeness = [&] (int a, int b)
    {
        const auto& x = spectra[(size_t) a];
        const auto& y = spectra[(size_t) b];
        auto re = 0.0, im = 0.0;
        for (size_t i = 0; i < x.size(); i += 2)
        {
            re += (double) x[i] * y[i] + (double) x[i + 1] * y[i + 1];
            im += (double) x[i] * y[i + 1] - (double) x[i + 1] * y[i];
        }
        return std::sqrt (re * re + im * im) / (norms[(size_t) a] * norms[(size_t) b]);
    };

    const auto audible = [&] (int frame) { return norms[(size_t) frame] > loudest * 1.0e-3; };
    std::vector<int> picked;
    std::vector<double> nearest ((size_t) numFrames, -1.0); // each frame's likeness to its closest pick
    const auto pick = [&] (int frame)
    {
        picked.push_back (frame);
        for (int other = 0; other < numFrames; ++other)
            if (audible (other))
                nearest[(size_t) other] = juce::jmax (nearest[(size_t) other], likeness (other, frame));
    };

    // The first and the last frame, then whichever is least like the ones
    // picked so far, until the rest are near copies.
    auto first = 0, last = numFrames - 1;
    while (! audible (first))
        ++first;
    while (! audible (last))
        --last;

    constexpr auto nearCopy = 0.985;
    pick (first);
    if (last != first && nearest[(size_t) last] < nearCopy)
        pick (last);

    while ((int) picked.size() < maxMemories)
    {
        auto best = -1;
        for (int frame = 0; frame < numFrames; ++frame)
            if (audible (frame) && nearest[(size_t) frame] < nearCopy
                && (best < 0 || nearest[(size_t) frame] < nearest[(size_t) best]))
                best = frame;
        if (best < 0)
            break;
        pick (best);
    }

    std::sort (picked.begin(), picked.end());

    auto memories = std::make_shared<Memories>();
    memories->count = (int) picked.size();
    std::vector<std::vector<float>> frames;

    for (size_t m = 0; m < picked.size(); ++m)
    {
        const auto frame = picked[m];
        memories->position[m] = numFrames > 1 ? (float) frame / (float) (numFrames - 1) : 0.0f;
        for (int h = 0; h < maxHarmonics; ++h)
        {
            memories->re[m][h] = spectra[(size_t) frame][(size_t) h * 2];
            memories->im[m][h] = spectra[(size_t) frame][(size_t) h * 2 + 1];
        }
        const auto* data = source.getFrameData (0, frame) + 1;
        frames.emplace_back (data, data + size);
    }

    memories->measureLevels();
    auto table = std::make_unique<Wavetable>();
    table->buildFromFrames (frames, false);
    table->setName (source.getName());
    table->setMemories (std::move (memories));
    return table;
}

// The knobs, 0..1.
struct Settings
{
    float grip = 0.65f, drift = 0.35f, memory = 0.5f;
};

// One oscillator's wave (every unison voice reads it at its own pitch).
// About 24 KB, made by prepare(); the rest runs on the audio thread and
// allocates nothing.
class Wave
{
public:
    static std::unique_ptr<Wave> create()
    {
        fftSetup();
        return std::unique_ptr<Wave> (new Wave); // not zeroed: idle voices never touch it
    }

    // Starts as the memory the hint points at, in that memory's own phases.
    void start (const Memories& memories, float hint, int harmonics) noexcept
    {
        active = clampHarmonics (harmonics);
        audible = juce::jlimit (1, active, harmonics);
        const auto step = memories.stepFor (hint);
        const auto memory = juce::jlimit (0, memories.count - 1, (int) (step + 0.5f));

        for (int h = 0; h < active; ++h)
            take (h, memories.re[memory][h], memories.im[memory][h]);

        weights.fill (0.0f);
        weights[(size_t) memory] = 1.0f;
        position = memories.position[(size_t) memory];
        newest = 0;
        draw (rows[0]);
        std::copy (rows[0], rows[0] + rowSize, rows[1]);
    }

    // Moves on by seconds and draws the new wave; the one before stays for
    // the oscillator to fade from.
    void tick (const Memories& memories, float hint, int harmonics, const Settings& settings, double seconds) noexcept
    {
        const auto count = memories.count;
        const auto wanted = clampHarmonics (harmonics);
        const auto known = juce::jmin (active, wanted);

        // How much the wave looks like each memory (phase included, up to a
        // turn they all share), and that turn.
        alignas (16) float turnRe[maxMemories], turnIm[maxMemories];
        std::array<float, maxMemories> score {};
        const auto believe = 2.0f * settings.memory;
        const auto perStep = 0.6f + (0.12f - 0.6f) * settings.memory;
        const auto step = memories.stepFor (hint);
        auto best = -1.0e9f;

        auto power = Four::all (0.0f);
        for (int h = 0; h < known; h += 4)
        {
            const auto l = Four::load (level + h);
            power = power + l * l;
        }
        const auto waveNorm = std::sqrt (power.sum()) + 1.0e-12f;

        for (int m = 0; m < count; ++m)
        {
            auto sumRe = Four::all (0.0f), sumIm = Four::all (0.0f), norm = Four::all (0.0f);
            const auto* cRe = memories.re[m];
            const auto* cIm = memories.im[m];

            for (int h = 0; h < known; h += 4)
            {
                const auto l = Four::load (level + h);
                const auto a = Four::load (cosine + h) * l, b = Four::load (sine + h) * l;
                const auto c = Four::load (cRe + h), d = Four::load (cIm + h);
                sumRe = sumRe + (a * c + b * d);
                sumIm = sumIm + (b * c - a * d);
                norm = norm + (c * c + d * d);
            }

            const auto re = sumRe.sum(), im = sumIm.sum();
            const auto size = std::sqrt (re * re + im * im);
            turnRe[m] = size > 1.0e-12f ? re / size : 1.0f;
            turnIm[m] = size > 1.0e-12f ? im / size : 0.0f;
            const auto likeness = size / (waveNorm * (std::sqrt (norm.sum()) + 1.0e-12f));
            const auto steps = (float) m - step;
            const auto distance = memories.position[(size_t) m] - hint;
            score[(size_t) m] = believe * likeness - perStep * steps * steps - 2.2f * distance * distance;
            best = juce::jmax (best, score[(size_t) m]);
        }

        auto total = 0.0f;
        for (int m = 0; m < count; ++m)
            total += weights[(size_t) m] = std::exp (14.0f * (score[(size_t) m] - best));
        position = 0.0f;
        for (int m = 0; m < count; ++m)
        {
            weights[(size_t) m] /= total;
            position += weights[(size_t) m] * memories.position[(size_t) m];
        }

        // What the memories say the wave should be.
        alignas (16) float targetRe[maxHarmonics], targetIm[maxHarmonics];
        std::fill (targetRe, targetRe + wanted, 0.0f);
        std::fill (targetIm, targetIm + wanted, 0.0f);

        for (int m = 0; m < count; ++m)
        {
            if (weights[(size_t) m] < 1.0e-4f)
                continue;

            const auto re = Four::all (weights[(size_t) m] * turnRe[m]), im = Four::all (weights[(size_t) m] * turnIm[m]);
            for (int h = 0; h < wanted; h += 4)
            {
                const auto c = Four::load (memories.re[m] + h), d = Four::load (memories.im[m] + h);
                (Four::load (targetRe + h) + (re * c - im * d)).store (targetRe + h);
                (Four::load (targetIm + h) + (re * d + im * c)).store (targetIm + h);
            }
        }

        // Each harmonic runs off at its own pace (up to 12 Hz at DRIFT 100%)
        // and is pulled back. The pull is the exact solution of
        // d(error)/dt = -grip sin (error), which in tan (error / 2) is a plain
        // decay: no trigonometry, and steady at any setting.
        const auto pull = juce::MathConstants<double>::twoPi * (0.02 * std::pow (1500.0, (double) settings.grip) - 0.02);
        const auto keep = Four::all ((float) std::exp (-pull * seconds));
        const auto follow = Four::all ((float) (1.0 - std::exp (-seconds * juce::jmin (60.0, 0.05 + 0.6 * pull))));
        const auto halfTurn = Four::all ((float) (juce::MathConstants<double>::pi * 12.0 * std::pow ((double) settings.drift, 1.5) * seconds));
        const auto one = Four::all (1.0f), two = Four::all (2.0f), third = Four::all (1.0f / 3.0f), tiny = Four::all (1.0e-20f);
        const auto* paces = pace();

        for (int h = 0; h < known; h += 4)
        {
            const auto c = Four::load (cosine + h), s = Four::load (sine + h);
            const auto tRe = Four::load (targetRe + h), tIm = Four::load (targetIm + h);
            const auto size = (tRe * tRe + tIm * tIm + tiny).root();
            const auto uRe = tRe / size, uIm = tIm / size;

            // The wave seen from the target: cos and sin of the error, and
            // the tangent of half of it, faded. (Exactly opposite is an
            // unstable balance; the guard lets it fall to one side.)
            const auto errorCos = c * uRe + s * uIm, errorSin = s * uRe - c * uIm;
            const auto tangent = errorSin / (one + errorCos + Four::all (1.0e-5f)) * keep;
            const auto a = one / (one + tangent * tangent);
            const auto newCos = (one - tangent * tangent) * a, newSin = two * tangent * a;

            // Plus the drift (tan x = x + x^3 / 3, x is under 0.16).
            const auto x = halfTurn * Four::load (paces + h);
            const auto q = x + x * x * x * third;
            const auto b = one / (one + q * q);
            const auto driftCos = (one - q * q) * b, driftSin = two * q * b;
            const auto movedCos = newCos * driftCos - newSin * driftSin, movedSin = newSin * driftCos + newCos * driftSin;

            const auto outRe = movedCos * uRe - movedSin * uIm, outIm = movedSin * uRe + movedCos * uIm;
            const auto trim = one / (outRe * outRe + outIm * outIm + tiny).root();
            (outRe * trim).store (cosine + h);
            (outIm * trim).store (sine + h);

            const auto l = Four::load (level + h);
            (l + (size - l) * follow).store (level + h);
        }

        for (int h = known; h < wanted; ++h)
            take (h, targetRe[h], targetIm[h]);

        active = wanted;
        audible = juce::jlimit (1, active, harmonics);
        newest ^= 1;
        draw (rows[newest]);
    }

    const float* newestRow() const noexcept { return rows[newest]; }
    const float* previousRow() const noexcept { return rows[newest ^ 1]; }

    // How much each memory is in the wave now (they sum to 1).
    const std::array<float, maxMemories>& getWeights() const noexcept { return weights; }

    // Where that is on the table, 0..1 as FRAME counts, for the display.
    float getPosition() const noexcept { return position; }

private:
    Wave() {} // leaves the arrays as they are: start() fills them

    static int clampHarmonics (int harmonics) noexcept { return juce::jlimit (4, maxHarmonics, harmonics) & ~3; }

    void take (int h, float re, float im) noexcept
    {
        const auto size = std::sqrt (re * re + im * im);
        level[h] = size;
        cosine[h] = size > 1.0e-10f ? re / size : 1.0f;
        sine[h] = size > 1.0e-10f ? im / size : 0.0f;
    }

    // How fast each harmonic drifts, -1..1: the same for every note, so a
    // render repeats exactly. The fundamental stays close to the pitch.
    static const float* pace() noexcept
    {
        struct Table
        {
            alignas (16) float values[maxHarmonics];
            Table() noexcept
            {
                std::uint32_t state = 7;
                for (auto& value : values)
                {
                    state = state * 1664525u + 1013904223u;
                    value = (float) (state >> 8) / (float) (1u << 23) - 1.0f;
                }
                values[0] *= 0.15f;
            }
        };
        static const Table table;
        return table.values;
    }

    void draw (float* row) const noexcept
    {
        constexpr auto size = Wavetable::frameSize;
        alignas (16) float spectrum[size], work[size], time[size];
        spectrum[0] = spectrum[1] = 0.0f;
        for (int h = 0; h < audible; ++h)
        {
            spectrum[h * 2 + 2] = level[h] * cosine[h];
            spectrum[h * 2 + 3] = level[h] * sine[h];
        }
        std::fill (spectrum + audible * 2 + 2, spectrum + size, 0.0f);
        pffft_transform_ordered (const_cast<PFFFT_Setup*> (fftSetup()), spectrum, time, work, PFFFT_BACKWARD);
        std::copy (time, time + size, row + 1);
        row[0] = time[size - 1];
        row[size + 1] = time[0];
        row[size + 2] = time[1];
    }

    alignas (16) float level[maxHarmonics];
    alignas (16) float cosine[maxHarmonics];
    alignas (16) float sine[maxHarmonics];
    float rows[2][rowSize];
    std::array<float, maxMemories> weights;
    float position;
    int active;  // harmonics being worked out, in fours
    int audible; // those under the limit
    int newest;
};
} // namespace Recall
