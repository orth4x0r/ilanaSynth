// FRAME BLEND Nomad (dsp/Nomad.h): the harmonics of all the notes an
// oscillator holds as one wandering population.

namespace NomadTest
{
using RecallTest::distinctFrames;

// A few notes with the swarm over them, as IlanaSynth runs them.
struct Choir
{
    Choir (const Wavetable& source, std::vector<double> pitches, Nomad::Settings settingsToUse, double rateToUse = 48000.0, std::uint32_t seed = 7)
        : table (source), rate (rateToUse), settings (settingsToUse)
    {
        swarm.prepare (rate);
        swarm.seed (seed);
        for (const auto pitch : pitches)
            add (pitch);
    }

    void add (double frequency)
    {
        auto bank = std::make_unique<UnisonBank>();
        bank->setSampleRate (rate);
        bank->setWavetable (&table, true);
        const float gain = 1.0f, half = 0.7071f;
        bank->setWeights (&gain, &half, &half, 1);
        const double ratio = 1.0;
        bank->setFrequencies (frequency, &ratio, 1);
        bank->resetPhase (0, 0.0);
        bank->switchTableHard();
        bank->setWavetable (&table, true);
        banks.push_back (std::move (bank));
        inputs.push_back ({ true, true, (std::uint32_t) banks.size(), frequency, frame, settings, table.getMemories() });
    }

    std::vector<float> play (double seconds)
    {
        std::vector<float> out ((size_t) (seconds * rate));
        for (auto& in : inputs)
        {
            in.settings = settings;
            in.frame = frame;
        }
        const auto frames = WavetableOscillator::frameReadFor (&table, frame);
        for (size_t at = 0; at < out.size();)
        {
            const auto length = juce::jmin (out.size() - at, (size_t) swarm.begin (inputs.data(), (int) inputs.size()));
            for (size_t v = 0; v < banks.size(); ++v)
            {
                banks[v]->setNomad (true, swarm.getFrame ((int) v));
                for (size_t i = 0; i < length; ++i)
                    out[at + i] += banks[v]->render (0.0, frames, 1.0, false).mono;
            }
            swarm.advance ((int) length);
            at += length;
        }
        return out;
    }

    // The resting harmonics' worst distance from a whole multiple, and how many of a note's places are filled (the worst note's).
    std::pair<double, float> rest() const
    {
        auto worst = 0.0;
        std::vector<std::set<int>> filled (banks.size());
        swarm.visit ([&] (const Nomad::Swarm::Seen& seen)
        {
            if (seen.resting)
                worst = juce::jmax (worst, std::abs (seen.frequency / inputs[(size_t) seen.note].frequency - (double) seen.place));
            filled[(size_t) seen.note].insert (seen.place);
        });
        auto fewest = 1.0f;
        for (size_t v = 0; v < banks.size(); ++v)
            fewest = juce::jmin (fewest, (float) filled[v].size() / (float) juce::jmin (Nomad::maxPlaces, (int) (0.49 * rate / inputs[v].frequency)));
        return { worst, fewest };
    }

    const Wavetable& table;
    double rate;
    float frame = 0.4f;
    Nomad::Settings settings;
    Nomad::Swarm swarm;
    std::vector<std::unique_ptr<UnisonBank>> banks;
    std::vector<Nomad::Input> inputs;
};

inline double powerOf (const std::vector<float>& samples)
{
    auto sum = 0.0;
    for (const auto s : samples)
        sum += (double) s * (double) s;
    return sum / (double) juce::jmax ((size_t) 1, samples.size());
}

// ILANA_NOMAD_DEMO=<folder>: clips through the whole synth, plain and on Nomad.
inline void renderDemos (const juce::File& folder)
{
    folder.createDirectory();
    struct Note { double at, length; int key; };
    using Values = std::vector<std::pair<juce::String, float>>;
    using Move = std::function<void (IlanaSynthAudioProcessor&, double)>;
    const auto render = [&] (const juce::String& name, const juce::String& preset, const Values& values, const std::vector<Note>& notes, double seconds, Move move = {})
    {
        IlanaSynthAudioProcessor processor;
        processor.setNonRealtime (true);
        if (preset.isNotEmpty())
            processor.loadFactoryPreset (processor.getFactoryPresetNames().indexOf (preset));
        for (const auto& [id, value] : values)
            setParam (processor, id, value);
        processor.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> out (2, (int) (seconds * 48000.0) / 256 * 256), block (2, 256);
        for (int at = 0; at < out.getNumSamples(); at += 256)
        {
            if (move != nullptr)
                move (processor, at / 48000.0);
            juce::MidiBuffer midi;
            const auto within = [at] (double time) { const auto s = (int) (time * 48000.0); return s >= at && s < at + 256 ? s - at : -1; };
            for (const auto& note : notes)
                if (const auto i = within (note.at + note.length); i >= 0)
                    midi.addEvent (juce::MidiMessage::noteOff (1, note.key), i);
            for (const auto& note : notes)
                if (const auto i = within (note.at); i >= 0)
                    midi.addEvent (juce::MidiMessage::noteOn (1, note.key, (juce::uint8) 100), i);
            block.clear();
            processor.processBlock (block, midi);
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, at, block, ch, 0, 256);
        }
        std::cout << "  " << name << ": peak " << out.getMagnitude (0, out.getNumSamples()) << std::endl;
        PhysModLab::writeWav (folder.getChildFile (name + ".wav"), out);
    };
    const auto tableNamed = [] (const juce::String& name) { return (float) TableFactory::getFactoryTableNames().indexOf (name); };
    const auto with = [] (Values a, const Values& b) { a.insert (a.end(), b.begin(), b.end()); return a; };

    // One chord change, held: the same patch on Crossfade and on Nomad.
    const std::vector<Note> chords { { 0.0, 4.0, 45 }, { 0.0, 4.0, 52 }, { 0.0, 4.0, 57 }, { 0.0, 4.0, 61 }, { 4.0, 4.0, 42 }, { 4.0, 4.0, 54 }, { 4.0, 4.0, 57 }, { 4.0, 4.0, 61 } };
    const Values soft { { "sub_on", 0.0f }, { "osc1_table", tableNamed ("Vowels Male") }, { "osc1_frame", 0.35f }, { "f1_cutoff", 20000.0f }, { "amp_attack", 0.05f }, { "amp_sustain", 1.0f }, { "amp_release", 0.6f } };
    const Values nomad { { "osc1_frame_blend", (float) FrameBlend::nomad } };
    render ("1a chord, the plain table", {}, soft, chords, 9.0);
    render ("1b the same chord on Nomad", {}, with (soft, nomad), chords, 9.0);
    // WANDER from 0 to full and back, nothing else moving.
    render ("2 WANDER up and back to 0", {}, with (soft, with (nomad, { { "osc1_nomad_wander", 0.0f } })), { { 0.0, 11.0, 45 }, { 0.0, 11.0, 52 } }, 12.0,
            [] (IlanaSynthAudioProcessor& p, double t) { setParam (p, "osc1_nomad_wander", (float) juce::jlimit (0.0, 1.0, t < 6.0 ? (t - 1.0) / 4.0 : (8.0 - t) / 2.0)); });
    // The four presets.
    render ("3 Nomad Choir", "Nomad Choir", {}, chords, 10.0);
    render ("4 Overtone Nomad", "Overtone Nomad", {}, { { 0.0, 9.0, 38 } }, 11.0);
    std::vector<Note> bass, plucks;
    const int line[] { 33, 33, 45, 33, 36, 36, 31, 43 }, arp[] { 57, 64, 69, 73, 76, 73, 69, 64 };
    for (int i = 0; i < 24; ++i)
        bass.push_back ({ i * 0.25, 0.23, line[i % 8] });
    for (int i = 0; i < 16; ++i)
        plucks.push_back ({ i * 0.375, 0.3, arp[i % 8] + (i >= 8 ? -2 : 0) });
    render ("5 Crawling Bass", "Crawling Bass", {}, bass, 7.0);
    render ("6 Scattered Pluck", "Scattered Pluck", {}, plucks, 8.0);
}
} // namespace NomadTest

void runNomadTests()
{
    using namespace NomadTest;
    std::cout << "--- FRAME BLEND Nomad ---" << std::endl;
    if (const auto folder = juce::SystemStats::getEnvironmentVariable ("ILANA_NOMAD_DEMO", ""); folder.isNotEmpty())
        renderDemos (juce::File (folder));

    Wavetable source;
    source.buildFromFrames (distinctFrames(), false);
    const auto table = Recall::makeTable (source);
    if (table == nullptr)
    {
        check (false, "Nomad has no memories to play");
        return;
    }

    // Left alone it is the table.
    for (const auto rate : { 44100.0, 48000.0, 96000.0 })
        for (const auto pitch : { 55.0, 880.0, 2900.0 }) // (none with a harmonic right at the top of the band)
        {
            Nomad::Settings still;
            still.wander = still.carry = still.trade = still.width = 0.0f;
            Choir choir (*table, { pitch }, still, rate);
            choir.frame = 0.4f; // (the third of six frames)
            const auto out = choir.play (0.5);
            UnisonBank plain;
            plain.setSampleRate (rate);
            plain.setWavetable (&source);
            const float gain = 1.0f, half = 0.7071f;
            plain.setWeights (&gain, &half, &half, 1);
            const double ratio = 1.0;
            plain.setFrequencies (pitch, &ratio, 1);
            plain.resetPhase (0, 0.0);
            std::vector<float> expected (out.size()), difference (out.size());
            for (size_t i = 0; i < out.size(); ++i)
            {
                expected[i] = plain.render (0.0, WavetableOscillator::frameReadFor (&source, 0.4f), 1.0, false).mono;
                difference[i] = expected[i] - out[i];
            }
            const auto db = 10.0 * std::log10 (powerOf (difference) / powerOf (expected) + 1.0e-20);
            check (db < -65.0, "at WANDER 0 a note is the table's own (" + juce::String (pitch, 0) + " Hz at " + juce::String (rate, 0) + ": difference " + juce::String (db, 1) + " dB)");
        }

    // A note's wave starts in memory nobody cleared: what it finds there is never heard.
    {
        auto clean = true;
        auto hopsHeard = 0;
        for (std::uint32_t seed = 1; seed <= 8; ++seed)
        {
            Nomad::Swarm swarm;
            swarm.prepare (48000.0);
            swarm.seed (seed);
            Nomad::Settings settings;
            settings.wander = 0.9f;
            settings.scatter = seed % 2 == 0 ? 1.0f : 0.0f;
            std::array<Nomad::Input, 2> inputs;
            auto wave = Nomad::Wave::create();
            wave->spoil();
            for (int tick = 0; tick < 200; ++tick)
            {
                for (size_t v = 0; v < inputs.size(); ++v)
                    inputs[v] = { true, true, 1, v == 0 ? 220.0 : 330.0, 0.4f, settings, table->getMemories() };
                const auto length = swarm.begin (inputs.data(), (int) inputs.size());
                // (How many harmonics fit changes under the hops, as on a glide.)
                wave->take (*swarm.getFrame (0), *table->getMemories(), 24 + (tick * 7) % 60, tick % 3 == 0, tick == 0);
                hopsHeard += wave->getNumTravellers();
                for (int i = 0; i < length; ++i)
                {
                    for (int lane = 0; lane < 3; ++lane)
                    {
                        const auto [l, r] = wave->travel (lane, (float) i / (float) length, 0.005f);
                        clean = clean && std::isfinite (l) && std::isfinite (r);
                    }
                    wave->step();
                }
                for (int i = 1; i <= Wavetable::frameSize; ++i)
                    clean = clean && std::isfinite (wave->newestRow()[i]);
                swarm.advance (length);
            }
        }
        check (clean && hopsHeard > 100, "a wave plays nothing of what its memory held before (" + juce::String (hopsHeard) + " hops)");
    }

    // Whatever the knobs, what rests is in tune; MEMORY keeps the places filled.
    {
        auto worst = 0.0;
        auto fewest = 1.0f, trading = 1.0f;
        for (const auto wander : { 0.2f, 0.6f, 1.0f })
            for (const auto grip : { 0.0f, 0.5f, 1.0f })
            {
                Nomad::Settings settings;
                settings.wander = wander;
                settings.grip = grip;
                Choir choir (*table, { 110.0, 165.0, 220.0 }, settings);
                choir.play (1.0);
                worst = juce::jmax (worst, choir.rest().first);
                choir.settings.wander = 0.0f;
                choir.play (1.5);
                // (A trade leaves its place empty for a moment: over a second, and then without trades.)
                auto filled = 0.0f;
                for (int i = 0; i < 20; ++i)
                {
                    choir.play (0.05);
                    filled += choir.rest().second / 20.0f;
                }
                trading = juce::jmin (trading, filled);
                choir.settings.trade = 0.0f;
                choir.play (2.0);
                fewest = juce::jmin (fewest, choir.rest().second);
            }
        check (worst == 0.0, "harmonics at rest are on a whole multiple at every WANDER and GRIP (worst " + juce::String (worst, 6) + " places off)");
        check (trading > 0.97f, "a second and a half after WANDER goes to 0 the places are filled again while notes trade (" + juce::String (trading * 100.0f, 1) + "% on average)");
        check (fewest > 0.9999f, "and every one of them without trades (" + juce::String (fewest * 100.0f, 1) + "% at worst)");
    }

    // Notes that share harmonics trade them, a tritone has none to trade, and the top stays full.
    {
        const auto traffic = [&] (double ratio)
        {
            Choir choir (*table, { 110.0, 110.0 * ratio }, {});
            choir.play (4.0);
            return (double) choir.swarm.getCrossings() / 4.0;
        };
        const auto octave = traffic (2.0), fifth = traffic (1.5), tempered = traffic (std::exp2 (7.0 / 12.0)), tritone = traffic (std::exp2 (0.5));
        check (octave > 5.0 && fifth > 5.0 && tempered > 5.0 && tritone == 0.0,
               "an octave and a fifth trade harmonics, a tritone none (" + juce::String (octave, 1) + ", " + juce::String (fifth, 1) + ", " + juce::String (tempered, 1) + ", "
                   + juce::String (tritone, 1) + " a second)");
        Nomad::Settings apart;
        apart.trade = 0.0f;
        Choir choir (*table, { 110.0, 165.0 }, apart);
        choir.play (2.0);
        check (choir.swarm.getCrossings() == 0 && choir.swarm.getHops() > 20, "TRADE 0 keeps the notes apart, WANDER still moves them");
    }

    // The same start gives the same sound; another gives another.
    {
        Choir a (*table, { 110.0, 165.0 }, {}), b (*table, { 110.0, 165.0 }, {}), c (*table, { 110.0, 165.0 }, {}, 48000.0, 8);
        const auto first = a.play (0.5);
        check (first == b.play (0.5) && first != c.play (0.5), "one seed, one sound");
    }

    // No clicks: with hops, trades, and notes coming in, nothing gets into the
    // empty band above the notes' harmonics (24 of them, 60 at most after wandering).
    {
        Nomad::Settings busy;
        busy.wander = 0.8f;
        busy.trade = 1.0f;
        Choir choir (*table, { 110.0 }, busy);
        auto out = choir.play (0.5);
        choir.add (165.0);
        for (const auto s : choir.play (1.0))
            out.push_back (s);
        auto high = out;
        for (int pass = 0; pass < 3; ++pass)
        {
            auto filter = juce::dsp::IIR::Coefficients<float>::makeHighPass (48000.0, 14000.0f);
            juce::dsp::IIR::Filter<float> f (filter);
            for (auto& s : high)
                s = f.processSample (s);
        }
        // (From the second note's start on, which is itself a start from nothing.)
        const std::vector<float> after (high.begin() + 24000 + 2400, high.end());
        const auto db = 10.0 * std::log10 (powerOf (after) / powerOf (out) + 1.0e-20);
        check (db < -75.0, "hops and trades don't click (" + juce::String (db, 1) + " dB above 14 kHz)");
    }

    // Hard settings on every sample rate, high and low notes: finite, and in bounds.
    for (const auto rate : { 22050.0, 44100.0, 192000.0 })
        for (const auto frequency : { 8.0, 440.0, 9000.0 })
        {
            auto peak = 0.0f, finite = 1.0f;
            Choir choir (*table, { frequency, frequency * 1.5, frequency * 2.0 }, {}, rate);
            for (int i = 0; i < 8; ++i)
            {
                choir.settings = { (float) (i % 2), (float) (i % 3) / 2.0f, (float) (i % 4) / 3.0f, 1.0f, (float) (i % 2), (float) (i % 5) / 4.0f, (float) (i % 3) - 1.0f, 1.0f, 1.0f };
                choir.frame = (float) (i % 5) / 4.0f;
                for (auto& in : choir.inputs)
                    in.note += (i % 4 == 3) ? 100u : 0u; // (and new notes)
                for (const auto s : choir.play (0.05))
                {
                    peak = juce::jmax (peak, std::abs (s));
                    finite = std::isfinite (s) ? finite : 0.0f;
                }
            }
            check (finite > 0.0f && peak > 0.001f && peak < 9.0f,
                   "extremes stay in bounds at " + juce::String (rate, 0) + " Hz, notes from " + juce::String (frequency, 0) + " Hz (peak " + juce::String (peak, 2) + ")");
        }

    // Through the processor: three held notes, the table's own frames.
    const auto render = [] (int blend, std::vector<std::pair<const char*, float>> values, std::vector<float>& out, int blockSize = 512,
                            std::vector<int> keys = { 45, 52, 57 }, std::function<void (IlanaSynthAudioProcessor&)> atEnd = {})
    {
        IlanaSynthAudioProcessor processor;
        processor.setNonRealtime (true);
        processor.setUserTable (0, WavetableDoc::fromFrames ("Six", distinctFrames()));
        setParam (processor, "sub_on", 0.0f);
        setParam (processor, "osc1_table", (float) TableFactory::getNumFactoryTables());
        setParam (processor, "osc1_frame_blend", (float) blend);
        for (const auto& [id, value] : values)
            setParam (processor, id, value);
        processor.prepareToPlay (48000.0, blockSize);
        juce::AudioBuffer<float> buffer (2, blockSize);
        auto peak = 0.0f;
        out.clear();
        for (int from = 0, block = 0; from < 48000; from += blockSize, ++block)
        {
            juce::MidiBuffer midi;
            if (block == 0)
                for (const auto key : keys)
                    midi.addEvent (juce::MidiMessage::noteOn (1, key, 0.8f), 0);
            buffer.clear();
            processor.processBlock (buffer, midi);
            for (int c = 0; c < 2; ++c)
                out.insert (out.end(), buffer.getReadPointer (c), buffer.getReadPointer (c) + blockSize);
            peak = juce::jmax (peak, buffer.getMagnitude (0, blockSize));
        }
        if (atEnd != nullptr)
            atEnd (processor);
        return peak;
    };

    {
        std::vector<float> plain, moved, nomad, again, loose;
        render (FrameBlend::crossfade, {}, plain);
        render (FrameBlend::crossfade, { { "osc1_nomad_wander", 1.0f }, { "osc1_nomad_grip", 0.0f }, { "osc1_nomad_width", 1.0f }, { "osc1_nomad_climb", 1.0f } }, moved);
        check (plain == moved, "Nomad's knobs change nothing on the other blends, bit for bit");
        auto crossings = 0, dots = 0;
        const auto peak = render (FrameBlend::nomad, {}, nomad, 512, { 45, 52, 57 }, [&] (IlanaSynthAudioProcessor& p)
        {
            crossings = p.getNomadSwarmForTest (0).getCrossings();
            dots = p.getNomadDisplay (0).count.load();
        });
        render (FrameBlend::nomad, {}, again);
        render (FrameBlend::nomad, { { "osc1_nomad_wander", 1.0f }, { "osc1_nomad_climb", 1.0f } }, loose);
        check (peak > 0.05f && nomad == again && nomad != plain, "a patch on Nomad plays, and plays the same every time");
        check (loose != nomad, "WANDER and CLIMB reach the swarm");
        check (crossings > 0, "held notes trade harmonics in the synth (" + juce::String (crossings) + " in a second)");
        check (dots > 20, "the picture gets the harmonics (" + juce::String (dots) + ")");
        const auto db = 10.0 * std::log10 (powerOf (nomad) / powerOf (plain));
        check (std::abs (db) < 6.0, "Nomad is about as loud as the plain table (" + juce::String (db, 1) + " dB)");
    }

    // The threaded and one-by-one paths hear the same swarm.
    {
        std::vector<float> one, many;
        const std::vector<int> keys { 45, 48, 52, 55, 57, 60 };
        render (FrameBlend::nomad, { { "multi_core", 0.0f } }, one, 512, keys);
        render (FrameBlend::nomad, { { "multi_core", 1.0f } }, many, 512, keys);
        auto worst = 0.0f;
        for (size_t i = 0; i < one.size(); ++i)
            worst = juce::jmax (worst, std::abs (one[i] - many[i]));
        check (worst < 1.0e-5f, "MULTI-CORE plays the same Nomad (difference " + juce::String (worst, 8) + ")");
    }

    // Warps, unison, a second oscillator, odd block sizes.
    for (const auto size : { 64, 441, 1024 })
    {
        std::vector<float> busy;
        const auto loud = render (FrameBlend::nomad, { { "osc1_unison", 7.0f }, { "osc1_warp", (float) Warp::Sync }, { "osc1_warp_amt", 0.4f }, { "osc1_spectral", 3.0f },
                                                       { "osc1_spectral_amt", 0.7f }, { "osc2_on", 1.0f }, { "osc2_frame_blend", (float) FrameBlend::nomad }, { "osc1_nomad_scatter", 1.0f } },
                                  busy, size);
        auto finite = true;
        for (const auto s : busy)
            finite = finite && std::isfinite (s);
        check (finite && loud > 0.05f && loud < 6.0f, "Nomad on two oscillators with unison and warps, blocks of " + juce::String (size) + " (peak " + juce::String (loud, 2) + ")");
    }

    // A route per note, and a saved patch.
    {
        IlanaSynthAudioProcessor processor;
        processor.setNonRealtime (true);
        setParam (processor, "osc1_frame_blend", (float) FrameBlend::nomad);
        setParam (processor, "osc1_nomad_wander", 0.0f);
        VoiceKnobLab::route (processor, 1, Mod::Source::Velocity, "osc1_nomad_wander", 1.0f);
        const auto r = VoiceKnobLab::play (processor, "osc1_nomad_wander", 48, 20, 55, 127);
        check (r.found && std::abs (r.firstAfter - 20.0f / 127.0f) < 0.01f && std::abs (r.second - 1.0f) < 0.01f, "velocity into WANDER per note (" + juce::String (r.found ? 1 : 0) + ": " + juce::String (r.firstBefore, 3) + ", " + juce::String (r.firstAfter, 3) + ", " + juce::String (r.second, 3) + ")");

        juce::MemoryBlock state;
        setParam (processor, "osc1_nomad_climb", -0.4f);
        processor.getStateInformation (state);
        IlanaSynthAudioProcessor restored;
        restored.setStateInformation (state.getData(), (int) state.getSize());
        check (restored.apvts.getRawParameterValue ("osc1_frame_blend")->load() == (float) FrameBlend::nomad
                   && std::abs (restored.apvts.getRawParameterValue ("osc1_nomad_climb")->load() + 0.4f) < 0.001f,
               "a patch keeps Nomad and its knobs");
    }

    // Changing FRAME BLEND under held notes: no step bigger than the patch's own.
    {
        IlanaSynthAudioProcessor processor;
        processor.setNonRealtime (true);
        setParam (processor, "sub_on", 0.0f);
        processor.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> buffer (2, 256);
        auto finite = true;
        auto peak = 0.0f;
        for (int block = 0; block < 300; ++block)
        {
            juce::MidiBuffer midi;
            if (block == 0)
                for (const auto key : { 45, 52 })
                    midi.addEvent (juce::MidiMessage::noteOn (1, key, 0.8f), 0);
            if (block % 30 == 15)
                setParam (processor, "osc1_frame_blend", (float) ((block / 30) % FrameBlend::count));
            buffer.clear();
            processor.processBlock (buffer, midi);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 256; ++i)
                    finite = finite && std::isfinite (buffer.getSample (c, i));
            peak = juce::jmax (peak, buffer.getMagnitude (0, 256));
        }
        check (finite && peak > 0.02f && peak < 3.0f, "FRAME BLEND changed under held notes (peak " + juce::String (peak, 2) + ")");
    }

    // What it costs beside the same chord on Crossfade, in the synth.
    {
        const auto costOf = [] (int blend, float wander)
        {
            IlanaSynthAudioProcessor processor;
            processor.setNonRealtime (true);
            setParam (processor, "sub_on", 0.0f);
            setParam (processor, "multi_core", 0.0f);
            setParam (processor, "osc1_frame_blend", (float) blend);
            setParam (processor, "osc1_nomad_wander", wander);
            processor.prepareToPlay (48000.0, 512);
            juce::AudioBuffer<float> buffer (2, 512);
            auto from = 0.0;
            constexpr auto blocks = 400;
            for (int block = -20; block < blocks; ++block)
            {
                juce::MidiBuffer midi;
                if (block == -20)
                    for (const auto key : { 36, 43, 48, 52 })
                        midi.addEvent (juce::MidiMessage::noteOn (1, key, 0.8f), 0);
                if (block == 0)
                    from = juce::Time::getMillisecondCounterHiRes();
                buffer.clear();
                processor.processBlock (buffer, midi);
            }
            return (juce::Time::getMillisecondCounterHiRes() - from) / (blocks * 512 / 48.0) * 100.0;
        };
        const auto plain = costOf (FrameBlend::crossfade, 0.0f), still = costOf (FrameBlend::nomad, 0.0f), loose = costOf (FrameBlend::nomad, 0.6f);
        std::cout << "  (four low notes, the whole synth: " << juce::String (plain, 2) << "% of a core on Crossfade, " << juce::String (still, 2) << "% on Nomad at WANDER 0, "
                  << juce::String (loose, 2) << "% at 0.6)" << std::endl;
        checkTiming (loose < plain + 6.0, "Nomad on a chord of four costs under 6% of a core more");
    }
}
