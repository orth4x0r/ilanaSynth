#pragma once

// FRAME BLEND Nomad (2027-01-02; ilana's own method, "Nomad harmonics"): one
// preset for each of the four things it does, on the settings of that
// paper's examples. Appended after every earlier preset (indices never
// move). Included from PresetLibrary.h inside Presets::Library.

inline void addNomadPresets (const std::function<void (const FactoryPreset&)>& add)
{
    const auto nomad = [] (Builder& b, float wander, float grip, float carry, float trade, float slide, float memory, float climb = 0.0f, float scatter = 0.0f) -> Builder&
    {
        return b.set ("osc1_frame_blend", (float) FrameBlend::nomad)
                .set ("osc1_nomad_wander", wander).set ("osc1_nomad_grip", grip).set ("osc1_nomad_carry", carry)
                .set ("osc1_nomad_trade", trade).set ("osc1_nomad_slide", slide).set ("osc1_nomad_memory", memory)
                .set ("osc1_nomad_climb", climb).set ("osc1_nomad_scatter", scatter);
    };
    const auto knobs = [] (Builder& b) -> Builder&
    {
        return b.macro (1, "WANDER", { { param ("osc1_nomad_wander"), 0.5f } })
                .macro (2, "GRIP", { { param ("osc1_nomad_grip"), 0.45f } })
                .macro (3, "CLIMB", { { param ("osc1_nomad_climb"), 0.5f } });
    };

    // Hold a chord: its notes trade harmonics, and the wandering turns the vowel over by itself.
    {
        Builder b ("Nomad Choir", "Pad");
        b.osc1 (VowelsFemale, 0.35f, 0.75f).filter1 (LP, 9000.0f, 0.0f, 0.0f, 1.0f, 0.2f).amp (0.5f, 1.0f, 1.0f, 1.8f);
        add (knobs (nomad (b, 0.52f, 0.5f, 0.65f, 0.8f, 0.35f, 0.6f))
                 .macro (4, "SPACE", { { D::FxReverbMix, 0.4f } })
                 .fx ({ FxReverb }).reverb (Hall, 0.75f, 0.28f).master (-7.5f));
    }

    // One held note sings: a slow LFO sends the overtones up and down.
    {
        Builder b ("Overtone Nomad", "Lead");
        b.osc1 (SoftSaw, 0.6f, 0.75f).filter1 (LP, 12000.0f, 0.0f).amp (0.05f, 1.0f, 1.0f, 0.6f)
         .lfo (1, Sine, 0.22f).mod (Lfo1, Target { param ("osc1_nomad_climb"), 0.5f });
        add (knobs (nomad (b, 0.5f, 0.45f, 0.85f, 0.3f, 0.45f, 0.5f))
                 .macro (4, "ECHO", { { D::FxDelayMix, 0.35f } })
                 .fx ({ FxDelay, FxReverb }).delay (D1_8D, 0.4f, 0.18f, true).reverb (Hall, 0.6f, 0.2f).master (-9.5f));
    }

    // The fundamental never leaves, so the low end stands while the top crawls.
    {
        Builder b ("Crawling Bass", "Bass");
        b.osc1 (SawToSquare, 0.35f, 0.8f).filter1 (LadderLP, 1400.0f, 0.15f, 1.2f, 1.3f, 0.3f, true).fenv (0.002f, 0.35f, 0.45f, 0.2f)
         .amp (0.003f, 0.3f, 1.0f, 0.15f).mono (0.04f);
        add (knobs (nomad (b, 0.62f, 0.42f, 0.7f, 0.0f, 0.12f, 0.4f)).set ("osc1_nomad_width", 0.25f)
                 .macro (4, "OPEN", { { D::Filter1Cutoff, 0.45f } })
                 .fx ({ FxDrive }).driveFx (1.8f, 0.3f).master (-4.0f));
    }

    // Every pluck starts with its harmonics thrown about; they ring like metal and find their places.
    {
        Builder b ("Scattered Pluck", "Pluck");
        b.osc1 (GlassHarmonics, 0.4f, 0.8f).filter1 (LP, 14000.0f, 0.0f).amp (0.001f, 0.9f, 0.0f, 0.7f).velocity (0.5f);
        add (knobs (nomad (b, 0.12f, 0.62f, 0.3f, 0.0f, 0.75f, 1.0f, 0.0f, 0.55f))
                 .macro (4, "SCATTER", { { param ("osc1_nomad_scatter"), 0.45f } })
                 .fx ({ FxDelay, FxReverb }).delay (D1_8, 0.35f, 0.16f, true).reverb (Plate, 0.5f, 0.2f).master (1.0f));
    }
}
