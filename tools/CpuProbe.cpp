// temp probe: plays a 16th-note pluck line + chords for N s, prints CPU % per second and voices
#include <juce_audio_processors/juce_audio_processors.h>
#include <chrono>
#include <iostream>
#include <cstdlib>
#include "PluginProcessor.h"
#include "dsp/Voice.h"
int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const double rate = 48000; const int block = std::getenv ("BLK") ? std::atoi (std::getenv ("BLK")) : 256;
    IlanaSynthAudioProcessor p;
    p.prepareToPlay (rate, block);
    if (argc > 1 && juce::String (argv[1]) != "-" && ! p.loadUserPreset (juce::File (argv[1]))) { std::cerr << "load failed\n"; return 1; }
    const int playSec = std::getenv ("PLAYSEC") ? std::atoi (std::getenv ("PLAYSEC")) : 1000;
    if (auto* mc = p.apvts.getParameter ("multi_core"); mc != nullptr && std::getenv ("MC"))
        mc->setValueNotifyingHost (std::atoi (std::getenv ("MC")) ? 1.0f : 0.0f);
    const int seconds = argc > 2 ? std::atoi (argv[2]) : 20;
    const int notes[] = { 48, 55, 60, 63, 67, 70, 72, 75 };
    juce::AudioBuffer<float> buf (2, block);
    // warm up (tables)
    { juce::MidiBuffer m; for (int i = 0; i < 400; ++i) p.processBlock (buf, m); }
    const int blocksPerSec = (int) (rate / block);
    const int sixteenth = (int) (rate * 0.125); // 120 bpm
    long long sample = 0; int step = 0;
    for (int s = 0; s < seconds; ++s)
    {
        double secCost = 0, worst = 0; int maxV = 0;
        for (int b = 0; b < blocksPerSec; ++b)
        {
            juce::MidiBuffer m;
            for (int i = 0; i < block; ++i)
                if (s < playSec && (sample + i) % sixteenth == 0)
                {
                    int n = notes[step % 8];
                    m.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), i);
                    if (i + 1000 < block) {}
                    ++step;
                }
            // note offs 60 ms after on
            for (int i = 0; i < block; ++i)
                if ((sample + i) % sixteenth == (int) (rate * 0.06))
                    m.addEvent (juce::MidiMessage::noteOn (1, notes[(step - 1) % 8], (juce::uint8) 0), i);
            buf.clear();
            auto t0 = std::chrono::steady_clock::now();
            p.processBlock (buf, m);
            { const double d = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count(); secCost += d; worst = std::max (worst, d * rate / block * 100.0); }
            int v = 0;
            v = p.getRenderingVoiceCount();
            maxV = std::max (maxV, v);
            sample += block;
        }
        std::cout << "sec " << s << " cpu " << (secCost * 100.0) << " % worst " << worst << " % voices " << maxV << "\n";
    }
    std::cout.flush(); std::_Exit (0);
}
