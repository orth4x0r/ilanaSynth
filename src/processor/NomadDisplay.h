#pragma once

#include "../dsp/Nomad.h"

#include <array>
#include <atomic>
#include <cmath>

// FRAME BLEND Nomad: every harmonic of every note the oscillator holds, as
// the swarm has it (what moves, what rests, whose it was). count is 0 while it plays nothing.
struct NomadDisplay
{
    static constexpr int maxDots = 320;
    struct Dot
    {
        float octave = 0.0f; // above 16 Hz
        float level = 0.0f;  // 0..1, 1 = the loudest now, 48 dB down to 0
        int origin = 0;      // the voice it was born in
        bool moving = false;
    };
    std::atomic<int> count { 0 };
    std::array<std::atomic<std::uint32_t>, maxDots> dots {};

    static std::uint32_t pack (const Dot& dot) noexcept
    {
        return (std::uint32_t) juce::jlimit (0, 4095, juce::roundToInt (dot.octave * 360.0f)) | (std::uint32_t) juce::jlimit (0, 1023, juce::roundToInt (dot.level * 1023.0f)) << 12
               | (std::uint32_t) (dot.origin & 63) << 22 | (dot.moving ? 1u << 28 : 0u);
    }
    Dot get (int index) const noexcept
    {
        const auto bits = dots[(size_t) index].load (std::memory_order_relaxed);
        return { (float) (bits & 4095u) / 360.0f, (float) (bits >> 12 & 1023u) / 1023.0f, (int) (bits >> 22 & 63u), (bits >> 28 & 1u) != 0 };
    }

    // Audio thread, once a block.
    void show (const Nomad::Swarm& swarm) noexcept
    {
        if (! swarm.isPlaying())
        {
            if (count.load (std::memory_order_relaxed) != 0)
                count.store (0, std::memory_order_release);
            return;
        }

        auto loudest = 1.0e-9f;
        swarm.visit ([&loudest] (const Nomad::Swarm::Seen& seen) { loudest = juce::jmax (loudest, seen.level); });
        auto shown = 0;
        swarm.visit ([&] (const Nomad::Swarm::Seen& seen)
        {
            const auto level = 1.0f + juce::Decibels::gainToDecibels (seen.level / loudest, -48.0f) / 48.0f;
            if (level > 0.02f && shown < maxDots && seen.frequency > 16.0)
                dots[(size_t) shown++].store (pack ({ (float) std::log2 (seen.frequency / 16.0), level, seen.origin, ! seen.resting }), std::memory_order_relaxed);
        });
        count.store (shown, std::memory_order_release);
    }
};
