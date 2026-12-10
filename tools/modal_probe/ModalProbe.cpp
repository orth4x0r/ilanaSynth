// Dev tool: drives one ModalEngine directly (no synth around it) over a grid of
// parts and knobs and prints, per case, the level, the peak, how much of the
// time the safety limit is working, and how harmonic-flat ("saw-like") the
// held tone is. ILANA_PROBE_WAV=dir writes each case as a WAV.
//   ilanaModalProbe [howl values...]
#include <juce_audio_formats/juce_audio_formats.h>
#include "dsp/ModalEngine.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

struct Result { double rmsDb, peak, limited, flat, tailDb; };

static Result run (int exc, int str, int body, float howl, float decay, float grip, float noteHz, float vel,
                   std::vector<float>* keep, double sr = 48000.0)
{
    ModalEngine e;
    e.prepare (sr);
    e.setParts (exc, str, body);
    e.setParams (decay, 0.35f, 0.0f, 0.0f, grip, 0.5f, 0.35f, 0.5f, howl, false);
    e.setShape (1.0f, 1.0f);
    e.setNote (noteHz);
    e.trigger (vel, 0.37f);
    const int held = (int) (2.0 * sr), total = (int) (3.5 * sr);
    double sum = 0, peak = 0, lim = 0, tail = 0;
    std::vector<float> x ((size_t) total);
    for (int i = 0; i < total; ++i)
    {
        const auto s = e.process (0.0f, i < held);
        x[(size_t) i] = s;
        if (i > sr / 2 && i < held) { sum += s * s; if (std::abs (s) > 2.0f) ++lim; }
        if (i > held + (int) (1.0 * sr)) tail += s * s;
        peak = juce::jmax (peak, (double) std::abs (s));
    }
    const auto n = held - sr / 2;
    // Harmonic flatness: DFT magnitudes at k * f0, k = 1..16, over the held part;
    // a saw falls 6 dB/oct, a struck string far faster. Report the slope in dB/oct.
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int m = 0;
    for (int k = 1; k <= 16; ++k)
    {
        const auto w = juce::MathConstants<double>::twoPi * k * noteHz / sr;
        if (k * noteHz > sr * 0.45) break;
        double re = 0, im = 0;
        for (int i = (int) (sr / 2); i < held; ++i) { re += x[(size_t) i] * std::cos (w * i); im += x[(size_t) i] * std::sin (w * i); }
        const auto db = 10.0 * std::log10 ((re * re + im * im) / (n * n) + 1e-20);
        const auto lx = std::log2 ((double) k);
        sx += lx; sy += db; sxx += lx * lx; sxy += lx * db; ++m;
    }
    const auto slope = (m * sxy - sx * sy) / (m * sxx - sx * sx);
    if (keep) *keep = x;
    return { 10.0 * std::log10 (sum / n + 1e-20), peak, lim / n, slope, 10.0 * std::log10 (tail / (total - held - sr) + 1e-20) };
}

int main (int argc, char** argv)
{

    std::vector<float> howls;
    for (int i = 1; i < argc; ++i) howls.push_back ((float) std::atof (argv[i]));
    if (howls.empty()) howls = { 0.0f, 0.3f, 0.5f, 0.7f, 0.85f, 1.0f };
    const char* excN[] { "Bow", "Pluck", "Hammer", "Mallet", "Breath", "HamGrand", "PluckNylon" };
    const char* strN[] { "Gut", "Steel", "Wire", "Bar", "Plate", "Bell", "GrandStr", "Nylon" };
    const auto wavDir = juce::SystemStats::getEnvironmentVariable ("ILANA_PROBE_WAV", "");
    const auto bodies = std::atoi (std::getenv ("ILANA_PROBE_BODIES") ? std::getenv ("ILANA_PROBE_BODIES") : "6");
    const auto note = std::getenv ("ILANA_PROBE_HZ") ? (float) std::atof (std::getenv ("ILANA_PROBE_HZ")) : 220.0f;
    std::printf ("exc        str      body howl   rmsDb  peak  lim%%  slope  tailDb\n");
    for (int exc = 0; exc < 7; ++exc)
        for (int str = 0; str < 8; ++str)
            for (int body = 0; body < bodies; ++body)
                for (auto h : howls)
                {
                    if (const char* only = std::getenv ("ILANA_PROBE_ONLY"))   // "exciter,string,body;..." to render only those
                    {
                        const auto want = juce::StringArray::fromTokens (only, ";", "");
                        if (! want.contains (juce::String (exc) + "," + juce::String (str) + "," + juce::String (body)))
                            continue;
                    }
                    std::vector<float> x;
                    const auto r = run (exc, str, body, h, 0.75f, 0.5f, note, 0.8f, wavDir.isEmpty() ? nullptr : &x);
                    std::printf ("%-10s %-8s %4d %4.2f %7.1f %5.2f %5.1f %6.1f %7.1f\n", excN[exc], strN[str], body, h, r.rmsDb, r.peak,
                                 100.0 * r.limited, r.flat, r.tailDb);
                    if (wavDir.isNotEmpty())
                    {
                        juce::File f (wavDir + juce::String::formatted ("/%s-%s-b%d-h%.2f.wav", excN[exc], strN[str], body, h));
                        f.deleteFile();
                        juce::WavAudioFormat fmt;
                        std::unique_ptr<juce::AudioFormatWriter> w (fmt.createWriterFor (new juce::FileOutputStream (f), 48000.0, 1, 24, {}, 0));
                        juce::AudioBuffer<float> b (1, (int) x.size());
                        for (size_t i = 0; i < x.size(); ++i) b.setSample (0, (int) i, x[i] * 0.25f);
                        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
                    }
                }
}
