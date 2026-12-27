#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

#include "AppFixture.h"
#include "CommandTable.h"
#include "TrackColours.h"
#include "engine/AdaptiveNoiseReduction.h"
#include "engine/Repair.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

/*
    Renders the app, headless, into the screenshots and animation frames the
    marketing material is made from: the whole window as the user sees it,
    with demo audio this file synthesises (a podcast's host and guest, a
    music bed, a whoosh), so nothing in the pictures belongs to anyone.

    Hidden ([.marketing]): it runs only when asked for by name, and needs
    SOUNDSPLICE_MARKETING, an existing folder to write into. Each still goes
    in raw/ as drawn, in framed/ on the brand's backdrop with its headline,
    and in clean/ on the backdrop alone; the hero also makes social/og-card.png,
    and captions.txt has every headline. Each animation's frames go in
    frames/<name>/, numbered, for tools/marketing/encode.py to turn into a
    GIF and an MP4 (and it halves the stills for the web).

        set SOUNDSPLICE_MARKETING=C:\temp\marketing
        soundsplice_app_tests "[.marketing]"
        python tools/marketing/encode.py C:\temp\marketing

    A headless MainComponent never starts its timer and has no audio device,
    so the scenes do both: T::uiTick each frame, and the engine's callback
    run by hand on a device that is never opened.
*/

namespace
{
    constexpr double kRate = 48000.0;
    constexpr double kPi   = 3.14159265358979323846;

    // ---------------------------------------------------------------------
    // Demo audio
    // ---------------------------------------------------------------------

    struct Rng
    {
        std::uint32_t state;
        explicit Rng(std::uint32_t seed) : state(seed * 2654435761u + 1u) {}
        float next() // 0..1
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return (float) (state & 0xffffff) / (float) 0x1000000;
        }
        float range(float lo, float hi) { return lo + (hi - lo) * next(); }
        float bipolar() { return next() * 2.0f - 1.0f; }
    };

    /** A two-pole resonator: a formant, or a band of noise. */
    struct Resonator
    {
        double a1 = 0, a2 = 0, gain = 0, y1 = 0, y2 = 0;
        void set(double hz, double bandwidth)
        {
            const double r = std::exp(-kPi * bandwidth / kRate);
            a1             = -2.0 * r * std::cos(2.0 * kPi * hz / kRate);
            a2             = r * r;
            gain           = (1.0 - r * r) * 0.5;
        }
        float operator()(float x)
        {
            const double y = gain * x - a1 * y1 - a2 * y2;
            y2             = y1;
            y1             = y;
            return (float) y;
        }
    };

    struct OnePole
    {
        double a = 0, y = 0;
        void   set(double hz) { a = std::exp(-2.0 * kPi * hz / kRate); }
        float  low(float x) { return (float) (y = (1.0 - a) * x + a * y); }
        float  high(float x) { return x - low(x); }
    };

    using Mono   = std::vector<float>;
    struct Stereo
    {
        Mono l, r;
    };

    void normalise(Mono& m, float peak)
    {
        float most = 0.0f;
        for (float v : m)
            most = std::max(most, std::abs(v));
        if (most > 0.0f)
            for (float& v : m)
                v *= peak / most;
    }

    void normalise(Stereo& s, float peak)
    {
        float most = 0.0f;
        for (size_t i = 0; i < s.l.size(); ++i)
            most = std::max({ most, std::abs(s.l[i]), std::abs(s.r[i]) });
        if (most > 0.0f)
            for (size_t i = 0; i < s.l.size(); ++i)
            {
                s.l[i] *= peak / most;
                s.r[i] *= peak / most;
            }
    }

    /** Speech, near enough to look and sound like it: phrases of syllables,
        each a vowel's formants over a falling pitch, with fricatives and
        pauses between. @p pitch is the speaker's own. */
    Mono makeSpeech(double seconds, double pitch, std::uint32_t seed, double startPause = 0.25)
    {
        struct Vowel
        {
            float f1, f2, f3;
        };
        static const Vowel vowels[] = { { 730, 1090, 2440 }, { 530, 1840, 2480 }, { 270, 2290, 3010 },
                                        { 570, 840, 2410 },  { 300, 870, 2240 },  { 660, 1720, 2410 },
                                        { 490, 1350, 1690 } };
        constexpr double kRise = 0.40, kFall = 0.16; // of the period: the glottis opening, then snapping shut

        Rng        rng(seed);
        const auto total = (size_t) (seconds * kRate);
        Mono       out(total, 0.0f);

        Resonator f1, f2, f3, f4, hiss;
        f4.set(3600.0, 260.0);
        double    phase = 0.0, flowBefore = 0.0;
        Vowel     now   = vowels[0];

        double t = startPause;
        while (t < seconds - 1.0)
        {
            const int syllables = 5 + (int) (rng.next() * 9.0f);
            for (int s = 0; s < syllables && t < seconds - 0.6; ++s)
            {
                const double length = rng.range(0.13f, 0.27f);
                const Vowel  target = vowels[(int) (rng.next() * 6.99f)];
                const float  loud   = rng.range(0.55f, 1.0f);
                // The phrase's pitch falls as it goes, with a stress here and there.
                const double accent = rng.next() < 0.25f ? 1.18 : 1.0;
                const double fall   = 1.12 - 0.22 * (double) s / (double) syllables;

                // A consonant before some syllables: a burst of hiss.
                if (rng.next() < 0.45f)
                {
                    const double fric = rng.range(0.04f, 0.09f);
                    hiss.set(rng.range(3500.0f, 6500.0f), 2500.0);
                    const float amp = rng.range(0.06f, 0.16f);
                    for (auto i = (size_t) (t * kRate); i < (size_t) ((t + fric) * kRate) && i < total; ++i)
                    {
                        const double u   = ((double) i / kRate - t) / fric;
                        const double env = std::sin(kPi * u);
                        out[i] += amp * (float) env * hiss(rng.bipolar() * 6.0f);
                    }
                    t += fric * 0.7;
                }

                const auto from = (size_t) (t * kRate);
                const auto to   = std::min(total, (size_t) ((t + length) * kRate));
                for (auto i = from; i < to; ++i)
                {
                    const double u = (double) (i - from) / (double) (to - from);
                    // Glide to the vowel over the first 40 ms.
                    const double glide = std::min(1.0, (double) (i - from) / (0.04 * kRate));
                    const Vowel  v { (float) (now.f1 + (target.f1 - now.f1) * glide),
                                    (float) (now.f2 + (target.f2 - now.f2) * glide),
                                    (float) (now.f3 + (target.f3 - now.f3) * glide) };
                    if ((i & 31) == 0)
                    {
                        f1.set(v.f1, 90);
                        f2.set(v.f2, 110);
                        f3.set(v.f3, 140);
                    }

                    const double hz = pitch * fall * (accent > 1.0 ? 1.0 + (accent - 1.0) * std::sin(kPi * u) : 1.0)
                                    * (1.0 + 0.01 * std::sin(2.0 * kPi * 5.5 * (double) i / kRate));
                    phase += hz / kRate;
                    phase -= std::floor(phase);
                    // The airflow through the glottis (Rosenberg's pulse), and
                    // its slope, which is what the mouth hears: the sudden
                    // close is what gives a voice its upper harmonics.
                    const double flow = phase < kRise          ? 0.5 - 0.5 * std::cos(kPi * phase / kRise)
                                      : phase < kRise + kFall ? std::cos(0.5 * kPi * (phase - kRise) / kFall)
                                                              : 0.0;
                    const float src = (float) ((flow - flowBefore) * (kRate / hz) * 0.15);
                    flowBefore      = flow;

                    const double attack  = std::min(1.0, u / 0.12);
                    const double release = std::min(1.0, (1.0 - u) / 0.3);
                    const float  env     = (float) (loud * attack * release);
                    out[i] += env * (3.0f * f1(src) + 2.0f * f2(src) + 1.2f * f3(src) + 0.6f * f4(src));
                }
                now = target;
                t += length;

                // A gap between words now and then.
                if (rng.next() < 0.35f)
                    t += rng.range(0.03f, 0.09f);
            }
            t += rng.range(0.35f, 0.85f); // a breath between phrases
        }

        OnePole dc;
        dc.set(70.0);
        for (auto& v : out)
            v = dc.high(v);
        normalise(out, 0.85f);
        return out;
    }

    /** What a cheap room adds to a voice: hiss, mains hum and a few clicks. */
    void dirty(Mono& m, std::uint32_t seed)
    {

        Rng     rng(seed);
        OnePole tilt;
        tilt.set(2500.0);
        for (size_t i = 0; i < m.size(); ++i)
        {
            const double t   = (double) i / kRate;
            const float  hum = 0.0025f * (float) std::sin(2.0 * kPi * 60.0 * t) + 0.0018f * (float) std::sin(2.0 * kPi * 180.0 * t)
                            + 0.0010f * (float) std::sin(2.0 * kPi * 300.0 * t);
            m[i] += hum + 0.018f * tilt.low(rng.bipolar() * 1.6f) + 0.004f * rng.bipolar();
        }
        // Clicks: a sample or two thrown far off.
        for (double at : { 3.21, 7.85, 12.4, 16.02, 21.7 })
        {
            const auto i = (size_t) (at * kRate);
            if (i + 2 < m.size())
            {
                m[i] += 0.75f;
                m[i + 1] -= 0.55f;
                m[i + 2] += 0.2f;
            }
        }
    }

    /** A music bed: drums, bass, a pad and a plucked arpeggio, at 120 bpm in
        A minor (Am F C G). */
    Stereo makeMusic(double seconds, std::uint32_t seed, bool drums = true)
    {
        Rng          rng(seed);
        const auto   total = (size_t) (seconds * kRate);
        Stereo       out { Mono(total, 0.0f), Mono(total, 0.0f) };
        const double beat  = 0.5; // seconds, at 120 bpm

        auto add = [&](size_t i, float v, float pan) // pan -1..1
        {
            if (i >= total)
                return;
            out.l[i] += v * (float) std::sqrt(0.5 * (1.0 - pan));
            out.r[i] += v * (float) std::sqrt(0.5 * (1.0 + pan));
        };

        // The chords, a bar each: roots and triads, in Hz.
        const double roots[4][4] = { { 110.00, 220.00, 261.63, 329.63 },   // Am
                                     { 87.31, 174.61, 220.00, 261.63 },    // F
                                     { 130.81, 196.00, 261.63, 329.63 },   // C
                                     { 98.00, 196.00, 246.94, 293.66 } };  // G

        const int bars = (int) std::ceil(seconds / (4.0 * beat));
        for (int bar = 0; bar < bars; ++bar)
        {
            const auto&  chord = roots[bar % 4];
            const double barAt = bar * 4.0 * beat;

            if (drums)
            {
                for (int b = 0; b < 4; ++b)
                {
                    const double at = barAt + b * beat;
                    // Kick on 1 and 3, and a push before 3 every other bar.
                    std::vector<double> kicks;
                    if (b == 0 || b == 2)
                        kicks.push_back(at);
                    if (b == 1 && bar % 2 == 1)
                        kicks.push_back(at + beat * 0.75);
                    for (double k : kicks)
                    {
                        double ph = 0.0;
                        for (size_t i = 0; i < (size_t) (0.45 * kRate); ++i)
                        {
                            const double u = (double) i / kRate;
                            ph += (45.0 + 90.0 * std::exp(-u * 30.0)) / kRate;
                            add((size_t) (k * kRate) + i, 0.9f * (float) (std::sin(2.0 * kPi * ph) * std::exp(-u * 7.0)), 0.0f);
                        }
                    }
                    // Snare on 2 and 4.
                    if (b == 1 || b == 3)
                    {
                        Resonator body;
                        body.set(1800.0, 2200.0);
                        for (size_t i = 0; i < (size_t) (0.25 * kRate); ++i)
                        {
                            const double u = (double) i / kRate;
                            const float  v = (float) (body(rng.bipolar() * 5.0f) * std::exp(-u * 16.0)
                                                     + 0.35 * std::sin(2.0 * kPi * 190.0 * u) * std::exp(-u * 30.0));
                            add((size_t) (at * kRate) + i, 0.55f * v, 0.05f);
                        }
                    }
                    // Hats on the eighths.
                    for (int e = 0; e < 2; ++e)
                    {
                        OnePole hp;
                        hp.set(7000.0);
                        const double h = at + e * beat * 0.5;
                        for (size_t i = 0; i < (size_t) (0.06 * kRate); ++i)
                        {
                            const double u = (double) i / kRate;
                            add((size_t) (h * kRate) + i, (e == 1 ? 0.16f : 0.1f) * (float) (hp.high(rng.bipolar()) * std::exp(-u * 70.0)), 0.35f);
                        }
                    }
                }
            }

            // Bass: the root in eighths, with an octave on the off-beat.
            {
                OnePole lp;
                lp.set(420.0);
                double ph = 0.0;
                for (int e = 0; e < 8; ++e)
                {
                    const double at = barAt + e * beat * 0.5;
                    const double hz = chord[0] * ((e % 4 == 3) ? 2.0 : 1.0);
                    for (size_t i = 0; i < (size_t) (beat * 0.5 * kRate); ++i)
                    {
                        const double u = (double) i / kRate;
                        ph += hz / kRate;
                        ph -= std::floor(ph);
                        const float saw = (float) (2.0 * ph - 1.0);
                        add((size_t) (at * kRate) + i, 0.34f * lp.low(saw) * (float) std::exp(-u * 3.0), 0.0f);
                    }
                }
            }

            // The pad: the triad, detuned saws, slow in and out, wide.
            {
                OnePole lpl, lpr;
                lpl.set(1100.0);
                lpr.set(1100.0);
                double ph[6] {};
                const auto n = (size_t) (4.0 * beat * kRate);
                for (size_t i = 0; i < n; ++i)
                {
                    const double u   = (double) i / (double) n;
                    const double env = std::min(1.0, u / 0.15) * std::min(1.0, (1.0 - u) / 0.1);
                    float        l = 0, r = 0;
                    for (int v = 0; v < 3; ++v)
                    {
                        for (int d = 0; d < 2; ++d)
                        {
                            auto& p = ph[v * 2 + d];
                            p += chord[1 + v] * (d == 0 ? 0.997 : 1.003) / kRate;
                            p -= std::floor(p);
                            (d == 0 ? l : r) += (float) (2.0 * p - 1.0);
                        }
                    }
                    const auto at = (size_t) (barAt * kRate) + i;
                    if (at < total)
                    {
                        out.l[at] += 0.05f * (float) env * lpl.low(l);
                        out.r[at] += 0.05f * (float) env * lpr.low(r);
                    }
                }
            }

            // A plucked arpeggio in sixteenths, up and down the chord.
            for (int s = 0; s < 16; ++s)
            {
                static const int order[] = { 1, 2, 3, 2 };
                const double     hz      = chord[order[s % 4]] * 2.0;
                const double     at      = barAt + s * beat * 0.25;
                const auto       period  = (size_t) (kRate / hz);
                std::vector<float> line(period);
                for (auto& v : line)
                    v = rng.bipolar();
                size_t k = 0;
                for (size_t i = 0; i < (size_t) (0.35 * kRate); ++i)
                {
                    const size_t next = (k + 1) % period;
                    const float  v    = line[k];
                    line[k]           = 0.5f * (line[k] + line[next]) * 0.996f;
                    k                 = next;
                    add((size_t) (at * kRate) + i, 0.11f * v, (s % 2 == 0) ? -0.4f : 0.4f);
                }
            }
        }

        // Glue: a gentle saturation, then to -1 dBFS.
        for (size_t i = 0; i < total; ++i)
        {
            out.l[i] = std::tanh(out.l[i] * 1.2f);
            out.r[i] = std::tanh(out.r[i] * 1.2f);
        }
        normalise(out, 0.89f);
        return out;
    }

    /** A whoosh: noise through a sweeping band, swelling and falling away. */
    Stereo makeWhoosh(double seconds, std::uint32_t seed)
    {
        Rng        rng(seed);
        const auto total = (size_t) (seconds * kRate);
        Stereo     out { Mono(total), Mono(total) };
        Resonator  bl, br;
        for (size_t i = 0; i < total; ++i)
        {
            const double u = (double) i / (double) total;
            if ((i & 15) == 0)
            {
                const double hz = 300.0 + 5000.0 * std::pow(std::sin(kPi * u), 2.0);
                bl.set(hz, 900.0);
                br.set(hz * 1.05, 900.0);
            }
            const double env = std::pow(std::sin(kPi * std::pow(u, 0.7)), 2.0);
            out.l[i]         = (float) env * bl(rng.bipolar() * 4.0f);
            out.r[i]         = (float) env * br(rng.bipolar() * 4.0f);
        }
        normalise(out, 0.7f);
        return out;
    }

    juce::File writeWav(const juce::File& file, const std::vector<const Mono*>& channels)
    {
        const int n = (int) channels.front()->size();
        juce::AudioBuffer<float> buffer((int) channels.size(), n);
        for (int c = 0; c < (int) channels.size(); ++c)
            std::copy(channels[(size_t) c]->begin(), channels[(size_t) c]->end(), buffer.getWritePointer(c));

        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions {}
                                                      .withSampleRate(kRate)
                                                      .withNumChannels((int) channels.size())
                                                      .withBitsPerSample(24));
        REQUIRE(writer != nullptr);
        writer->writeFromAudioSampleBuffer(buffer, 0, n);
        return file;
    }

    juce::File writeWav(const juce::File& file, const Mono& m) { return writeWav(file, std::vector<const Mono*> { &m }); }
    juce::File writeWav(const juce::File& file, const Stereo& s) { return writeWav(file, std::vector<const Mono*> { &s.l, &s.r }); }


    // ---------------------------------------------------------------------
    // Capture
    // ---------------------------------------------------------------------

    void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

    void writePng(const juce::Image& image, const juce::File& file)
    {
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        juce::FileOutputStream out(file);
        REQUIRE(out.openedOk());
        REQUIRE(juce::PNGImageFormat().writeImageToStream(image, out));
    }

    /** The scenes' material, written once for all of them to share. */
    struct Material
    {
        juce::File folder, music, musicOutro, musicBed, host1, host2, guest1, guest2, swoosh, interview, remote, introVo, adRead;
        Mono       interviewRaw; // as written, for the repair scenes to clean

        explicit Material(const juce::File& where) : folder(where)
        {
            folder.deleteRecursively();
            folder.createDirectory();
            music      = writeWav(folder.getChildFile("Theme Music.wav"), makeMusic(16.0, 1));
            musicOutro = writeWav(folder.getChildFile("Theme Outro.wav"), makeMusic(12.0, 2));
            musicBed   = writeWav(folder.getChildFile("Music Bed.wav"), makeMusic(27.0, 3, false));
            host1      = writeWav(folder.getChildFile("Host - Dana.wav"), makeSpeech(12.0, 118.0, 11));
            host2      = writeWav(folder.getChildFile("Host - Dana 2.wav"), makeSpeech(10.0, 118.0, 12));
            guest1     = writeWav(folder.getChildFile("Guest - Marisa.wav"), makeSpeech(14.0, 205.0, 21));
            guest2     = writeWav(folder.getChildFile("Guest - Marisa 2.wav"), makeSpeech(10.0, 205.0, 22));
            swoosh     = writeWav(folder.getChildFile("Whoosh.wav"), makeWhoosh(2.2, 31));
            introVo    = writeWav(folder.getChildFile("Intro VO.wav"), makeSpeech(10.0, 118.0, 13));
            adRead     = writeWav(folder.getChildFile("Ad Read.wav"), makeSpeech(15.0, 205.0, 23));

            // The guest leans away from the microphone for five seconds.
            auto quiet = makeSpeech(26.0, 205.0, 61);
            for (size_t i = 0; i < quiet.size(); ++i)
            {
                const double t    = (double) i / kRate;
                const double into = juce::jlimit(0.0, 1.0, std::min(t - 9.4, 14.6 - t) / 0.08);
                quiet[i] *= (float) (1.0 - 0.78 * into);
            }
            remote = writeWav(folder.getChildFile("Interview - Marisa.wav"), quiet);

            interviewRaw = makeSpeech(26.0, 190.0, 41);
            dirty(interviewRaw, 42);
            interview = writeWav(folder.getChildFile("Interview (raw).wav"), interviewRaw);
        }

        ~Material() { folder.deleteRecursively(); }
    };

    /** A sound card that is never opened: the scenes run the engine's
        callback themselves, a frame's worth at a time. */
    struct FakeDevice final : juce::AudioIODevice
    {
        FakeDevice() : juce::AudioIODevice("Fake", "Fake") {}
        juce::StringArray getOutputChannelNames() override { return { "L", "R" }; }
        juce::StringArray getInputChannelNames() override { return {}; }
        juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
        juce::Array<int> getAvailableBufferSizes() override { return { 512 }; }
        int getDefaultBufferSize() override { return 512; }
        juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
        void close() override {}
        bool isOpen() override { return true; }
        void start(juce::AudioIODeviceCallback*) override {}
        void stop() override {}
        bool isPlaying() override { return true; }
        juce::String getLastError() override { return {}; }
        int getCurrentBufferSizeSamples() override { return 512; }
        double getCurrentSampleRate() override { return kRate; }
        int getCurrentBitDepth() override { return 24; }
        juce::BigInteger getActiveOutputChannels() const override { return 3; }
        juce::BigInteger getActiveInputChannels() const override { return 0; }
        int getOutputLatencyInSamples() override { return 0; }
        int getInputLatencyInSamples() override { return 0; }
    };

    /** The app's own look, as Main.cpp sets it before the window opens. */
    struct AppLook
    {
        AppLookAndFeel look;
        AppLook() { juce::LookAndFeel::setDefaultLookAndFeel(&look); }
        ~AppLook() { juce::LookAndFeel::setDefaultLookAndFeel(nullptr); }
    };

    constexpr int kFps = 30;

    /** One run of the app, at the size the pictures are taken at. */
    struct Studio
    {
        juce::ScopedJuceInitialiser_GUI gui;
        AppLook                         look;
        AppFixture                      fixture;
        FakeDevice                      device;
        MainComponent&                  app;

        Studio() : app(*fixture)
        {
            app.setVisible(true);
            app.setSize(1600, 1000);
            T::applyTheme(app);
            T::engine(app).audioDeviceAboutToStart(&device);
            quietly(300);
        }

        ~Studio() { T::engine(app).audioDeviceStopped(); }

        /** @p seconds of the engine's output, as the device would ask for it. */
        void runAudio(double seconds)
        {
            auto&                    engine = T::engine(app);
            juce::AudioBuffer<float> out(2, 512);
            for (int left = (int) std::lround(seconds * kRate); left > 0; left -= 512)
                engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, std::min(512, left), {});
        }

        /** One frame's worth of time: the audio, then the screen catching up. */
        void tick()
        {
            runAudio(1.0 / kFps);
            pump(1000 / kFps);
            T::uiTick(app);
        }

        /** Lets the app settle - background scans, repaints - and takes the
            last status message off the screen. */
        void quietly(int ms)
        {
            for (int waited = 0; waited < ms; waited += 1000 / kFps)
            {
                pump(1000 / kFps);
                T::uiTick(app);
            }
            T::hideStatus(app);
        }

        void playFor(double seconds)
        {
            for (int i = 0; i < (int) std::lround(seconds * kFps); ++i)
                tick();
        }

        /** The whole window, as a 2x display would draw it. */
        juce::Image shot(juce::Rectangle<int> area = {}, float scale = 2.0f)
        {
            T::hideStatus(app);
            return app.createComponentSnapshot(area.isEmpty() ? app.getLocalBounds() : area, true, scale);
        }

        /** Where @p c is, in the window. */
        juce::Rectangle<int> boundsOf(juce::Component& c) { return app.getLocalArea(&c, c.getLocalBounds()); }

        void selectInEditor(double from, double to)
        {
            T::editor(app).selectRange({ from, to });
            pump(60);
        }
    };

    /** An animation's frames, numbered, for encode.py. */
    struct Recorder
    {
        juce::File           folder;
        juce::Rectangle<int> area;
        int                  next = 0;

        Recorder(const juce::File& out, const juce::String& name, juce::Rectangle<int> crop = {}, int gifWidth = 1200)
            : folder(out.getChildFile("frames").getChildFile(name)), area(crop)
        {
            folder.deleteRecursively();
            folder.createDirectory();
            folder.getChildFile("fps.txt").replaceWithText(juce::String(kFps));
            folder.getChildFile("gif-width.txt").replaceWithText(juce::String(gifWidth));
        }

        juce::File fileFor(int index) const { return folder.getChildFile(juce::String(index).paddedLeft('0', 4) + ".png"); }

        void frame(Studio& studio)
        {
            const auto started = juce::Time::getMillisecondCounterHiRes();
            const auto image   = studio.shot(area);
            const auto drawn   = juce::Time::getMillisecondCounterHiRes();
            writePng(image, fileFor(next++));
            if (next % 30 == 1)
                std::printf("%s frame %d: drawn in %.0f ms, written in %.0f ms\n", folder.getFileName().toRawUTF8(), next,
                            drawn - started, juce::Time::getMillisecondCounterHiRes() - drawn);
        }

        /** The last frame again, @p seconds' worth. */
        void hold(double seconds)
        {
            const auto last = fileFor(next - 1);
            for (int i = 0; i < (int) std::lround(seconds * kFps); ++i)
                REQUIRE(last.copyFileTo(fileFor(next++)));
        }
    };

    // ---------------------------------------------------------------------
    // Framing: a still on the brand's backdrop, with a headline
    // ---------------------------------------------------------------------

    const juce::Colour kInk { 0xff0c0b1c }, kInkHigh { 0xff1d1846 }, kCyan { 0xff10c6e6 }, kBlue { 0xff2a5cff },
        kLavender { 0xffb5abfc };

    juce::Font brandFont(float px, bool bold)
    {
        const auto name  = theme::uiTypefaceName();
        const auto style = bold ? juce::Font::bold : juce::Font::plain;
        return juce::Font(name.isNotEmpty() ? juce::FontOptions(name, px, style) : juce::FontOptions(px, style));
    }

    juce::Image logo()
    {
        const auto file = juce::File(__FILE__).getParentDirectory().getParentDirectory().getParentDirectory()
                              .getChildFile("resources/branding/SoundSplice-logo-512.png");
        return juce::ImageFileFormat::loadFrom(file);
    }

    void paintBackdrop(juce::Graphics& g, juce::Rectangle<float> area)
    {
        g.setGradientFill(juce::ColourGradient(kInkHigh, area.getX(), area.getY(), kInk, area.getRight(), area.getBottom(), false));
        g.fillRect(area);

        const auto glow = [&](juce::Point<float> centre, float radius, juce::Colour colour)
        {
            g.setGradientFill(juce::ColourGradient(colour, centre.x, centre.y, colour.withAlpha(0.0f), centre.x + radius, centre.y, true));
            g.fillEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f);
        };
        const float w = area.getWidth(), h = area.getHeight();
        glow({ area.getX() + w * 0.10f, area.getY() - h * 0.08f }, w * 0.55f, kCyan.withAlpha(0.30f));
        glow({ area.getRight() - w * 0.04f, area.getBottom() - h * 0.05f }, w * 0.60f, kLavender.withAlpha(0.22f));
        glow({ area.getCentreX(), area.getBottom() + h * 0.15f }, w * 0.45f, kBlue.withAlpha(0.22f));
    }

    /** @p window, its corners rounded, lifted off the backdrop by a shadow. */
    void paintWindow(juce::Graphics& g, const juce::Image& window, juce::Rectangle<float> where, float radius)
    {
        juce::Path outline;
        outline.addRoundedRectangle(where, radius);
        juce::DropShadow(juce::Colours::black.withAlpha(0.7f), (int) (where.getWidth() * 0.035f),
                         { 0, (int) (where.getHeight() * 0.02f) })
            .drawForPath(g, outline);
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(outline);
            g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
            g.drawImage(window, where, juce::RectanglePlacement::stretchToFit);
        }
        g.setColour(juce::Colours::white.withAlpha(0.16f));
        g.strokePath(outline, juce::PathStrokeType(2.0f));
    }

    void paintBrand(juce::Graphics& g, juce::Point<float> at, float height)
    {
        const auto mark = logo();
        if (mark.isValid())
            g.drawImage(mark, { at.x, at.y, height, height }, juce::RectanglePlacement::centred);
        g.setColour(juce::Colours::white);
        g.setFont(brandFont(height * 0.62f, true));
        g.drawText("SoundSplice", juce::Rectangle<float>(at.x + height * 1.25f, at.y, height * 8.0f, height),
                   juce::Justification::centredLeft);
    }

    /** The still on the backdrop, the window drawn 1:1 under the brand, a
        headline and a line of explanation: 3840 x 2560. */
    juce::Image framed(const juce::Image& window, const juce::String& headline, const juce::String& subline)
    {
        juce::Image    canvas(juce::Image::ARGB, 3840, 2560, true);
        juce::Graphics g(canvas);
        const auto     area = canvas.getBounds().toFloat();
        paintBackdrop(g, area);
        paintBrand(g, { 320.0f, 64.0f }, 76.0f);

        g.setColour(juce::Colours::white);
        g.setFont(brandFont(104.0f, true));
        g.drawText(headline, juce::Rectangle<float>(0.0f, 168.0f, area.getWidth(), 130.0f), juce::Justification::centred);
        g.setColour(juce::Colours::white.withAlpha(0.72f));
        g.setFont(brandFont(50.0f, false));
        g.drawText(subline, juce::Rectangle<float>(0.0f, 304.0f, area.getWidth(), 70.0f), juce::Justification::centred);

        paintWindow(g, window, { 320.0f, 460.0f, (float) window.getWidth(), (float) window.getHeight() }, 22.0f);
        return canvas;
    }

    /** The still alone on the backdrop, for pages that set their own words:
        3840 x 2400. */
    juce::Image clean(const juce::Image& window)
    {
        juce::Image    canvas(juce::Image::ARGB, 3840, 2400, true);
        juce::Graphics g(canvas);
        paintBackdrop(g, canvas.getBounds().toFloat());
        paintWindow(g, window, { 320.0f, 200.0f, (float) window.getWidth(), (float) window.getHeight() }, 22.0f);
        return canvas;
    }

    /** A link preview (Open Graph, X, LinkedIn) at 2x: 2400 x 1260, the
        words on the left and the window running off the right edge. */
    juce::Image socialCard(const juce::Image& window, const juce::String& headline, const juce::String& subline)
    {
        juce::Image    canvas(juce::Image::ARGB, 2400, 1260, true);
        juce::Graphics g(canvas);
        const auto     area = canvas.getBounds().toFloat();
        paintBackdrop(g, area);
        paintBrand(g, { 120.0f, 130.0f }, 84.0f);

        g.setColour(juce::Colours::white);
        g.setFont(brandFont(96.0f, true));
        g.drawFittedText(headline, juce::Rectangle<int>(120, 300, 880, 340), juce::Justification::topLeft, 3, 1.0f);
        g.setColour(juce::Colours::white.withAlpha(0.72f));
        g.setFont(brandFont(44.0f, false));
        g.drawFittedText(subline, juce::Rectangle<int>(120, 640, 840, 200), juce::Justification::topLeft, 3, 1.0f);

        const float scale = 0.5f;
        paintWindow(g, window, { 1080.0f, 170.0f, window.getWidth() * scale, window.getHeight() * scale }, 18.0f);
        return canvas;
    }

    /** A still in every form: as drawn, framed with words, clean, and the
        words written down for whoever lays out the page. */
    void still(const juce::File& out, const juce::String& name, const juce::Image& window,
               const juce::String& headline, const juce::String& subline)
    {
        writePng(window, out.getChildFile("raw").getChildFile(name + ".png"));
        writePng(framed(window, headline, subline), out.getChildFile("framed").getChildFile(name + ".png"));
        writePng(clean(window), out.getChildFile("clean").getChildFile(name + ".png"));
        out.getChildFile("captions.txt").appendText(name + "\n  " + headline + "\n  " + subline + "\n\n");
    }

    juce::TextEditor* findTextEditor(juce::Component& in)
    {
        for (auto* child : in.getChildren())
        {
            if (auto* editor = dynamic_cast<juce::TextEditor*>(child))
                return editor;
            if (auto* deeper = findTextEditor(*child))
                return deeper;
        }
        return nullptr;
    }

    // ---------------------------------------------------------------------
    // The projects the scenes show
    // ---------------------------------------------------------------------

    /** Saves the session as the episode's project, so the title bar names it
        and says its changes are saved. */
    void saveEpisode(Studio& s)
    {
        const auto project = s.fixture.folder.getChildFile("Building in Public").getChildFile("Episode 12.splice");
        project.getParentDirectory().createDirectory();
        REQUIRE(T::saveProjectTo(s.app, project));
    }

    /** A podcast episode on the Multitrack timeline: music in and out under
        a host and a guest, a whoosh at each turn, room tone under it all. */
    void buildEpisode(Studio& s, const Material& media)
    {
        auto& app = s.app;
        T::setFilesRoot(app, media.folder);

        const auto at = [&](const juce::File& file, double seconds, int track) { T::importAt(app, file, seconds * 2.0, track); };
        at(media.music, 0.0, 0); // onto the empty track a new project starts with
        at(media.musicOutro, 43.0, 0);
        at(media.host1, 7.0, -1);
        const int host = T::selectedTrack(app);
        at(media.host2, 33.6, host);
        at(media.guest1, 19.4, -1);
        const int guest = T::selectedTrack(app);
        at(media.guest2, 44.5, guest);
        at(media.swoosh, 5.6, -1);
        const int sfx = T::selectedTrack(app);
        at(media.swoosh, 41.6, sfx);
        at(media.musicBed, 15.0, -1);
        const int bed = T::selectedTrack(app);

        T::editSong(app, "Tracks, fades and effects", [&](model::Song& song)
        {
            struct Look
            {
                int          index;
                const char*  name;
                juce::uint32 colour;
                float        gainDb;
            };
            const Look looks[] = { { 0, "Theme Music", kTrackColours[1].argb, -4.0f },
                                   { host, "Host - Dana", kTrackColours[2].argb, 0.0f },
                                   { guest, "Guest - Marisa", kTrackColours[7].argb, 0.0f },
                                   { sfx, "SFX", kTrackColours[4].argb, -6.0f },
                                   { bed, "Music Bed", kTrackColours[6].argb, -12.0f } };
            for (const auto& look : looks)
            {
                auto& track  = song.tracks[(size_t) look.index];
                track.name   = look.name;
                track.colour = look.colour;
                track.gainDb = look.gainDb;
            }

            // The music fades in and out, and dips under the host.
            auto& music = song.tracks[0].clips;
            for (auto& clip : music)
            {
                clip.fades.inSeconds  = clip.startBeats > 0.0 ? 2.0 : 0.6;
                clip.fades.outSeconds = 3.0;
                clip.fades.inShape    = engine::FadeShape::SCurve;
                clip.fades.outShape   = engine::FadeShape::SCurve;
            }
            auto& intro = music.front();
            intro.envelope.addPoint(0.0, 1.0f);
            intro.envelope.addPoint(6.2, 1.0f);
            intro.envelope.addPoint(7.2, 0.32f);
            intro.envelope.addPoint(16.0, 0.32f);
            for (auto& clip : song.tracks[(size_t) bed].clips)
            {
                clip.fades.inSeconds  = 3.0;
                clip.fades.outSeconds = 3.0;
            }

            // The host's voice chain.
            auto eq                     = model::makeEffectSlot(model::EffectKind::ParametricEq);
            eq.enabled                  = true;
            eq.parametricEq.enabled     = true;
            eq.parametricEq.band1Type   = 5; // low cut
            eq.parametricEq.band1Hz     = 80.0f;
            eq.parametricEq.band2Type   = 2; // low shelf
            eq.parametricEq.band2Hz     = 180.0f;
            eq.parametricEq.band2GainDb = -2.0f;
            eq.parametricEq.band3GainDb = -3.0f; // the boxy middle
            eq.parametricEq.band3Hz     = 350.0f;
            eq.parametricEq.band4Hz     = 3200.0f; // presence
            eq.parametricEq.band4GainDb = 3.5f;
            eq.parametricEq.band6GainDb = 2.0f; // air
            auto comp    = model::makeEffectSlot(model::EffectKind::Compressor);
            comp.enabled = true;
            auto deEss    = model::makeEffectSlot(model::EffectKind::DeEsser);
            deEss.enabled = true;
            song.tracks[(size_t) host].effectChain = { eq, comp, deEss };
            song.tracks[(size_t) guest].effectChain = { eq, comp };
        });

        T::selectTrack(app, host);
        T::run(app, commands::showClipEnvelopes);
        T::run(app, commands::fitProject);

        saveEpisode(s);
        s.quietly(800);
    }
}

TEST_CASE("Marketing shots", "[.marketing]")
{
    const juce::File out(juce::SystemStats::getEnvironmentVariable("SOUNDSPLICE_MARKETING", {}));
    REQUIRE(out.isDirectory());

    const juce::ScopedJuceInitialiser_GUI gui;
    const Material media(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("soundsplice-marketing-media"));

    SECTION("Multitrack")
    {
        out.getChildFile("captions.txt").deleteFile(); // the first section: Catch runs the case again for each

        Studio s;
        buildEpisode(s, media);
        auto& app = s.app;

        // Play from the top, through the intro, to where the host comes in
        // over the music.
        T::play(app);
        s.playFor(11.5);
        const auto hero = s.shot();
        still(out, "01-multitrack", hero, "Edit, arrange and mix in one focused editor",
              "Multitrack with clip fades, volume curves, effects on every track and live loudness metering");
        writePng(socialCard(hero, "The audio editor for podcasts, voice and music",
                            "Record, edit, repair and mix - free and open source, on Windows, macOS and Linux."),
                 out.getChildFile("social").getChildFile("og-card.png"));

        Recorder playback(out, "multitrack-playback", {}, 1280);
        for (int i = 0; i < 6 * kFps; ++i)
        {
            s.tick();
            playback.frame(s);
        }
        T::play(app); // pause

        // The command palette: every command, a few letters away.
        T::run(app, commands::commandPalette);
        s.quietly(200);
        auto* search = findTextEditor(T::palette(app));
        REQUIRE(search != nullptr);
        // The search and its first few answers: the rest of the list is
        // empty once it has narrowed to one.
        const auto palette = s.boundsOf(T::palette(app));
        Recorder   typing(out, "command-palette",
                          juce::Rectangle<int>(palette.getX() - 120, 0, palette.getWidth() + 240, palette.getY() + 230)
                              .getIntersection(app.getLocalBounds()),
                          900);
        typing.frame(s);
        typing.hold(0.5);
        const juce::String word = "noise red";
        for (int i = 1; i <= word.length(); ++i)
        {
            search->setText(word.substring(0, i), true);
            pump(40);
            typing.frame(s);
            typing.hold(0.18);
            if (word.substring(0, i) == "noise")
                still(out, "06-command-palette", s.shot(), "Every command, a few keystrokes away",
                      "The command palette, your own shortcuts, macros and Lua scripting");
        }
        typing.hold(1.6);
    }

    SECTION("Waveform")
    {
        // A take where the guest leaned away: select the quiet stretch and
        // normalize it, then save the file back where it came from.
        {
            Studio s;
            auto&  app = s.app;
            T::workspace(app, layouts::Workspace::AudioEditing);
            T::open(app, media.introVo);
            T::open(app, media.adRead);
            T::open(app, media.remote);
            s.quietly(1200);

            Recorder lift(out, "select-and-normalize", s.boundsOf(T::editor(app)), 1100);
            lift.frame(s);
            lift.hold(0.7);
            const double from = 9.35, to = 14.65;
            const int    steps = 22;
            for (int i = 1; i <= steps; ++i)
            {
                const double eased = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * i / steps);
                s.selectInEditor(from, from + (to - from) * eased);
                lift.frame(s);
            }
            lift.hold(0.8);
            T::normalize(app, juce::Decibels::decibelsToGain(-1.5f));
            s.quietly(500);
            lift.frame(s);
            lift.hold(2.0);

            T::save(app);
            saveEpisode(s);
            s.selectInEditor(15.2, 19.6);
            T::analyse(app);
            s.quietly(1500);
            still(out, "02-waveform-editor", s.shot(), "Sample-accurate editing that keeps up",
                  "An edit writes only the samples it changed, so long recordings edit instantly and undo is free");
        }

        // Noise reduction swept across a noisy take: hiss and hum gone from
        // the waveform and the spectrogram both. (Before anything below
        // saves over the file.)
        // What the repairs make of it, as the app's own would: clicks out
        // (Click Removal at its middle sensitivity, 2 ms), the hum notched
        // and the hiss taken down.
        auto cleaned = media.interviewRaw;
        engine::repair::removeClicks(cleaned, 0, (int) cleaned.size(), 8.0, (int) std::lround(0.002 * kRate));
        engine::repair::removeHum(cleaned, kRate, 60.0, 6, 30.0);
        cleaned = engine::noisereduction::reduceNoiseAdaptive(cleaned, kRate, 30.0f, -40.0f);
        const auto putCleaned = [&](double from)
        {
            const auto first = (size_t) std::lround(from * kRate);
            return [&cleaned, first](std::vector<std::vector<float>>& channels, double)
            {
                for (auto& channel : channels)
                    for (size_t i = 0; i < channel.size() && first + i < cleaned.size(); ++i)
                        channel[i] = cleaned[first + i];
            };
        };
        {
            Studio s;
            auto&  app = s.app;
            T::workspace(app, layouts::Workspace::AudioEditing);
            T::open(app, media.interview);
            T::run(app, commands::spectrogramSplit);
            s.quietly(2500);

            Recorder sweep(out, "noise-reduction", s.boundsOf(T::editor(app)), 1100);
            sweep.frame(s);
            sweep.hold(0.8);
            const double length = T::editor(app).lengthSeconds();
            const int    chunks = 24;
            for (int c = 0; c < chunks; ++c)
            {
                const double from = length * c / chunks, to = length * (c + 1) / chunks;
                s.selectInEditor(from, to);
                T::editSelection(app, "Noise reduction", putCleaned(from));
                s.selectInEditor(0.0, 0.0);
                s.quietly(400);
                sweep.frame(s);
            }
            sweep.hold(1.8);
        }

        // The same take: what Diagnostics finds in it, a box on its
        // spectrogram, and the whole of it cleaned and saved.
        {
            Studio s;
            auto&  app = s.app;
            T::workspace(app, layouts::Workspace::AudioEditing);
            T::open(app, media.introVo);
            T::open(app, media.adRead);
            T::open(app, media.interview);
            saveEpisode(s);
            s.quietly(1200);

            T::run(app, commands::diagnostics);
            T::finishJob(app);
            s.quietly(600);
            if (! T::diagnostics(app).rows().empty())
                T::selectDiagnostic(app, T::diagnostics(app).rows().front());
            s.quietly(600);
            still(out, "04-diagnostics", s.shot(), "Find the clicks and clipping - and fix them",
                  "Diagnostics lists every click, clip, silence and DC offset; every repair previews before it's applied");

            T::run(app, commands::spectrogramView);
            s.selectInEditor(0.0, 0.0);
            s.quietly(2500);
            {
                auto&      pane = T::editor(app);
                const auto area = pane.spectrogramArea().toFloat();
                const auto x    = [&](double seconds) { return area.getX() + area.getWidth() * (float) (seconds / pane.lengthSeconds()); };
                const juce::Point<float> from(x(9.7), area.getY() + area.getHeight() * 0.30f),
                                         to(x(13.3), area.getY() + area.getHeight() * 0.70f);
                const auto source = juce::Desktop::getInstance().getMainMouseSource();
                const auto now    = juce::Time::getCurrentTime();
                const auto event  = [&](juce::Point<float> p)
                {
                    return juce::MouseEvent(source, p, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pane, &pane, now, from, now, 1, false);
                };
                static_cast<juce::Component&>(pane).mouseDown(event(from));
                static_cast<juce::Component&>(pane).mouseDrag(event(to));
                static_cast<juce::Component&>(pane).mouseUp(event(to));
                s.quietly(300);
            }
            still(out, "03-spectral-editing", s.shot(), "See your sound, and edit it there",
                  "Spectral selections by box, lasso or harmonic brush; delete, heal or EQ just what you select");

            T::run(app, commands::spectrogramSplit);
            s.selectInEditor(0.0, T::editor(app).lengthSeconds());
            T::editSelection(app, "Noise reduction", putCleaned(0.0));
            s.selectInEditor(0.0, 0.0);
            T::save(app);
            saveEpisode(s);
            T::run(app, commands::diagnostics); // and it finds nothing now
            T::finishJob(app);
            s.quietly(2500);
            still(out, "05-noise-reduction", s.shot(), "Clean up a noisy recording in seconds",
                  "Noise reduction from a print or adaptive, hum and click removal, declipping, dereverb and AI speech enhancement");
        }
    }
}
