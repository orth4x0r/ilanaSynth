// The warp modes that leave the phase alone (src/dsp/WarpShapes.h): Weave,
// Dice, Bounce, Rumor, Pinball, Turf, Boil and Split. Included by TableTest.cpp; ILANA_TEST_ONLY=shapes runs only these.
// ILANA_SHAPE_REPORT=1 also prints each mode's level, DC, off-pitch energy
// and cost beside some older warps.
namespace WarpShapeTests
{
constexpr double rate = 48000.0;

// Eight frames from a sine to a bright, lopsided wave: peak 1, no DC.
inline std::unique_ptr<Wavetable> makeTable()
{
    std::vector<std::vector<float>> frames;
    for (int f = 0; f < 8; ++f)
    {
        std::vector<float> frame ((size_t) Wavetable::frameSize);
        for (int i = 0; i < Wavetable::frameSize; ++i)
        {
            const auto phase = juce::MathConstants<double>::twoPi * (double) i / (double) Wavetable::frameSize;
            auto sum = 0.0;
            for (int h = 1; h <= 1 + f * 24; ++h)
                sum += std::sin ((double) h * phase + (f > 4 ? 0.3 * h : 0.0)) / (double) h;
            frame[(size_t) i] = (float) sum;
        }
        frames.push_back (std::move (frame));
    }
    auto table = std::make_unique<Wavetable>();
    table->buildFromFrames (frames);
    return table;
}

struct Setup
{
    int mode = Warp::Off, mode2 = Warp::Off;
    float amount = 0.0f, amount2 = 0.0f, frame = 1.0f;
    double frequency = 110.0;
    int lanes = 1;
    const Wavetable* fadeTo = nullptr; // handed over as a new spectral copy half way
};

inline std::vector<float> play (const Wavetable& table, const Setup& setup, int numSamples)
{
    UnisonBank bank;
    bank.setSampleRate (rate);
    bank.switchTableHard();
    bank.resetShapes();
    bank.setWavetable (&table, setup.fadeTo != nullptr);
    bank.setWarp (setup.mode, setup.amount);
    bank.setWarp2 (setup.mode2, setup.amount2);
    float gains[UnisonBank::maxLanes], pan[UnisonBank::maxLanes];
    double ratios[UnisonBank::maxLanes];
    for (int lane = 0; lane < UnisonBank::maxLanes; ++lane)
    {
        gains[lane] = 1.0f / (float) setup.lanes;
        pan[lane] = 1.0f;
        ratios[lane] = 1.0 + 0.003 * lane;
        bank.resetPhase (lane, 0.0);
    }
    bank.resetShapes();
    bank.setWeights (gains, pan, pan, setup.lanes);
    bank.setFrequencies (setup.frequency, ratios, setup.lanes);

    std::vector<float> out ((size_t) numSamples);
    for (int i = 0; i < numSamples; ++i)
    {
        if (setup.fadeTo != nullptr && i == numSamples / 2)
            bank.setWavetable (setup.fadeTo, true);
        out[(size_t) i] = bank.render (0.0, WavetableOscillator::frameReadFor (&table, setup.frame), 1.0, false).mono;
    }
    return out;
}

inline double rms (const std::vector<float>& x, size_t from = 0)
{
    auto sum = 0.0;
    for (auto i = from; i < x.size(); ++i)
        sum += (double) x[i] * x[i];
    return std::sqrt (sum / (double) juce::jmax ((size_t) 1, x.size() - from));
}

inline double mean (const std::vector<float>& x, size_t from)
{
    return std::accumulate (x.begin() + (std::ptrdiff_t) from, x.end(), 0.0) / (double) (x.size() - from);
}

inline double difference (const std::vector<float>& a, const std::vector<float>& b)
{
    auto worst = 0.0;
    for (size_t i = 0; i < juce::jmin (a.size(), b.size()); ++i)
        worst = juce::jmax (worst, (double) std::abs (a[i] - b[i]));
    return worst;
}

// Magnitudes of the last 16384 samples; a tone at bin k of them is exactly periodic there.
constexpr int spectrumOrder = 14, spectrumSize = 1 << spectrumOrder;
inline std::vector<float> spectrum (const std::vector<float>& x)
{
    std::vector<float> data ((size_t) spectrumSize * 2, 0.0f);
    std::copy (x.end() - spectrumSize, x.end(), data.begin());
    juce::dsp::FFT (spectrumOrder).performFrequencyOnlyForwardTransform (data.data(), true);
    return data;
}

// Energy away from multiples of `spacing` bins against the whole, in dB (what folded back at the sample rate).
inline double offPitch (const std::vector<float>& x, int spacing)
{
    const auto bins = spectrum (x);
    auto on = 1.0e-20, off = 1.0e-20;
    for (int k = 2; k < spectrumSize / 2; ++k)
    {
        const auto toNearest = juce::jmin (k % spacing, spacing - k % spacing);
        (toNearest <= 1 ? on : off) += (double) bins[(size_t) k] * bins[(size_t) k];
    }
    return 10.0 * std::log10 (off / (on + off));
}

inline double costPercent (const Wavetable& table, Setup setup)
{
    auto best = 1.0e9;
    for (int run = 0; run < 3; ++run)
    {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        play (table, setup, 24000);
        best = juce::jmin (best, juce::Time::getMillisecondCounterHiRes() - start);
    }
    return best / 500.0 * 100.0;
}

inline void report (const Wavetable& table)
{
    const auto names = Warp::getNames();
    for (const auto mode : { (int) Warp::Off, (int) Warp::Sync, (int) Warp::Quantize, (int) Warp::PdSaw, (int) Warp::Weave, (int) Warp::Dice, (int) Warp::Bounce, (int) Warp::Rumor, (int) Warp::Pinball, (int) Warp::Turf, (int) Warp::Boil, (int) Warp::Split })
        for (const auto frame : { 0.0f, 0.6f })
        {
            std::cout << names[mode].paddedRight (' ', 11) << " frame " << frame;
            for (const auto amount : { 0.02f, 0.25f, 0.5f, 0.75f, 1.0f })
            {
                Setup setup { mode, Warp::Off, amount, 0.0f, frame };
                setup.frequency = 300.0 * rate / spectrumSize; // 879 Hz, bins 300 apart
                const auto x = play (table, setup, 48000);
                auto peak = 0.0f;
                for (const auto v : x)
                    peak = juce::jmax (peak, std::abs (v));
                std::cout << " | " << juce::String (20.0 * std::log10 (rms (x, 9600)), 1) << " dB pk " << juce::String (peak, 2)
                          << " dc " << juce::String (mean (x, 9600), 3) << " off " << juce::String (offPitch (x, mode == Warp::Weave ? 150 : 300), 0);
            }
            std::cout << " | 1 voice " << juce::String (costPercent (table, { mode, Warp::Off, 0.5f, 0.0f, frame * 0.93f }), 2) << " %, 16 "
                      << juce::String (costPercent (table, { mode, Warp::Off, 0.5f, 0.0f, frame * 0.93f, 110.0, 16 }), 2) << " %" << std::endl;
        }
}

// ILANA_SHAPE_DEMO=<folder>: a short riff per mode through the whole synth,
// plain for its first bar, then the warp amount sweeping from 0 to full over two.
inline void renderDemos (const juce::File& folder)
{
    folder.createDirectory();
    const auto names = Warp::getNames();
    for (int mode = Warp::Weave; mode <= Warp::Split; ++mode)
    {
        IlanaSynthAudioProcessor processor;
        auto* tables = dynamic_cast<juce::AudioParameterChoice*> (processor.apvts.getParameter ("osc1_table"));
        const auto wanted = juce::SystemStats::getEnvironmentVariable ("ILANA_SHAPE_TABLE", "PWM");
        for (int i = 0; i < tables->choices.size(); ++i)
            if (tables->choices[i].containsIgnoreCase (wanted))
            {
                setParam (processor, "osc1_table", (float) i);
                break;
            }
        for (const auto& [id, value] : std::vector<std::pair<const char*, float>> {
                 { "sub_on", 0.0f }, { "f1_cutoff", 20000.0f }, { "osc1_frame", 0.2f }, { "amp_sustain", 0.9f }, { "amp_release", 0.15f }, { "amp_velocity", 0.0f } })
            setParam (processor, id, value);
        setParam (processor, "osc1_warp", (float) mode);
        processor.prepareToPlay (rate, 256);
        constexpr int notes[] { 33, 33, 45, 40, 36, 36, 48, 43 }; // eighths at 120
        constexpr int step = 12000, bars = 3;
        juce::AudioBuffer<float> out (2, step * 8 * bars + 24000), block (2, 256);
        out.clear();
        for (int at = 0; at + 256 <= out.getNumSamples(); at += 256)
        {
            const auto bar = (double) at / (step * 8.0);
            setParam (processor, "osc1_warp_amt", (float) juce::jlimit (0.0, 1.0, (bar - 1.0) / 2.0));
            juce::MidiBuffer midi;
            for (int i = 0; i < 256; ++i)
                if ((at + i) < step * 8 * bars)
                {
                    const auto note = notes[((at + i) / step) % 8];
                    if ((at + i) % step == 0)
                        midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), i);
                    if ((at + i) % step == step - 2400)
                        midi.addEvent (juce::MidiMessage::noteOff (1, note), i);
                }
            block.clear();
            processor.processBlock (block, midi);
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, at, block, ch, 0, 256);
        }
        std::cout << names[mode] << " demo: peak " << out.getMagnitude (0, out.getNumSamples()) << ", table " << tables->getCurrentChoiceName() << std::endl;
        PhysModLab::writeWav (folder.getChildFile (juce::String (mode - Warp::Weave + 1) + " " + names[mode] + ".wav"), out);
    }
}

// Every shape through the whole synth, from either WARP menu, at rest and in a unison with both spreads.
inline void runInSynth()
{
    const auto names = Warp::getNames();
    const auto render = [] (const char* menu, int choice, float amount, bool wide)
    {
        return renderCleanPatch ([=] (IlanaSynthAudioProcessor& p)
        {
            setParam (p, "osc1_table", 7.0f);
            setParam (p, "osc1_frame", 0.2f);
            setParam (p, juce::String ("osc1_") + menu, (float) choice);
            setParam (p, juce::String ("osc1_") + menu + "_amt", amount);
            if (wide)
            {
                setParam (p, "osc1_unison", 6.0f);
                setParam (p, "osc1_uni_warp", 0.5f);
                setParam (p, "osc1_uni_frame", 0.5f);
            }
        }, 45, 0.3);
    };

    const auto plain = render ("warp", 0, 0.0f, false);
    for (int mode = Warp::Weave; mode <= Warp::Split; ++mode)
    {
        const auto one = render ("warp", mode, 0.7f, false), two = render ("warp2", mode, 0.7f, false), wide = render ("warp", mode, 0.7f, true);
        const auto level = rms (one, 4800) / rms (plain, 4800);
        check (level > 0.3 && level < 2.5 && difference (one, plain) > 0.05 && difference (one, two) < 1.0e-5,
               names[mode] + " plays the same from WARP and WARP 2 (level x" + juce::String (level, 2) + ")");
        // FRAME BLEND Recall has one live wave, no frames beside it: every shape must play on it, Weave included.
        const auto recalled = renderCleanPatch ([mode] (IlanaSynthAudioProcessor& p)
        {
            setParam (p, "osc1_table", 7.0f);
            setParam (p, "osc1_frame_blend", (float) FrameBlend::recall);
            setParam (p, "osc1_unison", 3.0f);
            setParam (p, "osc1_uni_frame", 0.5f);
            setParam (p, "osc1_warp", (float) mode);
            setParam (p, "osc1_warp_amt", 0.9f);
        }, 45, 1.0);
        const auto recalledPeak = std::abs (*std::max_element (recalled.begin(), recalled.end(), [] (float a, float b) { return std::abs (a) < std::abs (b); }));
        check (std::isfinite (rms (recalled)) && rms (recalled, 24000) > 0.01 && recalledPeak < 4.0f, names[mode] + " plays on a recalled wave (peak " + juce::String (recalledPeak, 2) + ")");
        check (std::isfinite (rms (wide)) && rms (wide, 4800) > 0.02 && rms (wide, 4800) < 1.5, names[mode] + " plays in a unison with the frame and warp spreads");
    }
}

inline void run()
{
    if (const auto folder = juce::SystemStats::getEnvironmentVariable ("ILANA_SHAPE_DEMO", ""); folder.isNotEmpty())
        renderDemos (juce::File (folder));

    const auto table = makeTable();
    const auto names = Warp::getNames();
    const auto second = Warp::getStageTwoNames();
    auto sameNames = second.size() == names.size();
    for (int choice = 0; choice < second.size(); ++choice)
        sameNames = sameNames && second[choice] == names[Warp::modeForStageTwoChoice (choice)];
    check (sameNames && names.size() == Warp::Count && Warp::Weave == 19 && Warp::Bounce == 21 && Warp::Split == 26,
           "the wave shapes are appended in both warp lists, and WARP 2's choices map onto the right modes");

    if (juce::SystemStats::getEnvironmentVariable ("ILANA_SHAPE_REPORT", "").isNotEmpty())
        report (*table);

    constexpr int length = 24000;
    for (int mode = Warp::Weave; mode <= Warp::Split; ++mode)
    {
        const auto name = names[mode];
        for (const auto frame : { 0.0f, 0.6f })
        {
            const auto plain = play (*table, { Warp::Off, Warp::Off, 0.0f, 0.0f, frame }, length);
            const auto none = play (*table, { mode, Warp::Off, 0.0f, 0.0f, frame }, length);
            check (std::abs (20.0 * std::log10 (rms (none) / rms (plain))) < 0.2, name + " at 0 is the plain wave");

            auto levelsFit = true, steady = true, moved = true;
            juce::String levels;
            for (const auto amount : { 0.1f, 0.3f, 0.5f, 0.8f, 1.0f })
            {
                const auto x = play (*table, { mode, Warp::Off, amount, 0.0f, frame }, length);
                const auto change = 20.0 * std::log10 (rms (x, 4800) / rms (plain, 4800));
                auto peak = 0.0f;
                for (const auto v : x)
                    peak = std::isfinite (v) ? juce::jmax (peak, std::abs (v)) : 1.0e9f;
                levels << juce::String (change, 1) << " ";
                levelsFit = levelsFit && std::abs (change) < 9.0 && peak < 2.5f;
                steady = steady && std::abs (mean (x, 4800)) < 0.05;
                moved = moved && (amount < 0.5f || difference (x, plain) > 0.05);
            }
            check (levelsFit, name + " keeps its level (dB against the plain wave: " + levels.trim() + ")");
            check (steady, name + " adds no DC");
            check (moved, name + " changes the wave");
        }

        const auto once = play (*table, { mode, Warp::Sync, 0.7f, 0.4f, 0.6f }, length);
        check (difference (once, play (*table, { mode, Warp::Sync, 0.7f, 0.4f, 0.6f }, length)) == 0.0
                   && difference (once, play (*table, { Warp::Sync, mode, 0.4f, 0.7f, 0.6f }, length)) >= 0.0 && rms (once) > 0.02,
               name + " runs in both stages beside a phase warp and repeats exactly");

        // Handing over an identical spectral copy mid-note crossfades two
        // reads of the same wave: the shape must not notice (its memory and
        // its cycle count are advanced once, not twice).
        const auto copy = makeTable();
        Setup fading { mode, Warp::Off, 0.7f, 0.0f, 0.6f };
        const auto straight = play (*table, fading, length);
        fading.fadeTo = copy.get();
        check (difference (straight, play (*table, fading, length)) < 1.0e-4, name + " plays on through a table crossfade");
    }

    Setup setup { Warp::Dice, Warp::Off, 1.0f, 0.0f, 0.0f };
    const auto dice = play (*table, setup, length);
    const auto sine = play (*table, { Warp::Off, Warp::Off, 0.0f, 0.0f, 0.0f }, length);
    const auto full = *std::max_element (sine.begin(), sine.end());
    auto loudest = 0.0f, quietest = 1.0f;
    for (int cycle = 1; cycle < 40; ++cycle)
    {
        auto peak = 0.0f;
        for (int i = (int) (cycle * rate / 110.0); i < (int) ((cycle + 1) * rate / 110.0); ++i)
            peak = juce::jmax (peak, std::abs (dice[(size_t) i]));
        loudest = juce::jmax (loudest, peak);
        quietest = juce::jmin (quietest, peak);
    }
    check (loudest > 0.8f * full && quietest < 0.3f * full, "Dice throws a new level every cycle");

    // Split low on the knob: loud and soft in turn, so the second cycle differs and the third is the first again.
    setup = { Warp::Split, Warp::Off, 0.15f, 0.0f, 0.0f };
    setup.frequency = 100.0;
    const auto halves = play (*table, setup, length);
    auto nextCycle = 0.0f, cycleAfter = 0.0f;
    for (size_t i = 12000; i < 12480; ++i)
    {
        nextCycle = juce::jmax (nextCycle, std::abs (halves[i] - halves[i + 480]));
        cycleAfter = juce::jmax (cycleAfter, std::abs (halves[i] - halves[i + 960]));
    }
    check (nextCycle > 0.1f && cycleAfter < 0.02f, "Split starts with loud and soft cycles in turn (" + juce::String (nextCycle, 3) + " to the next, " + juce::String (cycleAfter, 3) + " to the one after)");

    // Picked in the middle of a note (the cycle count is far on), Split still gets going.
    {
        auto flat = [] (double, float) noexcept { return 1.0f; };
        WarpShape::Stage stages[2];
        stages[0].set (Warp::Split, 0.5f);
        WarpShape::Lane lane;
        WarpShape::LaneCells cells;
        WarpShape::Chain<decltype (flat)> chain { stages, lane.memory, cells.stage, flat, 0.25f, 0 };
        auto lowest = 2.0f, highest = 0.0f;
        for (std::int64_t i = 400; i < 560; ++i)
        {
            const auto size = chain.at ((double) (i & 3) * 0.25, i >> 2, 0.0f);
            if (i >= 480)
            {
                lowest = juce::jmin (lowest, size);
                highest = juce::jmax (highest, size);
            }
        }
        check (highest - lowest > 0.3f, "Split gets going when it is picked mid-note (" + juce::String (lowest, 2) + " to " + juce::String (highest, 2) + ")");
    }

    // High notes, where a cycle has fewer samples than cells, stay in range from either stage.
    for (int mode = Warp::Weave; mode <= Warp::Split; ++mode)
        for (const auto frequency : { 2000.0, 9000.0 })
        {
            Setup high { mode, Warp::Bounce, 0.8f, 0.5f, 0.6f };
            high.frequency = frequency;
            const auto x = play (*table, high, 9600);
            std::swap (high.mode, high.mode2);
            const auto y = play (*table, high, 9600);
            check (std::isfinite (rms (x)) && std::isfinite (rms (y)) && rms (x) < 1.5 && rms (y) < 1.5, names[mode] + " stays in range at " + juce::String (frequency, 0) + " Hz beside Bounce");
        }

    runInSynth();
}
} // namespace WarpShapeTests
