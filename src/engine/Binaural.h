#pragma once

#include <array>
#include <cmath>
#include <complex>
#include <utility>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/SpeakerLayout.h"

namespace soundsplice::engine
{
/**
    A mix wider than stereo, heard on headphones as it would be from
    speakers round the listener: each speaker a virtual one where it stands,
    reaching each ear as a head would let it.

    The head is Brown and Duda's spherical one ("A Structural Model for
    Binaural Sound Synthesis", 1998) rather than a measured HRTF, so it needs
    no data: each ear hears a speaker late by the time sound takes round a
    sphere the size of a head (up to about 0.66 ms, the far ear), and through
    the head's shadow - a first-order filter that lifts the treble at the
    near ear (+6 dB) and takes it away at the far one (to -20 dB, with the
    bright spot straight behind a sphere has). A sound from behind loses a
    little more treble too, as the outer ear shades it, which is what tells
    behind from in front.

    Height, which a sphere has no cue for, comes from their pinna: the
    sound, and five echoes of it off the outer ear a few tens of
    microseconds later, each later the lower the sound comes from. Their
    notches move up the spectrum as a sound rises, as a real ear's do. The
    treble the echoes add on average is taken back off, so the mix isn't
    brighter for them.

    Ambisonics is decoded first onto virtual speakers all round - eight on
    the horizon, four above, four below, one overhead and one underneath -
    with max-rE weights for its order, then heard the same way.
*/
namespace binaural
{
    inline constexpr float kHeadRadius   = 0.0875f; // metres
    inline constexpr float kSpeedOfSound = 343.0f;  // metres a second

    /** The cosine of the angle between a sound from @p azimuth degrees (0
        ahead, negative to the left) and @p elevation degrees up, and the ear
        on @p side (-1 the left, +1 the right): 1 when it faces that ear. */
    inline float cosToEar(float azimuth, float elevation, int side) noexcept
    {
        return (float) side * std::cos(juce::degreesToRadians(elevation)) * std::sin(juce::degreesToRadians(azimuth));
    }

    /** How long a sound takes to reach an ear it meets at an angle whose
        cosine is @p cosTheta, in seconds: Brown and Duda's sphere, with the
        ear it faces reached first, at 0. */
    inline float delaySeconds(float cosTheta) noexcept
    {
        const float theta = std::acos(juce::jlimit(-1.0f, 1.0f, cosTheta));
        const float a     = kHeadRadius / kSpeedOfSound;
        return theta < juce::MathConstants<float>::halfPi ? a * (1.0f - std::cos(theta))
                                                          : a * (1.0f + theta - juce::MathConstants<float>::halfPi);
    }

    /** The head shadow's treble gain at that ear: 2 facing it, 0.1 at 150
        degrees from it, a little more straight behind (Brown and Duda's
        alpha, with their 0.1 and 150 degrees). */
    inline float shadowAlpha(float cosTheta) noexcept
    {
        constexpr float alphaMin = 0.1f;
        const float     theta    = std::acos(juce::jlimit(-1.0f, 1.0f, cosTheta));
        const float     thetaMin = juce::degreesToRadians(150.0f);
        return (1.0f + 0.5f * alphaMin) + (1.0f - 0.5f * alphaMin) * std::cos(theta / thetaMin * juce::MathConstants<float>::pi);
    }

    /** A first-order shelf: (alpha s + beta) / (s + beta) by the bilinear
        transform - unity at DC, @p alpha at the top, turning over around
        @p beta radians a second. */
    struct Shelf
    {
        float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f;

        static Shelf of(float alpha, float beta, double sampleRate) noexcept
        {
            const float k = 2.0f * (float) sampleRate;
            Shelf       shelf;
            shelf.b0 = (alpha * k + beta) / (k + beta);
            shelf.b1 = (beta - alpha * k) / (k + beta);
            shelf.a1 = (beta - k) / (k + beta);
            return shelf;
        }
    };

    /** The head's shelf: Brown and Duda's beta, 2c / a (about 1.25 kHz). */
    inline Shelf headShadow(float cosTheta, double sampleRate) noexcept
    {
        return Shelf::of(shadowAlpha(cosTheta), 2.0f * kSpeedOfSound / kHeadRadius, sampleRate);
    }

    /** The outer ear's shade on a sound from behind: up to 6 dB less above
        about 3 kHz straight behind, none ahead or to the side; @p treble
        more (or less) above it from anywhere. */
    inline Shelf rearShade(float azimuth, float elevation, double sampleRate, float treble = 1.0f) noexcept
    {
        const float behind = juce::jmax(0.0f, -std::cos(juce::degreesToRadians(azimuth)) * std::cos(juce::degreesToRadians(elevation)));
        return Shelf::of((1.0f - 0.5f * behind) * treble, juce::MathConstants<float>::twoPi * 3000.0f, sampleRate);
    }

    /** One of the pinna's echoes: how much of the sound it is, and its delay,
        A cos(theta / 2) sin(D (90 - phi)) + B samples at 44.1 kHz (Brown and
        Duda's Table I, D the value they fitted most of their listeners). */
    struct PinnaEcho
    {
        float reflection, amplitude, offset, scale;
    };

    inline constexpr std::array<PinnaEcho, 5> kPinnaEchoes { { { 0.5f, 1.0f, 2.0f, 1.0f },
                                                               { -1.0f, 5.0f, 4.0f, 0.5f },
                                                               { 0.5f, 5.0f, 7.0f, 0.5f },
                                                               { -0.25f, 5.0f, 11.0f, 0.5f },
                                                               { 0.25f, 5.0f, 13.0f, 0.5f } } };

    inline constexpr double kPinnaRate = 44100.0; // the rate the echoes' delays are counted at

    /** A sound from @p azimuth and @p elevation (ours: 0 ahead, negative to
        the left, up positive) in the pinna model's interaural-polar terms:
        theta, how far round towards the right ear (-90 to 90), and phi, its
        elevation round the line through the ears (0 ahead, 90 overhead). The
        model is for the front half; a sound from behind is given its mirror
        image in front, phi 180 less, and the rear shade tells them apart. */
    inline std::pair<float, float> pinnaAngles(float azimuth, float elevation) noexcept
    {
        const float a = juce::degreesToRadians(azimuth), e = juce::degreesToRadians(elevation);
        const float x = std::cos(e) * std::cos(a), y = std::cos(e) * std::sin(a), z = std::sin(e);
        const float theta = juce::radiansToDegrees(std::asin(juce::jlimit(-1.0f, 1.0f, y)));
        float       phi   = juce::radiansToDegrees(std::atan2(z, x));
        if (phi > 90.0f)
            phi = 180.0f - phi;
        else if (phi < -90.0f)
            phi = -180.0f - phi;
        return { theta, phi };
    }

    /** Each echo's delay in seconds for a sound from @p azimuth and
        @p elevation: shorter the higher it comes from, the shortest
        overhead. The same at either ear. */
    inline std::array<float, 5> pinnaDelays(float azimuth, float elevation) noexcept
    {
        const auto [theta, phi] = pinnaAngles(azimuth, elevation);
        std::array<float, 5> delays {};
        for (size_t n = 0; n < kPinnaEchoes.size(); ++n)
        {
            const auto& echo = kPinnaEchoes[n];
            const float samples = echo.amplitude * std::cos(juce::degreesToRadians(theta) * 0.5f)
                                    * std::sin(juce::degreesToRadians(echo.scale * (90.0f - phi)))
                                + echo.offset;
            delays[n] = samples / (float) kPinnaRate;
        }
        return delays;
    }

    /** The longest an echo is ever late, in seconds. */
    inline float longestPinnaDelay() noexcept
    {
        float longest = 0.0f;
        for (const auto& echo : kPinnaEchoes)
            longest = juce::jmax(longest, (echo.amplitude + echo.offset) / (float) kPinnaRate);
        return longest;
    }

    /** How loud the pinna makes a sound from @p azimuth and @p elevation at
        @p frequency: the sound and its echoes added up. 1 at DC, where the
        echoes cancel out. */
    inline float pinnaGain(float azimuth, float elevation, float frequency) noexcept
    {
        const auto           delays = pinnaDelays(azimuth, elevation);
        std::complex<double> sum { 1.0, 0.0 };
        for (size_t n = 0; n < kPinnaEchoes.size(); ++n)
            sum += (double) kPinnaEchoes[n].reflection
                 * std::polar(1.0, -juce::MathConstants<double>::twoPi * (double) frequency * (double) delays[n]);
        return (float) std::abs(sum);
    }

    /** The treble the echoes add on average, the sound's power and theirs,
        taken back off: 1 over the square root of 1 and their squares. */
    inline float pinnaTreble() noexcept
    {
        float power = 1.0f;
        for (const auto& echo : kPinnaEchoes)
            power += echo.reflection * echo.reflection;
        return 1.0f / std::sqrt(power);
    }

    /** Where the virtual speakers an ambisonic mix is decoded onto stand. */
    struct Direction
    {
        float azimuth   = 0.0f;
        float elevation = 0.0f;
    };

    inline const std::vector<Direction>& ambisonicSpeakers()
    {
        static const std::vector<Direction> directions = []
        {
            std::vector<Direction> all;
            for (int i = 0; i < 8; ++i)
                all.push_back({ -180.0f + 45.0f * (float) i, 0.0f });
            for (const float elevation : { 45.0f, -45.0f })
                for (const float azimuth : { -135.0f, -45.0f, 45.0f, 135.0f })
                    all.push_back({ azimuth, elevation });
            all.push_back({ 0.0f, 90.0f });
            all.push_back({ 0.0f, -90.0f });
            return all;
        }();
        return directions;
    }

    /** The decode of @p order's ambisonics onto ambisonicSpeakers: for each,
        its gain from each ACN channel. Each sampling the sound field where
        it stands, with max-rE weights for the order (fewer of the side lobes
        a plain sampling decode has), and all of them turned down together
        so a sound from anywhere comes out, on average, as loud as it went
        in. Message thread: it allocates. */
    inline std::vector<std::array<float, speakers::kMaxMixChannels>> ambisonicDecode(int order)
    {
        order = juce::jlimit(1, speakers::kMaxAmbisonicOrder, order);

        // max-rE: each order weighted by the Legendre polynomial at the
        // largest root of the next one.
        static const float weights[4][4] { {}, { 1.0f, 0.5774f }, { 1.0f, 0.7746f, 0.4f },
                                           { 1.0f, 0.8611f, 0.6123f, 0.3047f } };

        const auto& at = ambisonicSpeakers();
        std::vector<std::array<float, speakers::kMaxMixChannels>> decode(at.size());
        for (size_t s = 0; s < at.size(); ++s)
        {
            std::array<float, speakers::kMaxMixChannels> harmonics {};
            speakers::ambisonicGains(order, at[s].azimuth, at[s].elevation, harmonics);
            for (int n = 0; n <= order; ++n)
                for (int acn = n * n; acn < (n + 1) * (n + 1); ++acn)
                    decode[s][(size_t) acn] = (float) (2 * n + 1) * weights[order][n] * harmonics[(size_t) acn];
        }

        // How loud a sound comes out, on average round the sphere (points
        // spread evenly over it, a Fibonacci lattice), and as loud as it
        // went in after this.
        constexpr int samples = 400;
        double        power   = 0.0;
        for (int i = 0; i < samples; ++i)
        {
            const float z         = 1.0f - 2.0f * ((float) i + 0.5f) / (float) samples;
            const float elevation = juce::radiansToDegrees(std::asin(z));
            const float azimuth   = speakers::wrapDegrees(juce::radiansToDegrees((float) i * 2.39996323f));
            std::array<float, speakers::kMaxMixChannels> source {};
            speakers::ambisonicGains(order, azimuth, elevation, source);
            for (const auto& speaker : decode)
            {
                double feed = 0.0;
                for (int acn = 0; acn < (order + 1) * (order + 1); ++acn)
                    feed += speaker[(size_t) acn] * source[(size_t) acn];
                power += feed * feed;
            }
        }
        const float scale = power > 0.0 ? (float) (1.0 / std::sqrt(power / samples)) : 0.0f;
        for (auto& speaker : decode)
            for (auto& gain : speaker)
                gain *= scale;
        return decode;
    }
}

/** The renderer: prepared for a mix's layout on the message thread, then
    run on the audio thread, adding the two ears into a stereo buffer. */
class BinauralRenderer
{
public:
    /** For a mix of @p layout's speakers, or ambisonics. Message thread. */
    void prepare(double sampleRate, const juce::AudioChannelSet& layout)
    {
        sources_.clear();
        lfeChannel_ = -1;
        if (sampleRate <= 0.0 || layout.size() <= 2)
            return;

        // Every virtual speaker 3 dB down, so a sound in the middle - on both
        // ears at once - comes out about as loud as on two speakers.
        constexpr float kLevel = 0.70710678f;

        const auto addSpeaker = [&](float azimuth, float elevation, int channel,
                                    const std::array<float, speakers::kMaxMixChannels>* decode)
        {
            const auto pinna = binaural::pinnaDelays(azimuth, elevation);
            Source     source;
            source.channel = channel;
            if (decode != nullptr)
            {
                source.decoded = true;
                source.decode  = *decode;
            }
            for (int e = 0; e < 2; ++e)
            {
                const float c   = binaural::cosToEar(azimuth, elevation, e == 0 ? -1 : 1);
                auto&       ear = source.ears[(size_t) e];
                ear.delay = binaural::delaySeconds(c) * (float) sampleRate;
                ear.head  = binaural::headShadow(c, sampleRate);
                ear.rear  = binaural::rearShade(azimuth, elevation, sampleRate, binaural::pinnaTreble());
                ear.gain  = kLevel;
                for (size_t n = 0; n < ear.pinna.size(); ++n)
                    ear.pinna[n] = ear.delay + pinna[n] * (float) sampleRate;
            }
            sources_.push_back(source);
        };

        if (const int order = layout.getAmbisonicOrder(); order > 0)
        {
            inputs_            = juce::jmin(layout.size(), speakers::kMaxMixChannels);
            const auto decode  = binaural::ambisonicDecode(order);
            const auto& placed = binaural::ambisonicSpeakers();
            for (size_t s = 0; s < placed.size(); ++s)
                addSpeaker(placed[s].azimuth, placed[s].elevation, -1, &decode[s]);
        }
        else
        {
            inputs_           = juce::jmin(layout.size(), speakers::kMaxMixChannels);
            const auto angles = speakers::ringAngles(layout);
            for (int ch = 0; ch < inputs_; ++ch)
                if (angles[(size_t) ch] < speakers::kOffRing)
                    addSpeaker(angles[(size_t) ch], 0.0f, ch, nullptr);
            lfeChannel_ = layout.getChannelIndexForType(juce::AudioChannelSet::LFE);
        }

        // A delay line long enough for the far ear and its latest echo at
        // this rate, a power of two so reading round it is a mask.
        const int longest = (int) std::ceil((binaural::delaySeconds(-1.0f) + binaural::longestPinnaDelay()) * sampleRate) + 4;
        size_     = juce::nextPowerOfTwo(juce::jmax(8, longest));
        lines_.assign(sources_.size() * (size_t) size_, 0.0f);
        reset();
    }

    bool isPrepared() const noexcept { return ! sources_.empty(); }

    /** Silence in every delay line and filter: after a jump, or switching
        it on. */
    void reset() noexcept
    {
        std::fill(lines_.begin(), lines_.end(), 0.0f);
        for (auto& source : sources_)
            for (auto& ear : source.ears)
                ear.headX = ear.headY = ear.rearX = ear.rearY = 0.0f;
        write_ = 0;
    }

    /** Adds the ears' hearing of @p mix's first @p numSamples into @p out's
        first two channels, the left ear and the right. Allocates nothing. */
    void process(const juce::AudioBuffer<float>& mix, int numSamples, juce::AudioBuffer<float>& out) noexcept
    {
        if (sources_.empty() || out.getNumChannels() < 2 || mix.getNumChannels() < inputs_)
            return;

        auto*       left  = out.getWritePointer(0);
        auto*       right = out.getWritePointer(1);
        const auto* in    = mix.getArrayOfReadPointers();
        const int   mask  = size_ - 1;

        for (int i = 0; i < numSamples; ++i)
        {
            float ears[2] { 0.0f, 0.0f };
            for (size_t s = 0; s < sources_.size(); ++s)
            {
                auto& source = sources_[s];

                float x = 0.0f;
                if (source.decoded)
                    for (int acn = 0; acn < inputs_; ++acn)
                        x += source.decode[(size_t) acn] * in[acn][i];
                else
                    x = in[source.channel][i];

                float* line = lines_.data() + s * (size_t) size_;
                line[write_ & mask] = x;

                // Sample @p delay samples back, between two if it falls between.
                const auto tap = [&](float delay)
                {
                    const int   whole = (int) delay;
                    const float frac  = delay - (float) whole;
                    const float a     = line[(write_ - whole) & mask];
                    const float b     = line[(write_ - whole - 1) & mask];
                    return a + frac * (b - a);
                };

                for (int e = 0; e < 2; ++e)
                {
                    auto& ear  = source.ears[(size_t) e];
                    float late = tap(ear.delay);
                    for (size_t n = 0; n < ear.pinna.size(); ++n)
                        late += binaural::kPinnaEchoes[n].reflection * tap(ear.pinna[n]);

                    const float shadowed = ear.head.b0 * late + ear.head.b1 * ear.headX - ear.head.a1 * ear.headY;
                    ear.headX = late;
                    ear.headY = shadowed;
                    const float shaded = ear.rear.b0 * shadowed + ear.rear.b1 * ear.rearX - ear.rear.a1 * ear.rearY;
                    ear.rearX = shadowed;
                    ear.rearY = shaded;

                    ears[e] += ear.gain * shaded;
                }
            }

            // The LFE, heard by both ears as a subwoofer in the room would be.
            if (lfeChannel_ >= 0)
            {
                const float lfe = 0.70710678f * in[lfeChannel_][i];
                ears[0] += lfe;
                ears[1] += lfe;
            }

            left[i]  += ears[0];
            right[i] += ears[1];
            ++write_;
        }
        write_ &= mask;
    }

private:
    struct Ear
    {
        float                delay = 0.0f; // samples
        std::array<float, 5> pinna {};     // each echo's, from the sound's arrival, in samples
        binaural::Shelf      head, rear;
        float           gain  = 1.0f;
        float           headX = 0.0f, headY = 0.0f, rearX = 0.0f, rearY = 0.0f;
    };

    struct Source
    {
        int                                          channel = -1; // a speaker's own, or -1 decoded
        bool                                         decoded = false;
        std::array<float, speakers::kMaxMixChannels> decode {};
        std::array<Ear, 2>                           ears {};
    };

    std::vector<Source> sources_;
    std::vector<float>  lines_;
    int                 size_       = 8;
    int                 write_      = 0;
    int                 inputs_     = 0;
    int                 lfeChannel_ = -1;
};

namespace binaural
{
    /** @p audio, of @p layout's speakers (the default for its channels if
        empty) or ambisonics, as the two ears hear it. One or two channels
        come back as they are. Message thread. */
    inline juce::AudioBuffer<float> render(const juce::AudioBuffer<float>& audio, const juce::AudioChannelSet& layout,
                                           double sampleRate)
    {
        if (audio.getNumChannels() <= 2)
            return audio;

        BinauralRenderer renderer;
        renderer.prepare(sampleRate, speakers::layoutFor(layout, audio.getNumChannels()));
        juce::AudioBuffer<float> ears(2, audio.getNumSamples());
        ears.clear();
        renderer.process(audio, audio.getNumSamples(), ears);
        return ears;
    }
}

} // namespace soundsplice::engine
