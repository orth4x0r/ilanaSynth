#pragma once

#include "WavetableOscillator.h"

#include <cstdint>

// The warp modes that do not move the read position (Warp::isWaveShape): they
// make one cycle differ from the next. Unlike a phase remap they need more
// than a position: the frame, which cycle this is, and for some a memory of
// the sample before (Memory) or of the cycle before (Cells). UnisonBank runs them per lane (renderShaped) and the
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
    float heat = 0.0f;    // Boil, Split: how far along the road to chaos

    void set (int newMode, float newAmount) noexcept
    {
        if (mode == newMode && amount == newAmount)
            return;

        mode = newMode;
        amount = newAmount;

        if (mode == Warp::Bounce)
            gravity = 20000.0f * std::pow (4.0f / 20000.0f, std::pow (amount, 0.2f)); // (a sine lets go of the ball under 39: about a fifth of the knob)
        if (mode == Warp::Boil || mode == Warp::Split)
            heat = std::pow (amount, mode == Warp::Boil ? 0.35f : 0.6f);
    }
};

// What one stage remembers between samples.
struct Memory
{
    float drift = 0.0f;     // Bounce, Pinball: the DC it adds, followed slowly and taken out
    float peak = 0.0f;      // Bounce, Pinball: how high the wave has been lately, so a quiet frame works the same
    float value = 0.0f;     // Weave: the frame it crosses to
    float height = 0.0f;    // Bounce, Pinball: the ball
    float velocity = 0.0f;
    float surface = 0.0f;
};

// What one stage remembers from cycle to cycle: a ring of cells along the
// cycle, each rewritten once as the playhead comes up to it. `written` only
// ever counts up, so reading a stretch again (a table crossfade does) changes
// nothing and the cells need no saving.
struct Cells
{
    static constexpr int count = 64;

    float value[count] {}; // Boil: its heat. Turf: whose ground (0-2). Rumor: how far off it is. Split: four cycles' sizes
    float gain[count] {};  // Boil: its level
    std::int64_t written = 0;
    int mode = Warp::Off;  // whose cells these are (Off: nobody's yet)
    int run = 0;           // Rumor: cells left in the stretch being misheard
    float jump = 0.0f;     // Rumor: how far off that stretch goes
    float farEnd = 1.0f;   // Turf: the far end of the table
};

struct Lane
{
    std::int64_t cycle = 0;
    Memory memory[2]; // one per stage
};

struct LaneCells
{
    Cells stage[2];
};

// How many reads a sample takes: a ball bends the wave into new harmonics,
// so Bounce and Pinball run at four times the rate and are averaged down
// (twice in a big unison, where what folds back hides among the voices).
// The cell shapes switch within a few samples: twice, or once in a big unison.
inline int oversampling (int mode, int lanes) noexcept
{
    return mode == Warp::Bounce || mode == Warp::Pinball ? (lanes > 4 ? 2 : 4)
         : mode == Warp::Rumor || mode == Warp::Turf || mode == Warp::Boil ? (lanes > 4 ? 1 : 2) : 1;
}

// How many cycles it takes to see what a mode does (the display's width).
inline int cyclesToShow (int mode) noexcept
{
    return mode == Warp::Weave || mode == Warp::Pinball ? 2 : Warp::isWaveShape (mode) ? 4 : 1;
}

// How many cycles the display plays before its picture, so a shape that builds up has got going.
inline int cyclesToSettle (int mode) noexcept { return mode >= Warp::Rumor && mode <= Warp::Split ? 32 : 4; }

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

// 0..1, fixed for a number.
inline float scatter (std::uint32_t x) noexcept
{
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    x *= 3266489917u;
    x ^= x >> 16;
    return (float) x * (1.0f / 4294967296.0f);
}

inline float smooth (float t) noexcept { return t * t * (3.0f - 2.0f * t); }

// -1..1, fixed for a cycle number and a lane, so a render repeats exactly.
inline float diceThrow (std::int64_t cycle, std::uint32_t seed) noexcept
{
    if (cycle <= 0)
        return 1.0f; // a note starts at full level

    return 2.0f * scatter ((std::uint32_t) cycle * 2654435761u ^ (seed + 1u) * 2246822519u) - 1.0f;
}

// read (phase 0..1, frame position 0..1) gives the table's value.
template <typename Read>
struct Chain
{
    const Stage* stages;
    Memory* memory;
    Cells* cells;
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
                const auto thrower = thrownBy (index);
                const auto gain = acrossCycles (phase, cycle, [a, thrower] (std::int64_t c) { return 1.0f - a * (1.0f - diceThrow (c, thrower)); });
                return gain * next (phase, cycle, position);
            }

            case Warp::Bounce:
            {
                const auto x = next (phase, cycle, position);
                return (x + level (m, bounce (m, x, stage.gravity) - x)) * (1.0f - 0.25f * std::sqrt (a));
            }

            case Warp::Pinball:
            {
                const auto x = next (phase, cycle, position);
                return (x + level (m, pinball (m, x, a) - x)) * (1.0f - 0.3f * a);
            }

            case Warp::Rumor:   return level (m, rumor (cells[index], index, a, phase, cycle, position, next));
            case Warp::Turf:    return level (m, turf (cells[index], index, a, phase, cycle, position, next));
            case Warp::Boil:    return boil (cells[index], index, a, phase, cycle, next (phase, cycle, position));
            case Warp::Split:   return split (cells[index], index, a, phase, cycle) * next (phase, cycle, position);

            default:
            {
                auto silent = false;
                auto gain = 1.0f;
                const auto warped = WavetableOscillator::applyStage (stage.mode, a, phase, silent, gain);
                return silent ? 0.0f : gain * next (warped, cycle, position);
            }
        }
    }

    // What a shape adds (or, for a shape that scatters the wave, all of it), without its DC (over about three cycles, so it follows the pitch).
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

    // A ball between two copies of the wave, one below and one above it, that
    // bounces off both. WARP AMT moves them apart; they stay closer than the
    // wave is tall, so the ball never comes to rest between them.
    float pinball (Memory& m, float x, float amount) const noexcept
    {
        if (step <= 0.0f)
            return m.height;

        const auto peak = follow (m, x);
        const auto gap = peak * (0.02f * juce::jmin (1.0f, 10.0f * amount) + 0.9f * amount);
        const auto rising = (x - m.surface) / step;
        const auto fastest = 400.0f * peak;
        constexpr auto spring = 0.85f;
        m.height += m.velocity * step;

        if (m.height <= x - gap)
        {
            m.height = x - gap;
            m.velocity = rising + spring * std::abs (rising - m.velocity);
        }
        else if (m.height >= x + gap)
        {
            m.height = x + gap;
            m.velocity = rising - spring * std::abs (rising - m.velocity);
        }

        m.velocity = juce::jlimit (-fastest, fastest, m.velocity);
        m.surface = x;
        return m.height;
    }

    // Where a phase falls among the cells: from one to the other, `along` of
    // the way. High notes skip cells, so the step from one to the next never
    // takes less than two samples. rewrite (cell, number) is called for every
    // cell the playhead has come up to since the last time.
    struct Place { int from, to; float along; };

    template <typename Rewrite>
    Place visit (Cells& c, int mode, double phase, std::int64_t cycle, Rewrite&& rewrite) const noexcept
    {
        constexpr auto count = Cells::count;
        auto stride = 1;
        while (stride < 8 && (float) stride < 2.0f * step * (float) count)
            stride *= 2;

        const auto along = phase * (double) count / (double) stride;
        const auto from = juce::jlimit (0, count / stride - 1, (int) along) * stride;
        const auto ahead = cycle * count + from + stride;

        if (c.mode != mode)
        {
            c = {};
            c.mode = mode;
            c.written = ahead - stride - 1;
            for (int i = 0; i < count; ++i)
            {
                c.value[i] = mode == Warp::Boil ? 0.62f + 0.03f * scatter ((std::uint32_t) i * 2654435761u ^ seed) : 0.0f;
                c.gain[i] = 1.0f;
            }
        }

        c.written = juce::jmax (c.written, ahead - count);
        while (c.written < ahead)
        {
            ++c.written;
            rewrite ((int) (c.written & (count - 1)), (std::uint32_t) c.written);
        }

        return { from, (from + stride) & (count - 1), smooth (juce::jlimit (0.0f, 1.0f, (float) (along - (double) (from / stride)))) };
    }

    // A shape's own random numbers: the same from WARP and WARP 2, apart when both are the same shape.
    std::uint32_t thrownBy (int index) const noexcept { return seed * 2u + (index == 1 && stages[0].mode == stages[1].mode ? 1u : 0u); }

    // The random numbers of a cell's rewrite.
    auto chances (std::uint32_t number, int index) const noexcept
    {
        const auto base = number * 2654435761u ^ (thrownBy (index) + 1u) * 2246822519u;
        return [base] (std::uint32_t which) noexcept { return scatter (base + which * 374761393u); };
    }

    // A ball in the stage after remembers the sample before, so it can only be read once a sample.
    bool readOnce (int index) const noexcept
    {
        return index == 0 && stages[1].amount > 0.0f && (stages[1].mode == Warp::Bounce || stages[1].mode == Warp::Pinball);
    }

    // Each cycle retells the one before: a stretch of cells can mishear where
    // it was and hands the mistake on, until the cell hears the wave again.
    template <typename Next>
    float rumor (Cells& c, int index, float a, double phase, std::int64_t cycle, float position, Next&& next) const noexcept
    {
        const auto place = visit (c, Warp::Rumor, phase, cycle, [&] (int cell, std::uint32_t number)
        {
            const auto chance = chances (number, index);
            if (c.run <= 0 && chance (0) < 0.0625f * a * a + 0.0125f * a)
            {
                c.run = 3 + (int) (14.0f * chance (1));
                c.jump = (chance (2) - 0.5f) * (0.15f + 0.7f * a);
            }

            if (c.run > 0)
            {
                --c.run;
                c.value[cell] += c.jump;
            }
            else if (chance (3) < 0.25f * (1.05f - a))
                c.value[cell] = 0.0f;
        });

        const auto at = [&] (float off)
        {
            const auto moved = phase + (double) off;
            return next (juce::jlimit (0.0, 0.99999999, moved - fastFloor (moved)), cycle, position);
        };
        const auto from = c.value[place.from], to = c.value[place.to];
        if (from == to)
            return at (from);
        if (readOnce (index))
            return at (place.along < 0.5f ? from : to);
        const auto x = at (from);
        return x + (at (to) - x) * place.along;
    }

    // Three versions of the wave hold ground along the cycle, and each beats
    // one of the others: the wave, the wave upside down, and the far end of
    // the table backwards. Now and then a cell changes sides, or the fight
    // would end.
    template <typename Next>
    float turf (Cells& c, int index, float a, double phase, std::int64_t cycle, float position, Next&& next) const noexcept
    {
        const auto place = visit (c, Warp::Turf, phase, cycle, [&] (int cell, std::uint32_t number)
        {
            constexpr auto last = Cells::count - 1;
            const auto chance = chances (number, index);
            auto owner = (int) c.value[cell];
            const auto winner = (owner + 1) % 3;
            if (chance (0) < 0.25f + 0.7f * a && ((int) c.value[(cell - 1) & last] == winner || (int) c.value[(cell + 1) & last] == winner))
                owner = winner;
            if (chance (1) < 0.004f + 0.03f * a * a)
                owner = juce::jmin (2, (int) (3.0f * chance (2)));
            c.value[cell] = (float) owner;
        });

        // (Moving FRAME past the middle swaps the ends, with some play.)
        if (c.farEnd > 0.5f ? position > 0.6f : position < 0.4f)
            c.farEnd = 1.0f - c.farEnd;

        const auto depth = juce::jmin (1.0f, 1.4f * a);
        const auto backwards = juce::jlimit (0.0, 0.99999999, 1.0 - phase);
        const auto from = (int) c.value[place.from], to = (int) c.value[place.to];

        if (readOnce (index))
        {
            const auto owner = place.along < 0.5f ? from : to;
            return owner == 2 && depth > 0.5f ? next (backwards, cycle, c.farEnd)
                                              : next (phase, cycle, position) * (owner == 1 ? 1.0f - 2.0f * depth : 1.0f);
        }

        const auto x = next (phase, cycle, position);
        const auto other = from == 2 || to == 2 ? next (backwards, cycle, c.farEnd) : 0.0f;
        const auto version = [&] (int owner) { return owner == 0 ? x : owner == 1 ? x * (1.0f - 2.0f * depth) : x + (other - x) * depth; };
        const auto value = version (from);
        return from == to ? value : value + (version (to) - value) * place.along;
    }

    // Every cell runs a logistic map on its level, cycle by cycle, and leans on
    // its neighbours. The louder the wave is there, the hotter: first every
    // second cycle differs, then every fourth, then it is chaos.
    float boil (Cells& c, int index, float a, double phase, std::int64_t cycle, float x) noexcept
    {
        const auto peak = follow (memory[index], x);
        const auto place = visit (c, Warp::Boil, phase, cycle, [&] (int cell, std::uint32_t)
        {
            constexpr auto last = Cells::count - 1;
            constexpr auto lean = 0.08f;
            const auto heat = peak > 1.0e-6f ? std::abs (x) / peak : 0.0f;
            const auto r = 2.85f + 1.14f * stages[index].heat * (0.6f + 0.4f * heat);
            const auto map = [r] (float u) { return r * u * (1.0f - u); };
            const auto u = (1.0f - lean) * map (c.value[cell]) + 0.5f * lean * (map (c.value[(cell - 1) & last]) + map (c.value[(cell + 1) & last]));
            c.value[cell] = juce::jlimit (0.01f, 0.999f, u);
            c.gain[cell] = u / (1.0f - 1.0f / r); // (1 where it would rest)
        });

        const auto gain = c.gain[place.from] + (c.gain[place.to] - c.gain[place.from]) * place.along;
        const auto depth = juce::jmin (1.0f, 4.0f * a);
        return x * (1.0f + 1.6f * depth * (gain - 1.0f)) * (1.0f - 0.1f * depth);
    }

    // One logistic map for the whole cycle's level: loud and soft in turn,
    // then in fours, then eights, then chaos.
    float split (Cells& c, int index, float a, double phase, std::int64_t cycle) const noexcept
    {
        const auto r = 3.0f + stages[index].heat;
        const auto rest = 1.0f - 1.0f / r;

        if (c.mode != Warp::Split)
        {
            c = {};
            c.mode = Warp::Split;
            c.written = cycle + 1;
            for (auto& size : c.value)
                size = rest;
            c.value[(cycle + 1) & 3] += 0.02f; // (at rest exactly it would stay there)
        }

        // (Worked out one cycle ahead, for the crossing at the join.)
        for (auto behind = juce::jmin ((std::int64_t) 4, cycle + 1 - c.written); behind > 0; --behind)
        {
            const auto now = cycle + 1 - behind;
            auto& size = c.value[(now + 1) & 3];
            size = c.value[now & 3];
            size = juce::jlimit (0.02f, 0.9999f, r * size * (1.0f - size));
            c.written = now + 1;
        }

        const auto depth = juce::jmin (1.0f, 3.0f * a);
        return (1.0f - 0.1f * depth) * acrossCycles (phase, cycle, [&] (std::int64_t n) { return 1.0f + 1.5f * depth * (c.value[n & 3] / rest - 1.0f); });
    }
};
} // namespace WarpShape
