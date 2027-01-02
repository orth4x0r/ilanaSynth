#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <complex>
#include <memory>
#include <vector>

// How an oscillator reads between two frames as its frame position moves
// (oscN_frame_blend). Crossfade is what every older patch does.
namespace FrameBlend
{
inline constexpr int crossfade = 0, spectral = 1, stepped = 2, recall = 3, nomad = 4, count = 5;
inline constexpr const char* names[count] { "Crossfade", "Spectral", "Stepped", "Recall", "Nomad" };
} // namespace FrameBlend

namespace Recall
{
struct Memories; // dsp/Recall.h
}

class Wavetable
{
public:
    static constexpr int frameSize = 2048;
    static constexpr int numHarmonics = frameSize / 2;
    static constexpr int numLevels = 11;

    Wavetable() = default;

    enum class LoadMode
    {
        Automatic,    // frame-sliced wavetable if the length says so, else resynthesize
        Frames,       // the file is already a wavetable: back-to-back single cycles
        Resynthesize, // any audio: detect the pitch and cut one cycle per frame
        Vocode,       // any audio: each frame takes its harmonic levels from the spectrum at that point in time
        TimeSlice     // any audio: the file is cut into equal time slices, each squeezed into one cycle
    };

    bool loadFromFile (const juce::File& file, LoadMode mode = LoadMode::Automatic);

    // The frames a file holds (2048 samples each), without building a table.
    static bool readFrames (const juce::File& file, LoadMode mode, std::vector<std::vector<float>>& frames);

    // A wavetable .wav's frame size from its "clm " / "uhWT" chunk, or 0.
    static int readWavFrameSize (const juce::File& file);

    // Builds frames from arbitrary audio by pitch-detecting it and taking up
    // to maxFrames single cycles spread across it. Returns false if no pitch
    // was found (in which case fixed windows are used).
    static bool resynthesize (const std::vector<float>& audio, double sampleRate,
                              std::vector<std::vector<float>>& frames, int maxFrames = 64);

    // Vocode: frames whose harmonics follow the audio's spectrum at evenly spaced points (a fixed phase set keeps them smooth).
    static void vocode (const std::vector<float>& audio, std::vector<std::vector<float>>& frames, int numFrames = 32);

    // Time slice: the audio cut into equal slices, each resampled to one cycle.
    static void timeSlice (const std::vector<float>& audio, std::vector<std::vector<float>>& frames, int numFrames = 32);

    // Detected period in samples (fractional), or 0 if the audio is unpitched.
    static double detectPeriod (const float* audio, int numSamples, double sampleRate);
    // normalise scales the whole table to a peak of 1; a table derived from
    // an already normalised one passes false so its frames keep their level.
    void buildFromFrames (const std::vector<std::vector<float>>& frames, bool normalise = true);

    // FRAME BLEND Spectral: a copy of source with in-between frames whose
    // harmonics glide from one frame to the next (each harmonic's level moves
    // in a straight line, its phase turns the short way round), so a frame
    // sweep morphs without the thinning a plain crossfade gives where two
    // frames' phases disagree. Position 0..1 still lands on the same source
    // frames. nullptr for a table of fewer than two frames.
    static std::unique_ptr<Wavetable> makeSpectralBlend (const Wavetable& source);
    // One in-between frame of that blend, t (0..1) of the way from frame row a
    // to frame row b (rows as getFrameData gives them), as frameSize samples;
    // for the wave display, which shows FRAME between two frames.
    static std::vector<float> spectralBlendFrame (const float* a, const float* b, float t);

    int getNumFrames() const noexcept { return numFrames; }

    const float* getFrameData (int level, int frame) const noexcept
    {
        return levels[(size_t) level][(size_t) frame].data();
    }

    // One level's frames as a flat array of pointers: the unison bank reads
    // it once per sample per voice instead of walking the nested vectors.
    const float* const* getLevelFrames (int level) const noexcept
    {
        return framePointers.data() + (size_t) level * (size_t) numFrames;
    }

    int getLevelForFrequency (double frequency, double sampleRate) const noexcept;

    const juce::String& getName() const noexcept { return name; }
    void setName (juce::String newName) { name = std::move (newName); }

    // FRAME BLEND Recall: a table made by Recall::makeTable carries its
    // frames' harmonics, and an oscillator that plays it recalls them
    // instead of reading the frames (UnisonBank). nullptr on every other table.
    const Recall::Memories* getMemories() const noexcept { return memories.get(); }
    void setMemories (std::shared_ptr<const Recall::Memories> newMemories) { memories = std::move (newMemories); }

private:
    void buildLevels (const std::vector<std::vector<float>>& frames, bool normalise);

    int numFrames = 0;
    juce::String name;
    std::vector<std::vector<std::vector<float>>> levels;
    std::vector<const float*> framePointers;
    std::shared_ptr<const Recall::Memories> memories;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Wavetable)
};
