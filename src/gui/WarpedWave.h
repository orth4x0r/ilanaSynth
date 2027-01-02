#pragma once

#include "../dsp/WarpShapes.h"

// The warped cycle as the wave display draws it: the oscillator's own warp
// code, read a point at a time.

// The warps on the card, for the preview: the phase warps the oscillator
// applies itself, plus FM, Ring and FM Noise from either stage (those read
// another oscillator, so the picture uses that oscillator's shown frame in
// place of its live sound, one cycle per cycle).
struct WarpStages
{
    int mode1 = 0, mode2 = 0;
    float amount1 = 0.0f, amount2 = 0.0f;
    float fmAmount = 0.0f, noiseAmount = 0.0f, ringAmount1 = 0.0f, ringAmount2 = 0.0f;
    const float* source = nullptr; // the source oscillator's frame (null: a sine)
    // SYNC 2 TO 1 on OSC 2's picture: OSC 2 cycles per OSC 1 cycle (0: no sync). The x axis is then
    // one OSC 1 cycle, and OSC 2 restarts at its end.
    float syncRatio = 0.0f;

    bool shaped() const { return (Warp::isWaveShape (mode1) && amount1 > 0.0f) || (Warp::isWaveShape (mode2) && amount2 > 0.0f); }

    // How many cycles the plot is wide: a shape that differs from cycle to cycle needs a few to be seen.
    int cycles() const
    {
        return juce::jmax (amount1 > 0.0f ? WarpShape::cyclesToShow (mode1) : 1, amount2 > 0.0f ? WarpShape::cyclesToShow (mode2) : 1);
    }

    // The source oscillator's shown wave (a sine without one).
    float sourceAt (double at) const
    {
        if (source == nullptr)
            return (float) std::sin (juce::MathConstants<double>::twoPi * at);

        const auto wrapped = at - std::floor (at);
        return source[juce::jlimit (1, Wavetable::frameSize, (int) (wrapped * (double) Wavetable::frameSize) + 1)];
    }

    // Hard sync: OSC 2 runs syncRatio cycles from the start of OSC 1's cycle, then restarts.
    double synced (double position) const
    {
        if (syncRatio <= 0.0f)
            return position;

        const auto cycle = fastFloor (position);
        const auto played = (position - cycle) * (double) syncRatio;
        return cycle + played - fastFloor (played);
    }

    // Where the warps start reading at a (synced) position in cycles: FM and
    // FM Noise move the phase before the warps, as in the voice. (Whole
    // cycles are kept, for the shapes that count them.)
    double readPhase (double position) const
    {
        auto phase = position;

        if (fmAmount > 0.0f)
            phase += (double) fmAmount * (double) sourceAt (position);

        if (noiseAmount > 0.0f)
        {
            // A fixed scatter, so the picture holds still.
            const auto bucket = (juce::uint32) ((position - fastFloor (position)) * 256.0) * 2654435761u;
            phase += (double) noiseAmount * ((double) ((bucket >> 8) & 0xffff) / 32768.0 - 1.0);
        }

        return phase;
    }

    float ringAt (double position) const
    {
        auto gain = 1.0f;
        if (ringAmount1 > 0.0f) gain *= 1.0f + (sourceAt (position) - 1.0f) * ringAmount1;
        if (ringAmount2 > 0.0f) gain *= 1.0f + (sourceAt (position) - 1.0f) * ringAmount2;
        return gain;
    }

    bool any() const
    {
        return amount1 > 0.0f || amount2 > 0.0f || fmAmount > 0.0f || noiseAmount > 0.0f
               || ringAmount1 > 0.0f || ringAmount2 > 0.0f || syncRatio > 0.0f;
    }
};

// A frame's value at a cycle position with the card's warp stages on it (the picture of what the oscillator reads).
inline float warpedSampleAt (const WarpStages& stages, const float* data, double position)
{
    const auto applyStage = [] (int mode, float amount, double phase, bool& silent, float& gain)
    {
        if (amount <= 0.0f)
            return phase;

        if (Warp::isPhaseDistortion (mode))
            return Warp::applyPhaseDistortion (mode, amount, phase, gain);

        return Warp::apply (mode, amount, phase, silent);
    };

    auto silent = false;
    auto gain = 1.0f, gain2 = 1.0f;

    position = stages.synced (juce::jlimit (0.0, 0.999999, position));
    auto phase = stages.readPhase (position);
    phase -= std::floor (phase);
    phase = juce::jlimit (0.0, 0.999999, phase);
    phase = applyStage (stages.mode1, stages.amount1, phase, silent, gain);
    if (! silent)
        phase = applyStage (stages.mode2, stages.amount2, phase, silent, gain2);

    const auto index = (int) (phase * (double) Wavetable::frameSize);
    const auto value = silent ? 0.0f : data[juce::jlimit (1, Wavetable::frameSize, index + 1)] * gain * gain2;

    return value * stages.ringAt (position);
}

// numPoints points of the wave across stages.cycles() cycles, point i at
// i / length of the width (length: the points the width holds). A wave shape (WarpShapes.h) is played
// from a few cycles before the picture, so what it remembers has settled;
// rowsOf() gives the table's frames, asked only by a shape that walks
// through them.
template <typename RowsOf>
std::vector<float> warpedTrace (const WarpStages& stages, const float* data, float framePosition, int frameBlend, int numPoints, double length, RowsOf&& rowsOf)
{
    std::vector<float> out ((size_t) numPoints);

    if (! stages.shaped())
    {
        for (int i = 0; i < numPoints; ++i)
            out[(size_t) i] = warpedSampleAt (stages, data, (double) i / length);
        return out;
    }

    WarpShape::Stage chainStages[2];
    chainStages[0].set (stages.mode1, stages.amount1);
    chainStages[1].set (stages.mode2, stages.amount2);
    WarpShape::Lane lane;
    WarpShape::LaneCells cells;
    std::vector<const float*> rows;

    auto read = [&] (double phase, float position)
    {
        const auto at = phase * (double) Wavetable::frameSize;
        const auto index = juce::jlimit (0, Wavetable::frameSize - 1, (int) at);
        const auto along = (float) (at - (double) index);
        const auto value = [index, along] (const float* row) { return row[index + 1] + (row[index + 2] - row[index + 1]) * along; };

        // (Recall and Nomad play one live wave: there are no frames to travel through.)
        if (position == framePosition || frameBlend == FrameBlend::recall || frameBlend == FrameBlend::nomad)
            return value (data);

        if (rows.empty())
            rows = rowsOf();

        const auto last = (int) rows.size() - 1;
        const auto scaled = juce::jlimit (0.0f, 1.0f, position) * (float) last;
        if (frameBlend == FrameBlend::stepped)
            return value (rows[(size_t) juce::jmin ((int) (scaled + 0.5f), last)]);
        const auto first = juce::jmin ((int) scaled, last);
        const auto from = value (rows[(size_t) first]);
        return from + (value (rows[(size_t) juce::jmin (first + 1, last)]) - from) * (scaled - (float) first);
    };

    constexpr int fewestSteps = 256;
    const auto settle = juce::jmax (WarpShape::cyclesToSettle (stages.mode1), WarpShape::cyclesToSettle (stages.mode2));
    const auto cycles = (double) stages.cycles();
    const auto substeps = juce::jmax (1, (int) std::ceil (fewestSteps * cycles / length));
    const auto step = cycles / (length * substeps);
    WarpShape::Chain<decltype (read)> chain { chainStages, lane.memory, cells.stage, read, (float) step, 0 };
    const auto lead = (int) std::ceil (settle / step);

    for (int i = -lead; i <= (numPoints - 1) * substeps; ++i)
    {
        const auto position = stages.synced (juce::jmin ((double) i * step, cycles - 1.0e-6));
        const auto source = stages.readPhase (position);
        const auto whole = fastFloor (source);
        const auto value = chain.at (source - whole, (std::int64_t) whole, framePosition);

        if (i >= 0 && i % substeps == 0)
            out[(size_t) (i / substeps)] = juce::jlimit (-1.12f, 1.12f, value * stages.ringAt (position));
    }

    return out;
}
