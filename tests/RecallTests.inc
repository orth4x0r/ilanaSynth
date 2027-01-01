// FRAME BLEND Recall (dsp/Recall.h): the table's frames as memories, the wave
// as harmonics that fall back into them.

namespace RecallTest
{
// Six frames with clearly different harmonics.
inline std::vector<std::vector<float>> distinctFrames()
{
    std::vector<std::vector<float>> frames (6, std::vector<float> ((size_t) Wavetable::frameSize));

    for (int f = 0; f < 6; ++f)
        for (int i = 0; i < Wavetable::frameSize; ++i)
        {
            auto sum = 0.0;
            for (int h = 1; h <= 24; ++h)
            {
                const auto level = h % 6 == f ? 1.0 / std::sqrt ((double) h) : h == 1 ? 0.35 : 0.01;
                sum += level * std::sin (juce::MathConstants<double>::twoPi * h * i / (double) Wavetable::frameSize + f * h * 0.7);
            }
            frames[(size_t) f][(size_t) i] = (float) sum * 0.3f;
        }

    return frames;
}

// A bank on its own, fed one FRAME value at a time.
struct Lab
{
    explicit Lab (const Wavetable& table, double rate = 48000.0, double frequency = 110.0, int lanes = 1)
    {
        bank.setSampleRate (rate);
        bank.setWavetable (&table, true);
        float gains[UnisonBank::maxLanes], pans[UnisonBank::maxLanes];
        std::fill (std::begin (gains), std::end (gains), 1.0f / (float) lanes);
        std::fill (std::begin (pans), std::end (pans), 0.7f);
        double ratios[UnisonBank::maxLanes];
        for (int u = 0; u < lanes; ++u)
            ratios[u] = 1.0 + 0.002 * u;
        bank.setWeights (gains, pans, pans, lanes);
        bank.setFrequencies (frequency, ratios, lanes);
        for (int u = 0; u < lanes; ++u)
            bank.resetPhase (u, 0.0);
    }

    std::vector<float> play (float frame, double seconds, const Recall::Settings& settings, double rate = 48000.0)
    {
        bank.setRecall (settings);
        const auto frames = WavetableOscillator::frameReadFor (bank.getWavetable(), frame);
        std::vector<float> out ((size_t) (seconds * rate));
        for (auto& sample : out)
            sample = bank.render (0.0, frames, 1.0, false).mono;
        return out;
    }

    // The memory most of the wave is, and how much.
    std::pair<int, float> winner() const
    {
        const auto& weights = bank.getRecallWave()->getWeights();
        const auto best = std::max_element (weights.begin(), weights.end());
        return { (int) (best - weights.begin()), *best };
    }

    // How much one cycle of the wave now is like a memory, 0..1 (as the wave itself judges it).
    float likeness (const Recall::Memories& memories, int memory) const
    {
        const auto* row = bank.getRecallWave()->newestRow() + 1;
        auto cross = std::complex<double>();
        auto power = 0.0, norm = 0.0;
        for (int h = 1; h <= 64; ++h)
        {
            std::complex<double> bin;
            for (int i = 0; i < Wavetable::frameSize; ++i)
                bin += (double) row[i] * std::polar (1.0, -juce::MathConstants<double>::twoPi * h * i / (double) Wavetable::frameSize);
            bin /= (double) Wavetable::frameSize;
            const std::complex<double> c (memories.re[memory][h - 1], memories.im[memory][h - 1]);
            cross += std::conj (c) * bin;
            power += std::norm (bin);
            norm += std::norm (c);
        }
        return (float) (std::abs (cross) / std::sqrt (power * norm + 1.0e-20));
    }

    UnisonBank bank;
};

inline float peakOf (const std::vector<float>& samples)
{
    auto peak = 0.0f;
    for (const auto s : samples)
        peak = juce::jmax (peak, std::abs (s));
    return peak;
}
} // namespace RecallTest

void runRecallTests()
{
    using namespace RecallTest;
    std::cout << "--- FRAME BLEND Recall ---" << std::endl;

    Wavetable source;
    source.buildFromFrames (distinctFrames(), false);
    const auto table = Recall::makeTable (source);
    check (table != nullptr && table->getMemories() != nullptr && table->getMemories()->count == 6, "Recall remembers all six different frames");
    if (table == nullptr || table->getMemories() == nullptr)
        return;
    const auto& memories = *table->getMemories();

    // With no drift, the wave is the frame, sample for sample.
    {
        auto worst = 0.0f;
        for (int f = 0; f < 6; ++f)
        {
            Lab lab (*table);
            lab.play ((float) f / 5.0f, 0.2, { 0.65f, 0.0f, 0.5f });
            const auto* row = lab.bank.getRecallWave()->newestRow();
            for (int i = 0; i < Recall::rowSize; ++i)
                worst = juce::jmax (worst, std::abs (row[i] - source.getFrameData (0, f)[i]));
        }
        check (worst < 2.0e-3f, "without drift each FRAME position gives its own frame back (worst difference " + juce::String (worst, 6) + ")");
    }

    // Turning FRAME all the way gets to the other end (at MEMORY's top the wave may stop one short:
    // it is that stubborn).
    for (const auto memory : { 0.0f, 0.5f, 1.0f })
    {
        const Recall::Settings settings { 0.8f, 0.0f, memory };
        Lab lab (*table);
        lab.play (0.0f, 0.05, settings);
        lab.play (1.0f, 0.8, settings);
        const auto top = lab.winner().first;
        lab.play (0.0f, 0.8, settings);
        check (memory < 1.0f ? top == 5 && lab.winner().first == 0 : top >= 4 && lab.winner().first <= 1,
               "FRAME thrown end to end arrives at MEMORY " + juce::String (memory, 1) + " (" + juce::String (top) + ", " + juce::String (lab.winner().first) + ")");
    }

    // The point of it: a sweep up and the same sweep down flip at different places, and don't with MEMORY off.
    const auto disagreement = [&] (float memory)
    {
        const Recall::Settings settings { 0.9f, 0.0f, memory };
        Lab lab (*table);
        std::vector<int> up, down;
        constexpr auto steps = 60;
        for (int i = 0; i <= steps; ++i)
        {
            lab.play ((float) i / steps, 0.05, settings);
            up.push_back (lab.winner().first);
        }
        for (int i = steps; i >= 0; --i)
        {
            lab.play ((float) i / steps, 0.05, settings);
            down.push_back (lab.winner().first);
        }
        std::reverse (down.begin(), down.end());
        auto different = 0;
        std::set<int> seen (up.begin(), up.end());
        for (size_t i = 0; i < up.size(); ++i)
            different += up[i] != down[i] ? 1 : 0;
        return std::pair { (float) different / (float) up.size(), (int) seen.size() };
    };
    const auto [without, seenWithout] = disagreement (0.0f);
    const auto [with, seenWith] = disagreement (0.5f);
    check (without < 0.1f && with > 0.3f && seenWithout == 6 && seenWith >= 4,
           "a sweep up and down differs with MEMORY (" + juce::String (without, 2) + " -> " + juce::String (with, 2) + " of the way, "
               + juce::String (seenWith) + " frames heard)");

    // Let go, the wave forgets; gripped again, it comes back to a frame.
    {
        Lab lab (*table);
        lab.play (0.4f, 0.1, { 0.65f, 0.0f, 0.5f });
        const auto before = lab.likeness (memories, 2);
        const auto loose = lab.play (0.4f, 2.0, { 0.0f, 0.8f, 0.5f });
        const auto adrift = lab.likeness (memories, 2);
        lab.play (0.4f, 2.0, { 0.9f, 0.0f, 0.5f });
        const auto back = lab.likeness (memories, lab.winner().first);
        check (before > 0.99f && adrift < 0.8f && back > 0.98f && peakOf (loose) > 0.05f,
               "the wave dissolves with GRIP off and returns (" + juce::String (before, 2) + " -> " + juce::String (adrift, 2) + " -> " + juce::String (back, 2) + ")");
    }

    // Hard settings on every sample rate, high and low notes, unison: finite, no louder than the memories can add up to.
    for (const auto rate : { 22050.0, 44100.0, 96000.0, 192000.0 })
        for (const auto frequency : { 8.0, 440.0, 9000.0 })
        {
            Lab lab (*table, rate, frequency, 7);
            auto peak = 0.0f, finite = 1.0f;
            for (int i = 0; i < 12; ++i)
                for (const auto s : lab.play ((float) (i % 5) / 4.0f, 0.05, { (float) (i % 3) / 2.0f, 1.0f, (float) (i % 4) / 3.0f }, rate))
                {
                    peak = juce::jmax (peak, std::abs (s));
                    finite = std::isfinite (s) ? finite : 0.0f;
                }
            check (finite > 0.0f && peak > 0.001f && peak < 3.0f,
                   "extremes stay in bounds at " + juce::String (rate, 0) + " Hz, note " + juce::String (frequency, 0) + " Hz (peak " + juce::String (peak, 2) + ")");
        }

    // Nothing above the note's share of the band: a 9 kHz note at 48 kHz is two harmonics, none folding back.
    {
        Lab lab (*table, 48000.0, 9000.0);
        const auto out = lab.play (0.2f, 0.5, { 0.65f, 0.35f, 0.5f });
        const auto levelAt = [&] (double f)
        {
            std::complex<double> bin;
            for (size_t i = 0; i < out.size(); ++i)
                bin += (double) out[i] * (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (double) i / (double) out.size()))
                       * std::polar (1.0, -juce::MathConstants<double>::twoPi * f * (double) i / 48000.0);
            return std::abs (bin) * 4.0 / (double) out.size();
        };
        check (levelAt (9000.0) > 0.01 && levelAt (21000.0) < 1.0e-3 && levelAt (12000.0) < 1.0e-3,
               "no aliasing from the recalled wave (9 kHz " + juce::String (levelAt (9000.0), 4) + ", folded " + juce::String (levelAt (21000.0), 6) + ", "
                   + juce::String (levelAt (12000.0), 6) + ")");
    }

    // One frame, and silence.
    {
        Wavetable one, silent;
        one.buildFromFrames ({ distinctFrames()[3] }, false);
        silent.buildFromFrames (std::vector<std::vector<float>> (3, std::vector<float> ((size_t) Wavetable::frameSize)), false);
        const auto single = Recall::makeTable (one);
        check (single != nullptr && single->getMemories()->count == 1 && Recall::makeTable (silent) == nullptr, "a one-frame table has one memory, a silent one none");
        Lab lab (*single);
        check (peakOf (lab.play (0.7f, 0.5, {})) > 0.05f, "a one-frame table plays on Recall");

        // New memories under a held note: the wave goes to them without a jump.
        Lab held (*table);
        const auto before = held.play (0.0f, 0.3, { 0.65f, 0.0f, 0.5f });
        auto steepest = 0.0f;
        for (size_t i = 1; i < before.size(); ++i)
            steepest = juce::jmax (steepest, std::abs (before[i] - before[i - 1]));
        held.bank.setWavetable (single.get(), true);
        const double ratio = 1.0;
        held.bank.setFrequencies (110.0, &ratio, 1);
        const auto next = held.play (0.0f, 1.0, { 0.9f, 0.0f, 0.5f });
        const auto jump = std::abs (next.front() - before.back()), arrived = held.likeness (*single->getMemories(), 0);
        check (jump <= steepest && arrived > 0.98f, "another table under a held note is glided to (step " + juce::String (jump, 4) + ", the wave's own steepest "
                                                        + juce::String (steepest, 4) + ", match " + juce::String (arrived, 3) + ")");
    }

    // Through the processor.
    const auto render = [] (int blend, std::vector<std::pair<const char*, float>> values, std::vector<float>& out)
    {
        IlanaSynthAudioProcessor processor;
        processor.setNonRealtime (true);
        processor.setUserTable (0, WavetableDoc::fromFrames ("Six", distinctFrames()));
        setParam (processor, "sub_on", 0.0f);
        setParam (processor, "osc1_table", (float) TableFactory::getNumFactoryTables());
        setParam (processor, "osc1_frame_blend", (float) blend);
        for (const auto& [id, value] : values)
            setParam (processor, id, value);
        processor.prepareToPlay (48000.0, 512);
        double centroid = 0.0;
        return renderPeakAndCentroid (processor, 57, 60, centroid, &out);
    };

    std::vector<float> plain, moved, recalled, again, drifting;
    render (FrameBlend::crossfade, {}, plain);
    render (FrameBlend::crossfade, { { "osc1_recall_grip", 0.1f }, { "osc1_recall_drift", 1.0f }, { "osc1_recall_memory", 1.0f } }, moved);
    check (plain == moved, "Recall's knobs change nothing on the other blends, bit for bit");
    const auto peak = render (FrameBlend::recall, {}, recalled);
    render (FrameBlend::recall, {}, again);
    render (FrameBlend::recall, { { "osc1_recall_grip", 0.2f }, { "osc1_recall_drift", 1.0f } }, drifting);
    check (peak > 0.05f && recalled == again && recalled != plain, "a patch on Recall plays, and plays the same every time");
    check (drifting != recalled && peakOf (drifting) > 0.05f, "GRIP and DRIFT reach the voices");

    // Warps, unison and a stereo FRAME route read the recalled wave.
    {
        std::vector<float> busy;
        const auto loud = render (FrameBlend::recall, { { "osc1_unison", 7.0f }, { "osc1_warp", (float) Warp::Sync }, { "osc1_warp_amt", 0.4f },
                                                        { "osc1_frame_spread", 1.0f }, { "osc1_spectral", 3.0f }, { "osc1_spectral_amt", 0.7f } }, busy);
        check (loud > 0.05f && loud < 4.0f, "Recall with unison, warp, spectral warp and frame spread (peak " + juce::String (loud, 2) + ")");
    }

    // A route per note, and a saved patch.
    {
        IlanaSynthAudioProcessor processor;
        processor.setNonRealtime (true);
        setParam (processor, "osc1_frame_blend", (float) FrameBlend::recall);
        setParam (processor, "osc1_recall_grip", 0.0f);
        VoiceKnobLab::route (processor, 1, Mod::Source::Velocity, "osc1_recall_grip", 1.0f);
        const auto r = VoiceKnobLab::play (processor, "osc1_recall_grip", 48, 20, 55, 127);
        check (r.found && std::abs (r.firstAfter - 20.0f / 127.0f) < 0.01f && std::abs (r.second - 1.0f) < 0.01f, "velocity into GRIP per note");

        juce::MemoryBlock state;
        setParam (processor, "osc1_recall_memory", 0.83f);
        processor.getStateInformation (state);
        IlanaSynthAudioProcessor restored;
        restored.setStateInformation (state.getData(), (int) state.getSize());
        check (restored.apvts.getRawParameterValue ("osc1_frame_blend")->load() == (float) FrameBlend::recall
                   && std::abs (restored.apvts.getRawParameterValue ("osc1_recall_memory")->load() - 0.83f) < 0.001f,
               "a patch keeps Recall and its knobs");
    }

    // What it costs beside the same note on Crossfade.
    {
        UnisonBank bank;
        Lab lab (*table, 48000.0, 55.0);
        const auto start = juce::Time::getMillisecondCounterHiRes();
        lab.play (0.3f, 10.0, {});
        const auto recallMs = juce::Time::getMillisecondCounterHiRes() - start;
        Lab other (source, 48000.0, 55.0);
        const auto from = juce::Time::getMillisecondCounterHiRes();
        other.play (0.3f, 10.0, {});
        const auto plainMs = juce::Time::getMillisecondCounterHiRes() - from;
        std::cout << "  one low note: " << juce::String (recallMs / 100.0, 2) << "% of a core on Recall, " << juce::String (plainMs / 100.0, 2) << "% on Crossfade" << std::endl;
    }
}
