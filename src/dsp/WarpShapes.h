#pragma once

#include "WavetableOscillator.h"

#include <cstdint>

// The warp modes that do not move the read position (Warp::isWaveShape): they
// make one cycle differ from the next. Unlike a phase remap they need more
// than a position: the frame, which cycle this is, and for Bounce a memory
// of the sample before. UnisonBank runs them per lane (renderShaped) and the
// wave display runs the same chain for its picture.
//
// At amount 0 every one of them is the plain wave.
namespace WarpShape
{
struct Stage
{
    int mode = Warp::Off;
    float amount = 0.0f;
    float gravity = 0.0f; // Bounce: in wave peaks per cycle squared

    void set (int newMode, float newAmount) noexcept
    {
        if (mode == newMode && amount == newAmount)
            return;

        mode = newMode;
        amount = newAmount;

        if (mode == Warp::Bounce)
            gravity = 20000.0f * std::pow (4.0f / 20000.0f, std::pow (amount, 0.2f)); // (a sine lets go of the ball under 39: about a fifth of the knob)
    }
};

// What one stage remembers between samples.
struct Memory
{
    float drift = 0.0f;     // Bounce: the DC it adds, followed slowly and taken out
    float peak = 0.0f;      // Bounce: how high the wave has been lately, so a quiet frame works the same
    float value = 0.0f;     // Weave: the frame it crosses to
    float height = 0.0f;    // Bounce: the ball
    float velocity = 0.0f;
    float surface = 0.0f;
};

struct Lane
{
    std::int64_t cycle = 0;
    Memory memory[2]; // one per stage
};

// How many reads a sample takes: Bounce bends the wave into new
// harmonics, so it runs at four times the rate and is averaged down (twice
// in a big unison, where what folds back hides among the voices).
inline int oversampling (int mode, int lanes) noexcept
{
    return mode == Warp::Bounce ? (lanes > 4 ? 2 : 4) : 1;
}

// How many cycles it takes to see what a mode does (the display's width).
inline int cyclesToShow (int mode) noexcept
{
    return mode == Warp::Weave ? 2 : mode == Warp::Dice || mode == Warp::Bounce ? 4 : 1;
}

// A number in 0..1 that differs cycle by cycle: cycles change over within a
// sixteenth of a cycle either side of the join, so the join doesn't click.
template <typename PerCycle>
float acrossCycles (double phase, std::int64_t cycle, PerCycle&& valueOf) noexcept
{
    constexpr auto edge = 1.0 / 16.0;
    const auto here = valueOf (cycle);
    const auto mix = [here] (float other, double distance)
    {
        // distance: 0 at the join (half and half), 1 at the edge of the crossover.
        const auto t = (float) (0.5 + 0.5 * distance);
        return other + (here - other) * t * t * (3.0f - 2.0f * t);
    };

    if (phase < edge)
        return mix (valueOf (cycle - 1), phase / edge);
    if (phase > 1.0 - edge)
        return mix (valueOf (cycle + 1), (1.0 - phase) / edge);
    return here;
}

// -1..1, fixed for a cycle number and a lane, so a render repeats exactly.
inline float diceThrow (std::int64_t cycle, std::uint32_t seed) noexcept
{
    if (cycle <= 0)
        return 1.0f; // a note starts at full level

    auto x = (std::uint32_t) cycle * 2654435761u ^ (seed + 1u) * 2246822519u;
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    x *= 3266489917u;
    x ^= x >> 16;
    return (float) x * (2.0f / 4294967296.0f) - 1.0f;
}

// read (phase 0..1, frame position 0..1) gives the table's value.
template <typename Read>
struct Chain
{
    const Stage* stages;
    Memory* memory;
    Read& read;
    float step;         // cycles since the sample before (never negative)
    std::uint32_t seed;

    float at (double phase, std::int64_t cycle, float position) noexcept { return stage<0> (phase, cycle, position); }

private:
    template <int index>
    float stage (double phase, std::int64_t cycle, float position) noexcept
    {
        if constexpr (index >= 2)
            return read (phase, position);
        else
            return shaped<index> (stages[index], phase, cycle, position);
    }

    template <int index>
    float shaped (const Stage& stage, double phase, std::int64_t cycle, float position) noexcept
    {
        const auto next = [this] (double p, std::int64_t c, float f) noexcept { return this->template stage<index + 1> (p, c, f); };
        const auto a = stage.amount;

        if (stage.mode == Warp::Off || a <= 0.0f)
            return next (phase, cycle, position);

        auto& m = memory[index];

        switch (stage.mode)
        {
            case Warp::Weave:
            {
                // Every second cycle plays towards the far end of the table. Which end
                // is settled while the first one plays, so a moving FRAME doesn't jump.
                const auto odd = acrossCycles (phase, cycle, [] (std::int64_t c) { return (c & 1) != 0 ? 1.0f : 0.0f; });
                if (odd <= 0.0f || cycle == 0)
                    m.value = position < 0.5f ? 1.0f : 0.0f;
                if (odd <= 0.0f || odd >= 1.0f || (index == 0 && Warp::isWaveShape (stages[1].mode)))
                    return next (phase, cycle, position + (m.value - position) * a * odd);
                // (At the join the two frames crossfade, rather than running through every frame between.)
                const auto x = next (phase, cycle, position);
                return x + (next (phase, cycle, position + (m.value - position) * a) - x) * odd;
            }

            case Warp::Dice:
            {
                const auto thrower = seed * 2u + (index == 1 && stages[0].mode == Warp::Dice ? 1u : 0u); // (two in a row throw apart)
                const auto gain = acrossCycles (phase, cycle, [a, thrower] (std::int64_t c) { return 1.0f - a * (1.0f - diceThrow (c, thrower)); });
                return gain * next (phase, cycle, position);
            }

            case Warp::Bounce:
            {
                const auto x = next (phase, cycle, position);
                return (x + level (m, bounce (m, x, stage.gravity) - x)) * (1.0f - 0.25f * std::sqrt (a));
            }

            default:
            {
                auto silent = false;
                auto gain = 1.0f;
                const auto warped = WavetableOscillator::applyStage (stage.mode, a, phase, silent, gain);
                return silent ? 0.0f : gain * next (warped, cycle, position);
            }
        }
    }

    // What a shape adds, without its DC (over about three cycles, so it follows the pitch).
    float level (Memory& m, float added) const noexcept
    {
        m.drift += (added - m.drift) * juce::jmin (1.0f, 0.3f * step);
        return added - m.drift;
    }

    // The wave's recent peak: up at once, down over about ten cycles.
    float follow (Memory& m, float x) const noexcept
    {
        m.peak = juce::jmax (std::abs (x), m.peak * (1.0f - juce::jmin (1.0f, 0.1f * step)));
        return m.peak;
    }

    // A ball dropped on the wave: it rides the wave while gravity holds it
    // down, is thrown off where the wave turns away faster than it can fall,
    // and bounces where it lands. Light gravity makes it skip whole cycles.
    float bounce (Memory& m, float surface, float gravity) const noexcept
    {
        if (step <= 0.0f)
            return m.height;

        const auto peak = follow (m, surface);
        gravity *= peak;
        const auto ceiling = 1.3f * peak;
        constexpr auto spring = 0.45f;
        m.velocity -= gravity * step;
        m.height += m.velocity * step;

        if (m.height <= surface)
        {
            const auto rising = (surface - m.surface) / step;
            const auto fastest = std::sqrt (2.0f * gravity * ceiling); // (never thrown higher than the ceiling above)
            m.height = surface;
            m.velocity = juce::jlimit (-fastest, fastest, rising + spring * juce::jmax (0.0f, rising - m.velocity));
        }

        m.surface = surface;
        return m.height;
    }
};
} // namespace WarpShape
