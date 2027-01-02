#pragma once

#include "Recall.h"

#include <limits>

// FRAME BLEND Nomad: the harmonics of every note this oscillator plays are
// one shared population, and they travel.
//
// ilana's method (2027-01-01, "Nomad harmonics"): a harmonic rests on a place,
// one of its note's multiples, and friction holds it there. A push stronger
// than the grip sends it to the next place. Where two notes share a harmonic
// it can change note. A memory made of the table's frames says how loud each
// place should be, and calls strays back to the places left empty.
//
// What this does differently from the paper's prototype:
//   - A harmonic is either at rest, exactly in tune and in the table's own
//     phase, or on a hop of known length. Nothing can hang between places,
//     and after a hop it stays put for a while that grows with GRIP.
//   - The fundamental belongs to its note. Wanderers turn round at place 2.
//   - Everything at rest is drawn into one cycle (as Recall's wave is), so
//     FM, warps, unison and glides work on it, and at WANDER 0 it is the
//     table. Only the harmonics on a hop are sines of their own.
//   - Strays go back to an empty place in one glide, each with its own, and a
//     note that gave harmonics away gets them back.
//   - The memory compares what makes the frames differ (their mean is taken
//     out) and FRAME holds it less as MEMORY rises, so the wandering itself
//     can turn the wave into another frame.
namespace Nomad
{
inline constexpr int maxPlaces = Recall::memoryLevels; // a note's harmonics that can travel; the ones above stay home
inline constexpr int maxNotes = 64;                    // (one per voice)
inline constexpr int maxMovers = 96;                   // on one note, strays included
inline constexpr int maxTravellers = 64;               // on one note at once
inline constexpr int maxLanes = 16;

// The knobs. climb is -1..1, the rest 0..1.
struct Settings
{
    float wander = 0.45f, grip = 0.5f, carry = 0.5f, trade = 0.6f, slide = 0.4f, memory = 0.6f;
    float climb = 0.0f, scatter = 0.0f, width = 0.5f;
};

// What the swarm is told about a voice before every stretch of audio.
struct Input
{
    bool on = false;      // it sounds, and its oscillator plays on Nomad
    bool held = false;    // its key (or the pedal) is down
    std::uint32_t note = 0; // another number for every note the voice starts
    double frequency = 0.0;
    float frame = 0.0f;
    Settings settings;
    const Recall::Memories* memories = nullptr;
};

// One note's harmonics for the next stretch: where the levels at rest arrive
// by its end, and the ones on a hop.
struct Frame
{
    std::uint32_t serial = 0; // another number for every new frame
    bool first = false;       // the note starts here: nothing to fade from
    bool stereo = false;
    int length = 1;           // samples
    float follow = 1.0f;      // how far the levels above the travelling ones move to the memory's
    std::array<float, Recall::maxMemories> weights {};
    alignas (16) float left[maxPlaces] {};
    alignas (16) float right[maxPlaces] {};

    struct Traveller
    {
        enum class Begin : std::uint8_t { no, fromRest, fromElsewhere };
        int slot = 0;      // stays the same for the whole hop
        int place = 1;     // where it is going
        int from = 1;      // the place it left (Begin::fromRest)
        Begin begin = Begin::no;
        float offset = 0.0f, offsetEnd = 0.0f; // places away from there, now and at the end
        float left = 0.0f, leftEnd = 0.0f, right = 0.0f, rightEnd = 0.0f;
        float align = 0.0f; // how much of its phase error is gone by the end
    };
    int numTravellers = 0;
    std::array<Traveller, maxTravellers> travellers;
};

// The population of one oscillator, for all its voices. The audio thread
// runs it before the voices render; they then only read their own frame.
class Swarm
{
public:
    // Ticks are 128 samples at 48 kHz whatever the sample rate.
    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        tickLength = 16 * juce::jmax (1, (int) (sampleRate * 8.0 / 48000.0 + 0.5)); // (whole sub-blocks of a voice)
        if (notes == nullptr)
            notes = std::make_unique<std::array<Note, maxNotes>>();
        reset();
    }

    void reset() noexcept
    {
        random = 0x6e6f6d61u;
        untilTick = 0;
        crossings = hops = 0;
        if (notes != nullptr)
            for (auto& note : *notes)
                note.clear();
        anyOn = false;
    }

    // Another run of chance (the tests; a synth starts every time from the same one).
    void seed (std::uint32_t value) noexcept { random = value * 2654435761u | 1u; }

    // Before a stretch of audio: notes that began or ended since the last
    // one, and the next tick if it is due. Returns how many samples may be
    // rendered before the next call.
    int begin (const Input* inputs, int count) noexcept
    {
        if (notes == nullptr)
            return 1 << 20; // (not prepared)
        count = juce::jmin (count, maxNotes);
        auto ticking = untilTick <= 0;
        if (ticking)
            untilTick = tickLength;
        anyOn = false;

        for (int i = 0; i < count; ++i)
        {
            auto& note = (*notes)[(size_t) i];
            const auto& in = inputs[i];
            if (! in.on || in.memories == nullptr || in.memories->count < 1 || in.frequency <= 0.0)
            {
                if (note.on)
                    note.clear();
                continue;
            }
            anyOn = true;
            note.starting = ! note.on || note.id != in.note;
            if (note.starting)
                note.clear();
            note.in = in;
            note.id = in.note;
            note.places = juce::jlimit (1, maxPlaces, (int) (0.49 * sampleRate / in.frequency));
        }

        // (Every hop goes on before any harmonic decides: one that changes note starts there whole.)
        if (ticking)
        {
            for (int i = 0; i < count; ++i)
                if (auto& note = (*notes)[(size_t) i]; note.on)
                    travel (note);
            for (int i = 0; i < count; ++i)
                if (auto& note = (*notes)[(size_t) i]; note.on)
                    decide (note, i, count);
        }

        for (int i = 0; i < count; ++i)
        {
            auto& note = (*notes)[(size_t) i];
            const auto& in = inputs[i];
            if (note.starting)
            {
                start (note, i, count);
                write (note, true);
            }
            else if (note.on && ticking && in.on)
                write (note, false);
        }
        for (int i = 0; i < count; ++i)
            (*notes)[(size_t) i].starting = false;
        return untilTick;
    }

    void advance (int samples) noexcept { untilTick -= samples; }

    bool isPlaying() const noexcept { return anyOn; }
    const Frame* getFrame (int voice) const noexcept
    {
        return notes != nullptr && juce::isPositiveAndBelow (voice, maxNotes) && (*notes)[(size_t) voice].on ? &(*notes)[(size_t) voice].frame : nullptr;
    }

    // For the display and the tests: one harmonic as it is now.
    struct Seen
    {
        double frequency = 0.0;
        float level = 0.0f;
        int note = 0, origin = 0, place = 0;
        bool resting = false;
    };
    template <typename Visitor>
    void visit (Visitor&& visitor) const
    {
        if (notes == nullptr)
            return;
        for (int n = 0; n < maxNotes; ++n)
        {
            const auto& note = (*notes)[(size_t) n];
            if (! note.on)
                continue;
            for (int i = 0; i < note.count; ++i)
            {
                const auto& mover = note.movers[(size_t) i];
                visitor (Seen { ((double) mover.place + mover.offset) * note.in.frequency, mover.heard, n, mover.origin, mover.place,
                                mover.state == State::resting });
            }
        }
    }

    int getCrossings() const noexcept { return crossings; }
    int getHops() const noexcept { return hops; }
    const std::array<float, Recall::maxMemories>& getWeights (int voice) const noexcept { return (*notes)[(size_t) voice].frame.weights; }

private:
    enum class State : std::uint8_t { resting, travelling, docking };

    struct Mover
    {
        int place = 1;       // where it rests, or is going
        int from = 1;        // where the hop began
        int born = 1;        // the place it got its own loudness at
        int origin = 0;      // the note it was born on (the display's colour)
        State state = State::resting;
        Frame::Traveller::Begin begin = Frame::Traveller::Begin::no;
        int slot = -1;
        int step = 0, steps = 1;
        float start = 0.0f;    // the hop's first offset, in places
        float offset = 0.0f;   // now
        float own = 0.0f;      // the loudness it carries
        float level = 0.0f;    // its loudness at rest
        float heard = 0.0f;    // and as it is played (a hop may be quieter)
        float walk = 0.0f, strength = 1.0f, pan = 0.0f;
        float rest = 0.0f;     // seconds before it may leave
    };

    struct Note
    {
        bool on = false, starting = false;
        std::uint32_t id = 0;
        Input in;
        int places = 1, count = 0;
        int age = 0;
        float makeUp = 1.0f;
        std::uint64_t slots = 0;
        std::array<Mover, maxMovers> movers;
        std::array<float, maxPlaces + 1> target {};     // what the memory wants at each place
        std::array<int, maxPlaces + 1> crowd {};        // harmonics at or going to each place
        std::array<float, maxPlaces + 1> ghostL {}, ghostR {}; // what left for another note, dying away
        Frame frame;

        // What makes the frames differ, over the places this note has: their
        // mean at length 1, and each one's difference from it, also at length 1.
        std::uint32_t compared = 0; // (Memories::id)
        int comparedPlaces = 0;
        std::array<float, maxPlaces> mean {};
        std::array<std::array<float, maxPlaces>, Recall::maxMemories> shape {};

        void compare() noexcept
        {
            const auto& memories = *in.memories;
            compared = memories.id;
            comparedPlaces = places;
            mean.fill (0.0f);
            const auto normalise = [this] (std::array<float, maxPlaces>& values)
            {
                auto power = 0.0f;
                for (int h = 0; h < places; ++h)
                    power += values[(size_t) h] * values[(size_t) h];
                const auto scale = power > 1.0e-10f ? 1.0f / std::sqrt (power) : 0.0f;
                for (int h = 0; h < places; ++h)
                    values[(size_t) h] *= scale;
            };
            for (int m = 0; m < memories.count; ++m)
            {
                auto& own = shape[(size_t) m];
                std::copy (memories.level[m], memories.level[m] + maxPlaces, own.begin());
                normalise (own);
                for (int h = 0; h < places; ++h)
                    mean[(size_t) h] += own[(size_t) h] / (float) memories.count;
            }
            for (int m = 0; m < memories.count; ++m)
            {
                for (int h = 0; h < places; ++h)
                    shape[(size_t) m][(size_t) h] -= mean[(size_t) h];
                normalise (shape[(size_t) m]);
            }
        }

        void clear() noexcept
        {
            on = false;
            compared = 0;
            count = 0;
            age = 0;
            slots = 0;
            makeUp = 1.0f;
            ghostL.fill (0.0f);
            ghostR.fill (0.0f);
            frame.numTravellers = 0;
        }
    };

    float unit() noexcept // 0..1
    {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return (float) (random >> 8) * (1.0f / 16777216.0f);
    }
    float either() noexcept { return unit() * 2.0f - 1.0f; } // -1..1

    double tickSeconds() const noexcept { return (double) tickLength / sampleRate; }
    int ticksFor (double seconds) const noexcept { return juce::jlimit (4, 400, (int) (seconds / tickSeconds() + 0.5)); }

    static void countCrowd (Note& note) noexcept
    {
        note.crowd.fill (0);
        for (int i = 0; i < note.count; ++i)
            ++note.crowd[(size_t) note.movers[(size_t) i].place];
    }

    // The frame this note sounds like, held by FRAME, and the levels it wants.
    static void recall (Note& note, bool fresh) noexcept
    {
        const auto& memories = *note.in.memories;
        const auto count = memories.count;
        const auto memory = fresh ? 0.0f : note.in.settings.memory;
        const auto step = memories.stepFor (note.in.frame);
        const auto places = note.places;
        if (note.compared != memories.id || note.comparedPlaces != places)
            note.compare();

        std::array<float, maxPlaces> sounding {};
        auto power = 0.0f;
        for (int i = 0; i < note.count; ++i)
            sounding[(size_t) note.movers[(size_t) i].place - 1] += note.movers[(size_t) i].level;
        for (int h = 0; h < places; ++h)
            power += sounding[(size_t) h] * sounding[(size_t) h];
        const auto scale = power > 1.0e-14f ? 1.0f / std::sqrt (power) : 0.0f;

        // (Without the frames' mean: the part they share says nothing about which one it is.)
        auto own = 1.0e-9f;
        for (int h = 0; h < places; ++h)
        {
            sounding[(size_t) h] = sounding[(size_t) h] * scale - note.mean[(size_t) h];
            own += sounding[(size_t) h] * sounding[(size_t) h];
        }

        std::array<float, Recall::maxMemories> score {};
        auto best = -1.0e9f;
        for (int m = 0; m < count; ++m)
        {
            auto dot = 0.0f;
            for (int h = 0; h < places; ++h)
                dot += sounding[(size_t) h] * note.shape[(size_t) m][(size_t) h];
            const auto likeness = scale > 0.0f ? dot / std::sqrt (own) : 0.0f; // (shape has length 1)
            const auto distance = (float) m - step;
            score[(size_t) m] = 1.1f * memory * likeness - 0.5f * (1.0f - 0.82f * memory) * distance * distance;
            best = juce::jmax (best, score[(size_t) m]);
        }

        auto total = 0.0f;
        auto& weights = note.frame.weights;
        weights.fill (0.0f);
        for (int m = 0; m < count; ++m)
            total += weights[(size_t) m] = std::exp (22.0f * (score[(size_t) m] - best));
        note.target.fill (0.0f);
        for (int m = 0; m < count; ++m)
        {
            weights[(size_t) m] /= total;
            if (weights[(size_t) m] > 1.0e-5f)
                for (int h = 0; h < maxPlaces; ++h)
                    note.target[(size_t) h + 1] += weights[(size_t) m] * memories.level[m][h];
        }
    }

    static bool takeSlot (Note& note, Mover& mover) noexcept
    {
        for (int s = 0; s < maxTravellers; ++s)
            if ((note.slots & (std::uint64_t (1) << s)) == 0)
            {
                note.slots |= std::uint64_t (1) << s;
                mover.slot = s;
                return true;
            }
        return false;
    }

    static void freeSlot (Note& note, Mover& mover) noexcept
    {
        if (mover.slot >= 0)
            note.slots &= ~(std::uint64_t (1) << mover.slot);
        mover.slot = -1;
    }

    // Sends a harmonic to a place. offset: where it is now, seen from there.
    bool send (Note& note, Mover& mover, int place, float offset, double seconds, Frame::Traveller::Begin begin) noexcept
    {
        if (mover.slot < 0 && ! takeSlot (note, mover))
            return false;
        mover.from = mover.place;
        mover.place = place;
        mover.start = mover.offset = offset;
        mover.step = 0;
        mover.steps = ticksFor (seconds);
        mover.state = State::travelling;
        mover.begin = begin;
        ++hops;
        return true;
    }

    Mover& add (Note& note, int voice, int place) noexcept
    {
        auto& mover = note.movers[(size_t) note.count++];
        mover = Mover();
        mover.place = mover.from = mover.born = place;
        mover.origin = voice;
        mover.own = note.target[(size_t) place];
        mover.walk = either();
        mover.strength = 0.35f + 0.65f * unit();
        mover.pan = either();
        mover.rest = 0.25f * unit();
        ++note.crowd[(size_t) place];
        return mover;
    }

    void remove (Note& note, int index) noexcept
    {
        auto& mover = note.movers[(size_t) index];
        freeSlot (note, mover);
        --note.crowd[(size_t) mover.place];
        mover = note.movers[(size_t) --note.count];
    }

    static float smooth (float x) noexcept { return x * x * (3.0f - 2.0f * x); }

    // A new note: its harmonics at home, thrown about (SCATTER), or arriving
    // from the notes already sounding (TRADE), each at its own pace.
    void start (Note& note, int voice, int count) noexcept
    {
        note.on = true;
        recall (note, true);
        countCrowd (note);
        const auto& s = note.in.settings;
        const auto arriving = s.trade * juce::jmin (1.0f, 4.0f * s.wander);
        using Begin = Frame::Traveller::Begin;

        for (int place = 1; place <= note.places; ++place)
        {
            auto& mover = add (note, voice, place);
            mover.level = mover.own;
            if (place < 2)
                continue;

            if (s.scatter > 0.0f)
            {
                const auto thrown = juce::jlimit (1.5f, (float) note.places, (float) place + either() * 14.0f * s.scatter) - (float) place;
                const auto seconds = (0.05 + 0.35 * (1.0 - (double) s.grip)) * (0.5 + unit());
                if (std::abs (thrown) > 0.05f)
                    send (note, mover, place, thrown, seconds, Begin::fromElsewhere);
                continue;
            }

            if (arriving <= 0.0f || unit() >= arriving)
                continue;

            // The closest harmonic of the notes that were here before.
            const auto here = (double) place * note.in.frequency;
            const Mover* nearest = nullptr;
            auto nearestOffset = 0.0;
            auto closest = 0.19; // octaves: a minor third at the most
            for (int v = 0; v < count; ++v)
            {
                const auto& other = (*notes)[(size_t) v];
                if (v == voice || ! other.on || other.age * tickSeconds() < 0.03)
                    continue;
                const auto around = (int) std::lround (here / other.in.frequency);
                for (int i = 0; i < other.count; ++i)
                {
                    const auto& theirs = other.movers[(size_t) i];
                    if (std::abs (theirs.place - around) > 2 || theirs.state != State::resting || theirs.place < 2)
                        continue;
                    const auto there = (double) theirs.place * other.in.frequency;
                    const auto distance = std::abs (std::log2 (there / here));
                    if (distance < closest)
                    {
                        closest = distance;
                        nearest = &theirs;
                        nearestOffset = there / note.in.frequency - (double) place;
                    }
                }
            }
            if (nearest != nullptr && closest > 0.002)
            {
                const auto& from = *nearest;
                mover.own = from.own;
                mover.born = from.born;
                mover.origin = from.origin;
                mover.pan = from.pan;
                send (note, mover, place, (float) nearestOffset, (0.06 + 1.6 * closest) * (0.7 + 0.6 * unit()), Begin::fromElsewhere);
            }
        }
    }

    // One tick of a note's hops. One that ended last tick is at rest in the wave now.
    static void travel (Note& note) noexcept
    {
        ++note.age;
        for (int i = 0; i < note.count; ++i)
        {
            auto& mover = note.movers[(size_t) i];
            if (mover.state == State::docking)
            {
                mover.state = State::resting;
                freeSlot (note, mover);
            }
            else if (mover.state == State::travelling)
            {
                mover.begin = Frame::Traveller::Begin::no;
                if (++mover.step >= mover.steps)
                {
                    mover.state = State::docking;
                    mover.offset = 0.0f;
                }
            }
        }

    }

    // Who leaves, who changes note, who is called back.
    void decide (Note& note, int voice, int count) noexcept
    {
        const auto dt = (float) tickSeconds();
        const auto& s = note.in.settings;
        using Begin = Frame::Traveller::Begin;
        countCrowd (note);
        recall (note, false);

        const auto hold = 9.0f * s.grip * s.grip;
        const auto push = 11.0f * std::pow (s.wander, 1.6f);
        const auto stay = 1.0f - s.wander;
        const auto callBack = dt * (0.2f + 9.0f * s.memory) * stay * stay * stay * stay;
        const auto forget = std::sqrt (dt) * 0.9f;
        // One harmonic keeps a shared place, one born there if there is any. (One only: after a trade
        // and back there can be two, and the gap one of them should fill would stay.)
        std::array<bool, maxPlaces + 1> bornHere {}, kept {};
        for (int i = 0; i < note.count; ++i)
            if (note.movers[(size_t) i].born == note.movers[(size_t) i].place && note.movers[(size_t) i].origin == voice)
                bornHere[(size_t) note.movers[(size_t) i].place] = true;

        for (int i = 0; i < note.count; ++i)
        {
            auto& mover = note.movers[(size_t) i];
            mover.walk = juce::jlimit (-1.3f, 1.3f, mover.walk * (1.0f - 0.5f * dt) + forget * either());

            if (mover.state != State::resting)
                continue;
            mover.rest -= dt;
            const auto place = mover.place;
            if (place < 2 || note.places < 2)
                continue;

            // The pitch rose: what is over the top of the band turns back.
            if (place > note.places)
            {
                if (mover.rest <= 0.0f)
                    send (note, mover, place - 1, 1.0f, 0.02, Begin::fromRest);
                continue;
            }

            const auto atHome = mover.born == place && mover.origin == voice;
            const auto keeps = ! kept[(size_t) place] && (atHome || ! bornHere[(size_t) place]);
            const auto extra = ! keeps && note.crowd[(size_t) place] > 1;
            if (keeps)
                kept[(size_t) place] = true;

            if (extra && unit() < callBack)
            {
                if (const auto gap = emptyPlace (note, place); gap > 0)
                {
                    const auto distance = std::abs (gap - place);
                    --note.crowd[(size_t) place];
                    if (send (note, mover, gap, (float) (place - gap), 0.03 + 0.025 * juce::jmin (10, distance), Begin::fromRest))
                        ++note.crowd[(size_t) gap];
                    else
                        ++note.crowd[(size_t) place];
                    continue;
                }
                if (note.count > note.places)
                {
                    // No room here: it goes back to a note that lacks one, or fades out.
                    // (That note makes its own again, below.)
                    leave (note, mover);
                    remove (note, i--);
                    continue;
                }
            }

            // Another note with (almost) the same harmonic.
            if (s.trade > 0.0f && place <= 16 && unit() < dt * 24.0f / (float) (place + 3) * s.trade)
                if (cross (note, mover, count, voice))
                {
                    remove (note, i--);
                    continue;
                }

            if (mover.rest > 0.0f)
                continue;
            const auto w = push * juce::jmin (1.0f, (float) place / 5.0f) * (1.6f * mover.strength * mover.walk + s.climb);
            if (std::abs (w) <= hold)
                continue;
            const auto next = place + (w > 0.0f ? 1 : -1);
            if (next < 2 || next > note.places)
            {
                mover.walk = -mover.walk; // (turned back at either end)
                mover.rest = 0.1f;
                continue;
            }

            // The time a push over the friction takes across one place (the
            // paper's formula), within what the ear takes for a step.
            const auto strength = std::abs (w);
            const auto seconds = hold > 1.0e-3f ? std::log ((strength + hold) / (strength - hold + 1.0e-6f)) / (6.0f * hold) : 1.0f / (3.0f * strength);
            const auto hop = juce::jlimit (0.013f, 0.11f, seconds);
            if (send (note, mover, next, (float) (place - next), (double) hop, Begin::fromRest))
            {
                --note.crowd[(size_t) place];
                ++note.crowd[(size_t) next];
                // The stay after it: this is what keeps a loose, hard pushed note in tune.
                mover.rest = juce::jmax (0.045f, hop * (5.0f + 9.0f * s.grip)) * (0.7f + 0.6f * unit());
            }
        }

        // Places nothing can come back to: a harmonic of its own again.
        if (note.count < note.places && unit() < callBack * 4.0f)
            for (int place = 1; place <= note.places; ++place)
                if (note.crowd[(size_t) place] == 0)
                {
                    add (note, voice, place);
                    break;
                }
    }

    static int emptyPlace (const Note& note, int around) noexcept
    {
        for (int d = 1; d < maxPlaces; ++d)
        {
            if (around - d >= 2 && note.crowd[(size_t) (around - d)] == 0)
                return around - d;
            if (around + d <= note.places && note.crowd[(size_t) (around + d)] == 0)
                return around + d;
        }
        return 0;
    }

    // What a harmonic leaves behind in the note it goes from.
    static void leave (Note& note, const Mover& mover) noexcept
    {
        const auto [l, r] = sides (note, mover);
        note.ghostL[(size_t) mover.place] += mover.heard * l;
        note.ghostR[(size_t) mover.place] += mover.heard * r;
    }

    bool cross (Note& note, const Mover& mover, int count, int voice) noexcept
    {
        std::array<std::pair<int, int>, maxNotes> bridges;
        auto found = 0;
        const auto here = (double) mover.place * note.in.frequency;
        for (int v = 0; v < count; ++v)
        {
            const auto& other = (*notes)[(size_t) v];
            if (v == voice || ! other.on || other.starting || ! other.in.held || other.count >= juce::jmin (maxMovers, note.count + 8))
                continue;
            const auto k = (int) std::lround (here / other.in.frequency);
            if (k >= 2 && k <= juce::jmin (16, other.places) && std::abs (1200.0 * std::log2 (here / (k * other.in.frequency))) < 17.0)
                bridges[(size_t) found++] = { v, k };
        }
        if (found == 0)
            return false;

        const auto [v, k] = bridges[(size_t) juce::jmin (found - 1, (int) (unit() * (float) found))];
        auto& other = (*notes)[(size_t) v];
        leave (note, mover);
        auto& arrived = other.movers[(size_t) other.count++];
        arrived = mover;
        arrived.place = arrived.from = k;
        arrived.born = juce::jmax (1, (int) std::lround ((double) mover.born * note.in.frequency / other.in.frequency));
        arrived.slot = -1;
        arrived.state = State::resting;
        arrived.level = arrived.heard = 0.0f; // it comes in as the other fades
        arrived.rest = 0.08f;
        ++other.crowd[(size_t) k];
        // It arrives at the pitch it had and settles from there.
        const auto offset = (float) (here / other.in.frequency - k);
        if (std::abs (offset) > 1.0e-4f)
            send (other, arrived, k, offset, 0.04, Frame::Traveller::Begin::fromElsewhere);
        ++crossings;
        return true;
    }

    static std::pair<float, float> sides (const Note& note, const Mover& mover) noexcept
    {
        const auto width = note.in.settings.width;
        if (width <= 0.0f)
            return { 1.0f, 1.0f };
        const auto pan = mover.pan * width * juce::jmin (1.0f, (float) (mover.place - 1) / 4.0f);
        // (1 + pan, 1 - pan to equal power, close enough and free of trigonometry)
        const auto trim = 1.0f / std::sqrt (1.0f + pan * pan);
        return { (1.0f - pan) * trim, (1.0f + pan) * trim };
    }

    // Loudness, and the note's frame for its voice.
    void write (Note& note, bool first) noexcept
    {
        auto& frame = note.frame;
        const auto& s = note.in.settings;
        const auto follow = first ? 1.0f : 1.0f - (float) std::exp (-45.0 * tickSeconds());
        ++frame.serial;
        frame.first = first;
        frame.length = juce::jmax (1, untilTick);
        frame.stereo = s.width > 0.0f;
        frame.follow = follow;
        frame.numTravellers = 0;
        std::fill (std::begin (frame.left), std::end (frame.left), 0.0f);
        std::fill (std::begin (frame.right), std::end (frame.right), 0.0f);
        countCrowd (note);

        auto wanted = 0.0f, given = 0.0f;
        std::array<float, maxPlaces + 1> together {};
        const auto learn = (float) tickSeconds() * (1.0f - s.carry);

        for (int i = 0; i < note.count; ++i)
        {
            auto& mover = note.movers[(size_t) i];
            const auto place = (size_t) mover.place;
            // (The first ticks still hear FRAME's routes arrive: what it carries is set by then.)
            if (note.age < 4 && mover.origin == (int) (&note - notes->data()) && mover.born == mover.place && mover.state == State::resting)
                mover.own = note.target[place];
            const auto carried = mover.own * std::sqrt (juce::jmin (1.0f, (float) mover.born / (float) mover.place));
            // (A crowd is heard as one: two at a place are 3 dB over what one would be, so the gaps and the
            // crowds together are a colour no frame has.)
            auto goal = (1.0f - s.carry) * note.target[place] / std::sqrt ((float) juce::jmax (1, note.crowd[place])) + s.carry * carried;
            if (mover.place > note.places)
                goal = 0.0f;
            mover.level += (goal - mover.level) * follow;
            mover.own += (mover.level - mover.own) * learn;
            together[place] += mover.level;
        }
        for (int place = 2; place <= note.places; ++place)
        {
            wanted += note.target[(size_t) place] * note.target[(size_t) place];
            given += together[(size_t) place] * together[(size_t) place];
        }

        // Harmonics sharing places or climbing leave a note thinner: some of it is made up.
        const auto aim = given > 1.0e-12f ? juce::jlimit (0.7f, 1.6f, std::sqrt (wanted / given)) : 1.0f;
        note.makeUp += (aim - note.makeUp) * (first ? 1.0f : juce::jmin (1.0f, 4.0f * (float) tickSeconds()));

        for (int i = 0; i < note.count; ++i)
        {
            auto& mover = note.movers[(size_t) i];
            const auto [l, r] = sides (note, mover);
            const auto level = mover.level * (mover.place > 1 ? note.makeUp : 1.0f);
            const auto before = mover.heard;
            const auto place = mover.place - 1;

            if (mover.state == State::resting)
            {
                mover.heard = level;
                mover.offset = 0.0f;
                frame.left[place] += level * l;
                frame.right[place] += level * r;
                continue;
            }

            auto& t = frame.travellers[(size_t) frame.numTravellers++];
            t.slot = mover.slot;
            t.place = mover.place;
            t.from = mover.from;
            t.begin = mover.begin;
            t.left = mover.begin != Frame::Traveller::Begin::no && ! first ? 0.0f : before * l;
            t.right = mover.begin != Frame::Traveller::Begin::no && ! first ? 0.0f : before * r;

            if (mover.state == State::docking)
            {
                // The wave takes over, in the same phase.
                mover.heard = level;
                frame.left[place] += level * l;
                frame.right[place] += level * r;
                t.offset = t.offsetEnd = t.leftEnd = t.rightEnd = 0.0f;
                t.align = 1.0f;
                continue;
            }

            const auto from = (float) mover.step / (float) mover.steps, to = (float) (mover.step + 1) / (float) mover.steps;
            t.offset = mover.start * (1.0f - smooth (from));
            t.offsetEnd = mover.offset = mover.start * (1.0f - smooth (to));
            const auto left = mover.steps - mover.step;
            t.align = left * 2 <= mover.steps + 1 ? 1.0f / (float) left : 0.0f;
            // SLIDE: how much of the way is heard.
            const auto away = smooth (juce::jlimit (0.0f, 1.0f, 2.5f * juce::jmin (to, 1.0f - to)));
            mover.heard = level * (1.0f - (1.0f - s.slide) * away);
            if (first)
            {
                t.left = mover.heard * l;
                t.right = mover.heard * r;
            }
            t.leftEnd = mover.heard * l;
            t.rightEnd = mover.heard * r;
        }

        for (int place = 1; place <= maxPlaces; ++place)
        {
            auto& gl = note.ghostL[(size_t) place];
            auto& gr = note.ghostR[(size_t) place];
            gl *= 1.0f - follow;
            gr *= 1.0f - follow;
            frame.left[place - 1] += gl;
            frame.right[place - 1] += gr;
        }
    }

    double sampleRate = 48000.0;
    int tickLength = 128, untilTick = 0;
    std::uint32_t random = 1;
    bool anyOn = false;
    int crossings = 0, hops = 0;
    std::unique_ptr<std::array<Note, maxNotes>> notes;
};

// One oscillator of one voice: its frame as a cycle to read, and the
// harmonics on a hop as sines beside it. Made by prepare; allocates nothing
// after that.
class Wave
{
public:
    static std::unique_ptr<Wave> create()
    {
        Recall::fftSetup();
        return std::unique_ptr<Wave> (new Wave); // not zeroed: idle voices never touch it
    }

    // The rows a lane reads: from the last one to the new one.
    enum Side { left, right, middle };
    const float* const* rowsFor (Side side) const noexcept { return pointers[side]; }

    // Takes in a new frame. harmonics: how many fit under Nyquist for the
    // highest lane. fresh: this wave has played nothing of the note yet.
    void take (const Frame& frame, const Recall::Memories& memories, int harmonics, bool needsMiddle, bool fresh) noexcept
    {
        fresh = fresh || frame.first;
        audible = juce::jlimit (1, Recall::maxHarmonics, harmonics);
        const auto count = (juce::jmax (audible, maxPlaces) + 3) & ~3;

        // The place's phase is the remembered frame's.
        alignas (16) float re[Recall::maxHarmonics], im[Recall::maxHarmonics];
        std::fill (re, re + count, 0.0f);
        std::fill (im, im + count, 0.0f);
        for (int m = 0; m < memories.count; ++m)
            if (const auto weight = frame.weights[(size_t) m]; weight > 1.0e-5f)
            {
                const auto w = Recall::Four::all (weight);
                for (int h = 0; h < count; h += 4)
                {
                    (Recall::Four::load (re + h) + w * Recall::Four::load (memories.re[m] + h)).store (re + h);
                    (Recall::Four::load (im + h) + w * Recall::Four::load (memories.im[m] + h)).store (im + h);
                }
            }

        // Above the travelling ones, the memory's own levels.
        const auto tiny = Recall::Four::all (1.0e-20f), follow = Recall::Four::all (fresh ? 1.0f : frame.follow);
        if (fresh)
            std::fill (upper, upper + Recall::maxHarmonics, 0.0f);
        auto moved = ! sameWave (frame, memories, count, fresh);
        for (int h = 0; h < count; h += 4)
        {
            const auto a = Recall::Four::load (re + h), b = Recall::Four::load (im + h);
            const auto size = (a * a + b * b + tiny).root();
            (a / size).store (re + h);
            (b / size).store (im + h);
            const auto l = Recall::Four::load (upper + h), change = (size - l) * follow;
            moved = moved || (change * change).sum() > 1.0e-12f;
            (l + change).store (upper + h);
        }
        for (int h = count; h < Recall::maxHarmonics; ++h)
            upper[h] = 0.0f; // (the pitch falls: they come back in from nothing)

        // Nothing moved since the last frame (WANDER at 0 under a held note):
        // the wave drawn then goes on. (One more is drawn first, so both ends are it.)
        if (moved)
            stillFrames = 0;
        if (++stillFrames > 2 && needsMiddle == hadMiddle)
        {
            for (const auto side : { left, right, middle })
                pointers[side][0] = pointers[side][1] = rows[side][newest];
            numTravellers = 0;
            lanesSet = 0;
            return;
        }

        newest ^= 1;
        draw (rows[left][newest], frame.left, re, im);
        if (frame.stereo)
            draw (rows[right][newest], frame.right, re, im);
        else
            std::copy (rows[left][newest], rows[left][newest] + Recall::rowSize, rows[right][newest]);
        if (needsMiddle)
            for (int i = 0; i < Recall::rowSize; ++i)
                rows[middle][newest][i] = 0.5f * (rows[left][newest][i] + rows[right][newest][i]);

        if (fresh)
            for (const auto side : { left, right, middle })
                if (side != middle || needsMiddle)
                    std::copy (rows[side][newest], rows[side][newest] + Recall::rowSize, rows[side][newest ^ 1]);
        if (needsMiddle && ! hadMiddle)
            std::copy (rows[middle][newest], rows[middle][newest] + Recall::rowSize, rows[middle][newest ^ 1]);
        hadMiddle = needsMiddle;

        for (const auto side : { left, right, middle })
        {
            pointers[side][0] = rows[side][newest ^ 1];
            pointers[side][1] = rows[side][newest];
        }

        // The hops: their phases are kept by slot between frames.
        std::uint64_t known = 0;
        for (int i = 0; i < numTravellers && ! fresh; ++i)
        {
            known |= std::uint64_t (1) << slots[i];
            for (int lane = 0; lane < maxLanes; ++lane)
                kept[slots[i]][lane] = phase[lane][i];
        }
        numTravellers = 0;
        const auto step = 1.0f / (float) frame.length;
        for (int k = 0; k < frame.numTravellers; ++k)
        {
            const auto& t = frame.travellers[(size_t) k];
            if (t.place > audible)
                continue;
            const auto i = numTravellers++;
            slots[i] = t.slot;
            multiple[i] = (float) t.place;
            offset[i] = t.offset;
            offsetStep[i] = (t.offsetEnd - t.offset) * step;
            gainL[i] = 2.0f * t.left;
            gainR[i] = 2.0f * t.right;
            gainStepL[i] = 2.0f * (t.leftEnd - t.left) * step;
            gainStepR[i] = 2.0f * (t.rightEnd - t.right) * step;
            align[i] = t.align * step;
            home[i] = turns (re[t.place - 1], im[t.place - 1]);
            begins[i] = t.begin;
            fromMultiple[i] = (float) (t.from - t.place);
            fromTurn[i] = t.begin == Frame::Traveller::Begin::fromRest ? turns (re[t.from - 1], im[t.from - 1]) : home[i];
            // (One that was over the top of the band until now starts at its place's phase.)
            const auto isKnown = (known & (std::uint64_t (1) << t.slot)) != 0;
            for (int lane = 0; lane < maxLanes; ++lane)
                phase[lane][i] = isKnown ? kept[t.slot][lane] : home[i];
        }
        for (int i = numTravellers; i < ((numTravellers + 3) & ~3); ++i)
        {
            multiple[i] = offset[i] = offsetStep[i] = gainL[i] = gainR[i] = gainStepL[i] = gainStepR[i] = align[i] = home[i] = 0.0f;
            begins[i] = Frame::Traveller::Begin::no;
            slots[i] = maxTravellers; // (a spare row)
            for (int lane = 0; lane < maxLanes; ++lane)
                phase[lane][i] = correction[lane][i] = 0.0f; // (silent, but not a number would be heard at any gain)
        }
        lanesSet = 0;
    }

    int getNumTravellers() const noexcept { return numTravellers; }

    // The travelling harmonics at a place in the cycle (0..1, as the row is
    // read there, warps included) for one lane. cycles: how far the lane's
    // cycle moves on in this sample.
    std::pair<float, float> travel (int lane, float position, float cycles) noexcept
    {
        using Recall::Four;
        auto* turn = phase[lane];

        if ((lanesSet & (1u << lane)) == 0)
        {
            // This lane's first sample of the frame.
            lanesSet |= 1u << lane;
            for (int i = 0; i < numTravellers; ++i)
            {
                if (begins[i] == Frame::Traveller::Begin::fromRest)
                    turn[i] = fromMultiple[i] * position + fromTurn[i]; // exactly the harmonic it was in the wave
                else if (begins[i] == Frame::Traveller::Begin::fromElsewhere)
                    turn[i] = home[i];
                // What is left to the place's own phase, the short way round.
                const auto error = turn[i] - home[i];
                const auto wrapped = error - std::floor (error + 0.5f);
                turn[i] = home[i] + wrapped;
                correction[lane][i] = -wrapped * align[i];
            }
        }

        auto sumL = Four::all (0.0f), sumR = Four::all (0.0f);
        const auto at = Four::all (position), moved = Four::all (cycles);
        for (int i = 0; i < numTravellers; i += 4)
        {
            const auto p = Four::load (turn + i);
            const auto value = cosine (Four::load (multiple + i) * at + p);
            sumL = sumL + value * Four::load (gainL + i);
            sumR = sumR + value * Four::load (gainR + i);
            (p + Four::load (offset + i) * moved + Four::load (correction[lane] + i)).store (turn + i);
        }
        return { sumL.sum(), sumR.sum() };
    }

    // After every lane has had its sample.
    void step() noexcept
    {
        using Recall::Four;
        for (int i = 0; i < numTravellers; i += 4)
        {
            (Four::load (offset + i) + Four::load (offsetStep + i)).store (offset + i);
            (Four::load (gainL + i) + Four::load (gainStepL + i)).store (gainL + i);
            (Four::load (gainR + i) + Four::load (gainStepR + i)).store (gainR + i);
        }
    }

    const float* newestRow() const noexcept { return rows[left][newest]; }

    // Tests: what a fresh wave may find in its memory, at its worst.
    void spoil() noexcept
    {
        const auto bad = std::numeric_limits<float>::quiet_NaN();
        const auto fill = [bad] (float* values, size_t bytes) { std::fill (values, values + bytes / sizeof (float), bad); };
        fill (&rows[0][0][0], sizeof (rows));
        fill (&phase[0][0], sizeof (phase));
        fill (&correction[0][0], sizeof (correction));
        fill (&kept[0][0], sizeof (kept));
        for (auto* values : { multiple, offset, offsetStep, gainL, gainR, gainStepL, gainStepR, align, home, fromMultiple, fromTurn })
            fill (values, sizeof (multiple));
        fill (upper, sizeof (upper));
        fill (drawnLeft, sizeof (drawnLeft));
        fill (drawnRight, sizeof (drawnRight));
        drawnWeights.fill (bad);
    }

private:
    Wave() {} // (take() with a first frame fills what is read)

    static float turns (float re, float im) noexcept { return std::atan2 (im, re) * (1.0f / juce::MathConstants<float>::twoPi); }

    // cos (2 pi x), to about 4e-6.
    static Recall::Four cosine (Recall::Four x) noexcept
    {
       #if ILANA_RECALL_SSE
        const auto r = _mm_sub_ps (x.v, _mm_cvtepi32_ps (_mm_cvtps_epi32 (x.v)));
        const auto t = _mm_sub_ps (_mm_set1_ps (0.25f), _mm_andnot_ps (_mm_set1_ps (-0.0f), r)); // cos (2 pi r) = sin (2 pi t)
        const auto q = _mm_mul_ps (t, t);
        auto y = _mm_add_ps (_mm_set1_ps (-76.70586f), _mm_mul_ps (q, _mm_set1_ps (42.05869f)));
        y = _mm_add_ps (_mm_set1_ps (81.60525f), _mm_mul_ps (q, y));
        y = _mm_add_ps (_mm_set1_ps (-41.341702f), _mm_mul_ps (q, y));
        y = _mm_add_ps (_mm_set1_ps (6.2831853f), _mm_mul_ps (q, y));
        return { _mm_mul_ps (t, y) };
       #else
        for (auto& value : x.v)
            value = std::cos (juce::MathConstants<float>::twoPi * (value - std::floor (value)));
        return x;
       #endif
    }

    // Whether a frame asks for the wave the last one did.
    bool sameWave (const Frame& frame, const Recall::Memories& memories, int count, bool fresh) noexcept
    {
        auto same = ! fresh && frame.numTravellers == 0 && numTravellers == 0 && drawnFrom == memories.id && drawnCount == count && drawnAudible == audible;
        for (size_t m = 0; m < drawnWeights.size(); ++m)
            same = same && std::abs (frame.weights[m] - drawnWeights[m]) < 1.0e-6f;
        for (int h = 0; h < maxPlaces; ++h)
            same = same && std::abs (frame.left[h] - drawnLeft[h]) < 1.0e-6f && std::abs (frame.right[h] - drawnRight[h]) < 1.0e-6f;
        if (! same)
        {
            drawnFrom = memories.id;
            drawnCount = count;
            drawnAudible = audible;
            drawnWeights = frame.weights;
            std::copy (frame.left, frame.left + maxPlaces, drawnLeft);
            std::copy (frame.right, frame.right + maxPlaces, drawnRight);
        }
        return same;
    }

    void draw (float* row, const float* levels, const float* re, const float* im) const noexcept
    {
        constexpr auto size = Wavetable::frameSize;
        alignas (16) float spectrum[size], work[size], time[size];
        spectrum[0] = spectrum[1] = 0.0f;
        for (int h = 0; h < audible; ++h)
        {
            const auto level = h < maxPlaces ? levels[h] : upper[h];
            spectrum[h * 2 + 2] = level * re[h];
            spectrum[h * 2 + 3] = level * im[h];
        }
        if (audible * 2 + 2 < size)
            std::fill (spectrum + audible * 2 + 2, spectrum + size, 0.0f);
        pffft_transform_ordered (const_cast<PFFFT_Setup*> (Recall::fftSetup()), spectrum, time, work, PFFFT_BACKWARD);
        std::copy (time, time + size, row + 1);
        row[0] = time[size - 1];
        row[size + 1] = time[0];
        row[size + 2] = time[1];
    }

    static constexpr int padded = maxTravellers + 4;
    alignas (16) float rows[3][2][(Recall::rowSize + 3) & ~3];
    alignas (16) float upper[Recall::maxHarmonics];
    alignas (16) float phase[maxLanes][padded], correction[maxLanes][padded];
    alignas (16) float multiple[padded], offset[padded], offsetStep[padded], gainL[padded], gainR[padded], gainStepL[padded], gainStepR[padded], align[padded], home[padded];
    float fromMultiple[padded], fromTurn[padded];
    float kept[maxTravellers + 1][maxLanes];
    int slots[padded];
    Frame::Traveller::Begin begins[padded];
    const float* pointers[3][2] {};
    int audible = 1, newest = 0, numTravellers = 0;
    std::uint32_t lanesSet = 0;
    bool hadMiddle = false;

    // What the newest row was drawn from.
    std::uint32_t drawnFrom = 0; // (Memories::id)
    int drawnCount = 0, drawnAudible = 0, stillFrames = 0;
    std::array<float, Recall::maxMemories> drawnWeights;
    float drawnLeft[maxPlaces], drawnRight[maxPlaces];
};
} // namespace Nomad
