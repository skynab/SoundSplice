#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

namespace soundsplice::engine
{
/**
    Which speaker each channel of a file is for, for files of more than two
    channels: a 5.1 mix's six are left, right, centre, LFE and the two
    surrounds, where six microphones' are six channels and no speakers.

    The layout is the file's (a WAV's channel mask, read by
    audioformats::channelLayoutOf); this is what the app does with it -
    naming the editor's lanes, and folding the channels down to the two
    speakers the file is heard on while it's edited.
*/
namespace speakers
{
    /** The layout a WAV channel mask says: a speaker for each bit, in bit
        order, which is the channels' order. Bit n is JUCE's channel type
        n + 1. Channels past the mask's speakers are numbered; a mask of 0
        is all numbered. */
    inline juce::AudioChannelSet layoutFromMask(std::uint32_t mask, int channels)
    {
        juce::AudioChannelSet layout;
        for (int bit = 0; bit < 32 && layout.size() < channels; ++bit)
            if ((mask >> bit) & 1u)
                layout.addChannel((juce::AudioChannelSet::ChannelType) (bit + 1));

        int discrete = 0;
        while (layout.size() < channels)
            layout.addChannel((juce::AudioChannelSet::ChannelType) (juce::AudioChannelSet::discreteChannel0 + discrete++));
        return layout;
    }

    /** The layout a file of @p channels channels that doesn't say is taken
        to have, as WAV takes one: the first speakers in its order, so LCR,
        quad, 5.0 and 5.1; then 7.0 and 7.1 as WAV files hold them (the side
        speakers after the rear ones: JUCE's own 7.1 uses rear speakers WAV
        has no bits for); past eight, numbered channels. */
    inline juce::AudioChannelSet defaultLayout(int channels)
    {
        using S = juce::AudioChannelSet;
        switch (channels)
        {
            case 1:  return S::mono();
            case 2:  return S::stereo();
            case 3:  return S::createLCR();
            case 4:  return S::quadraphonic();
            case 5:  return S::create5point0();
            case 6:  return S::create5point1();
            case 7:  return layoutFromMask(0x637, 7); // L R C Ls Rs Lss Rss
            case 8:  return layoutFromMask(0x63f, 8); // L R C LFE Ls Rs Lss Rss
            default: return S::discreteChannels(juce::jmax(0, channels));
        }
    }

    /** @p stated if it's a layout of @p channels channels, or the default
        for that many. */
    inline juce::AudioChannelSet layoutFor(const juce::AudioChannelSet& stated, int channels)
    {
        return stated.size() == channels && channels > 0 ? stated : defaultLayout(channels);
    }

    /** The WAV channel mask for @p layout: 0 for numbered channels, and for
        any speaker WAV has no bit for. */
    inline std::uint32_t maskFor(const juce::AudioChannelSet& layout)
    {
        std::uint32_t mask = 0;
        for (auto type : layout.getChannelTypes())
        {
            const int bit = (int) type - 1;
            if (bit < 0 || bit > 17) // front left ... top back right
                return 0;
            mask |= 1u << bit;
        }
        return mask;
    }

    /** A short name for each channel of @p layout, for the editor's lanes:
        L, R, C, LFE, Ls, Rs... and 1, 2, 3... for numbered channels. */
    inline juce::StringArray channelNames(const juce::AudioChannelSet& layout)
    {
        juce::StringArray names;
        const auto        types = layout.getChannelTypes();
        for (int i = 0; i < types.size(); ++i)
        {
            const auto type = types[i];
            const int  acn  = (int) type - (int) juce::AudioChannelSet::ambisonicACN0;
            if (acn >= 0 && acn <= (int) juce::AudioChannelSet::ambisonicACN35 - (int) juce::AudioChannelSet::ambisonicACN0)
                names.add(acn < 4 ? juce::String::charToString("WYZX"[acn]) : "ACN" + juce::String(acn));
            else if (type >= juce::AudioChannelSet::discreteChannel0 || type == juce::AudioChannelSet::unknown)
                names.add(juce::String(i + 1));
            else if (type == juce::AudioChannelSet::LFE || type == juce::AudioChannelSet::LFE2)
                names.add(type == juce::AudioChannelSet::LFE ? "LFE" : "LFE2");
            else
                names.add(juce::AudioChannelSet::getAbbreviatedChannelTypeName(type));
        }
        return names;
    }

    /** How much of a channel goes to the left and to the right speaker. */
    struct StereoGain
    {
        float left  = 0.0f;
        float right = 0.0f;
    };

    /** How each channel of @p layout is heard on two speakers.

        Speakers fold down as ITU-R BS.775 has a 5.1 mix do it: left and
        right to their own side, the centre and each surround at -3 dB (to
        both sides for the centre, to its own for a surround), and the LFE
        left out. Speakers between, above or behind follow the nearest of
        those. Numbered channels have no place to go by, so they take turns -
        the first left, the second right - each side turned down by as many
        as it has, so that six of them aren't three times as loud as two. */
    inline std::vector<StereoGain> stereoFoldDown(const juce::AudioChannelSet& layout)
    {
        using S = juce::AudioChannelSet;
        constexpr float half = 0.70710678f; // -3 dB

        const auto              types = layout.getChannelTypes();
        std::vector<StereoGain> gains((size_t) types.size());

        // Ambisonics (AmbiX: ACN order, SN3D) heard on two speakers: two
        // cardioids pointing left and right, (W + Y) / 2 and (W - Y) / 2 -
        // the first order alone, enough to listen by.
        if (layout.getAmbisonicOrder() > 0)
        {
            for (int i = 0; i < types.size(); ++i)
            {
                const int acn = (int) types[i] - (int) S::ambisonicACN0;
                gains[(size_t) i] = acn == 0 ? StereoGain { 0.5f, 0.5f }
                                  : acn == 1 ? StereoGain { 0.5f, -0.5f }
                                             : StereoGain {};
            }
            return gains;
        }

        int numbered = 0;
        for (auto type : types)
            numbered += type >= S::discreteChannel0 || type == S::unknown ? 1 : 0;
        const int   onLeft   = (numbered + 1) / 2;
        const int   onRight  = numbered / 2;
        const float leftEach = onLeft > 0 ? 1.0f / std::sqrt((float) onLeft) : 0.0f;
        const float rightEach = onRight > 0 ? 1.0f / std::sqrt((float) onRight) : 0.0f;

        int turn = 0;
        for (int i = 0; i < types.size(); ++i)
        {
            auto& gain = gains[(size_t) i];
            switch (types[i])
            {
                case S::left:
                case S::leftCentre:
                case S::wideLeft:
                    gain = { 1.0f, 0.0f };
                    break;
                case S::right:
                case S::rightCentre:
                case S::wideRight:
                    gain = { 0.0f, 1.0f };
                    break;
                case S::centre:
                case S::centreSurround:
                case S::topMiddle:
                case S::topFrontCentre:
                case S::topRearCentre:
                    gain = { half, half };
                    break;
                case S::leftSurround:
                case S::leftSurroundSide:
                case S::leftSurroundRear:
                case S::topFrontLeft:
                case S::topRearLeft:
                    gain = { half, 0.0f };
                    break;
                case S::rightSurround:
                case S::rightSurroundSide:
                case S::rightSurroundRear:
                case S::topFrontRight:
                case S::topRearRight:
                    gain = { 0.0f, half };
                    break;
                case S::LFE:
                case S::LFE2:
                    gain = {};
                    break;
                default:
                    if (types[i] >= S::discreteChannel0 || types[i] == S::unknown)
                        gain = (turn++ % 2 == 0) ? StereoGain { leftEach, 0.0f } : StereoGain { 0.0f, rightEach };
                    else
                        gain = { half, half }; // a speaker this doesn't place: the middle
                    break;
            }
        }
        return gains;
    }

    /** @p audio as two channels, by stereoFoldDown of @p layout (taken as
        the default for its channel count if it isn't that many). Audio of
        one or two channels comes back as it is. */
    inline juce::AudioBuffer<float> foldToStereo(const juce::AudioBuffer<float>& audio,
                                                 const juce::AudioChannelSet& layout)
    {
        const int channels = audio.getNumChannels();
        if (channels <= 2)
            return audio;

        const auto gains = stereoFoldDown(layoutFor(layout, channels));
        juce::AudioBuffer<float> out(2, audio.getNumSamples());
        out.clear();
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto gain = gains[(size_t) ch];
            if (gain.left != 0.0f)
                out.addFrom(0, 0, audio, ch, 0, audio.getNumSamples(), gain.left);
            if (gain.right != 0.0f)
                out.addFrom(1, 0, audio, ch, 0, audio.getNumSamples(), gain.right);
        }
        return out;
    }

    /** The most channels a Multitrack mix has: third-order ambisonics' 16. */
    inline constexpr int kMaxMixChannels = 16;

    /** The highest ambisonic order a mix is offered in. */
    inline constexpr int kMaxAmbisonicOrder = 3;

    /** The channel counts a Multitrack mix can be, in the order they're
        offered: stereo, quad, 5.0, 5.1, 7.0 and 7.1, each with the speakers
        defaultLayout gives that many - the ones a WAV says without help. */
    inline const std::array<int, 6>& mixChannelCounts()
    {
        static const std::array<int, 6> counts { 2, 4, 5, 6, 7, 8 };
        return counts;
    }

    /** @p channels as a mix's channel count: one of mixChannelCounts, or
        stereo for anything else. */
    inline int mixChannelsFrom(int channels)
    {
        for (int count : mixChannelCounts())
            if (count == channels)
                return count;
        return 2;
    }

    /** The speakers of a mix of @p channels channels (a mix format's), or
        for an @p ambisonicOrder of 1 to 3 an ambisonic mix of that order in
        AmbiX's ACN order and SN3D. */
    inline juce::AudioChannelSet mixLayoutFor(int channels, int ambisonicOrder = 0)
    {
        if (ambisonicOrder > 0)
            return juce::AudioChannelSet::ambisonic(juce::jmin(ambisonicOrder, kMaxAmbisonicOrder));
        return defaultLayout(mixChannelsFrom(channels));
    }

    /** The ambisonic order @p channels channels are, if they're a whole
        order's - 4 the first, 9 the second, 16 the third - or 0. */
    inline int ambisonicOrderFor(int channels)
    {
        for (int order = 1; order <= kMaxAmbisonicOrder; ++order)
            if (channels == (order + 1) * (order + 1))
                return order;
        return 0;
    }

    /** A file's own speakers, or ambisonics if it's @p markedAmbisonic (a
        WAV has no way to say it's AmbiX) and has a whole order's channels. */
    inline juce::AudioChannelSet clipLayout(const juce::AudioChannelSet& stated, int channels, bool markedAmbisonic)
    {
        if (const int order = ambisonicOrderFor(channels); markedAmbisonic && order > 0)
            return juce::AudioChannelSet::ambisonic(order);
        return layoutFor(stated, channels);
    }

    /** "First-order ambisonics" and so on, for an order of 1 to 3. */
    inline juce::String ambisonicFormatName(int order)
    {
        static const char* const ordinals[] { "First", "Second", "Third" };
        return juce::String(ordinals[juce::jlimit(1, kMaxAmbisonicOrder, order) - 1]) + "-order ambisonics";
    }

    /** What a mix of @p channels is called: "Stereo", "Quad", "5.1"... */
    inline juce::String mixFormatName(int channels)
    {
        switch (channels)
        {
            case 4:  return "Quad";
            case 5:  return "5.0";
            case 6:  return "5.1";
            case 7:  return "7.0";
            case 8:  return "7.1";
            default: return "Stereo";
        }
    }

    /** The speakers a file read by @p reader is for. Only WAV-family files
        say: any other reader reports JUCE's own layout for its channel count,
        whose 7.0 and 7.1 aren't the WAV ones (rear speakers where a WAV has
        side ones), so a file that doesn't say is taken as defaultLayout has
        it - which is also the order FLAC keeps up to eight channels in. */
    inline juce::AudioChannelSet layoutOfReader(juce::AudioFormatReader& reader)
    {
        const int  channels = juce::jmax(1, (int) reader.numChannels);
        const auto stated   = reader.getChannelLayout();
        if (stated == juce::AudioChannelSet::canonicalChannelSet(channels))
            return defaultLayout(channels);
        return layoutFor(stated, channels);
    }

    /** The channels of @p layout an effect works on together, as (first,
        count): each left speaker with its right one beside it (L and R, Ls
        and Rs...), and every other speaker - the centre, the LFE - on its
        own; numbered channels two at a time. So a stereo effect on a 5.1 bus
        runs four times, never treating the centre and the LFE as a pair. */
    inline std::vector<std::pair<int, int>> channelGroups(const juce::AudioChannelSet& layout)
    {
        using S = juce::AudioChannelSet;
        const auto types = layout.getChannelTypes();

        const auto partnerOf = [](S::ChannelType type) -> S::ChannelType
        {
            switch (type)
            {
                case S::left:              return S::right;
                case S::leftCentre:        return S::rightCentre;
                case S::leftSurround:      return S::rightSurround;
                case S::leftSurroundSide:  return S::rightSurroundSide;
                case S::leftSurroundRear:  return S::rightSurroundRear;
                case S::wideLeft:          return S::wideRight;
                case S::topFrontLeft:      return S::topFrontRight;
                case S::topRearLeft:       return S::topRearRight;
                default:                   return S::unknown;
            }
        };

        std::vector<std::pair<int, int>> groups;
        for (int i = 0; i < types.size();)
        {
            const auto type     = types[i];
            const bool numbered = type >= S::discreteChannel0 || type == S::unknown;
            const bool paired   = i + 1 < types.size()
                               && (numbered ? (types[i + 1] >= S::discreteChannel0 || types[i + 1] == S::unknown)
                                            : partnerOf(type) != S::unknown && types[i + 1] == partnerOf(type));
            groups.push_back({ i, paired ? 2 : 1 });
            i += paired ? 2 : 1;
        }
        return groups;
    }

    /** Which of a stereo meter's two bars each channel of @p layout shows
        on: 1 the left, 2 the right, 3 both - the sides stereoFoldDown hears
        it on, and both for one heard on neither (the LFE), so no channel
        goes unmetered. Stereo's are 1 and 2: each channel its own bar. */
    inline std::array<std::uint8_t, kMaxMixChannels> meterSides(const juce::AudioChannelSet& layout)
    {
        std::array<std::uint8_t, kMaxMixChannels> sides {};

        // Ambisonics: W, the whole sound field's pressure, on both; the
        // directions none (0).
        if (layout.getAmbisonicOrder() > 0)
        {
            sides[0] = 3;
            return sides;
        }

        const auto gains = stereoFoldDown(layout);
        for (size_t ch = 0; ch < gains.size() && ch < sides.size(); ++ch)
        {
            const int side = (gains[ch].left > 0.0f ? 1 : 0) | (gains[ch].right > 0.0f ? 2 : 0);
            sides[ch]      = (std::uint8_t) (side != 0 ? side : 3);
        }
        return sides;
    }

    /** What ringAngles gives a channel that isn't on the ring. */
    inline constexpr float kOffRing = 1.0e6f;

    /** Where each speaker of @p layout is around the listener, in degrees:
        0 straight ahead, negative to the left, positive to the right, 180
        behind. BS.775's 5.x (the fronts at 30, the surrounds at 110), a 7.x
        with its sides at 90 and its surrounds behind at 135 (BS.2051), quad's
        four at 45 and 135. kOffRing for a channel that isn't on the ring: the
        LFE, or a numbered channel. */
    inline std::array<float, kMaxMixChannels> ringAngles(const juce::AudioChannelSet& layout)
    {
        using S = juce::AudioChannelSet;
        std::array<float, kMaxMixChannels> angles;
        angles.fill(kOffRing);

        const bool  centre   = layout.getChannelIndexForType(S::centre) >= 0;
        const bool  sides    = layout.getChannelIndexForType(S::leftSurroundSide) >= 0;
        const float front    = centre ? 30.0f : 45.0f;
        const float surround = sides || ! centre ? 135.0f : 110.0f;

        const auto types = layout.getChannelTypes();
        for (int ch = 0; ch < types.size() && ch < kMaxMixChannels; ++ch)
        {
            switch (types[ch])
            {
                case S::left:              angles[(size_t) ch] = -front; break;
                case S::right:             angles[(size_t) ch] = front; break;
                case S::centre:            angles[(size_t) ch] = 0.0f; break;
                case S::leftSurround:      angles[(size_t) ch] = -surround; break;
                case S::rightSurround:     angles[(size_t) ch] = surround; break;
                case S::leftSurroundSide:  angles[(size_t) ch] = -90.0f; break;
                case S::rightSurroundSide: angles[(size_t) ch] = 90.0f; break;
                case S::leftSurroundRear:  angles[(size_t) ch] = -150.0f; break;
                case S::rightSurroundRear: angles[(size_t) ch] = 150.0f; break;
                case S::centreSurround:    angles[(size_t) ch] = 180.0f; break;
                default:                   break;
            }
        }
        return angles;
    }

    /** @p degrees as an angle in [-180, 180). */
    inline float wrapDegrees(float degrees) noexcept
    {
        float wrapped = std::fmod(degrees + 180.0f, 360.0f);
        if (wrapped < 0.0f)
            wrapped += 360.0f;
        return wrapped - 180.0f;
    }

    /** How much of a source at @p azimuth degrees each of the first
        @p channels speakers on @p angles' ring (ringAngles) plays: the two
        either side of it, at constant power (the cosine and sine of how far
        it is from the one to the other), or only the one it's on. Channels
        off the ring play none of it. Allocates nothing: the audio thread
        pans with it. */
    inline void panGains(const std::array<float, kMaxMixChannels>& angles, int channels, float azimuth,
                         std::array<float, kMaxMixChannels>& gains) noexcept
    {
        gains.fill(0.0f);

        int   before = -1, after = -1;
        float beforeAt = -1000.0f, afterAt = 1000.0f;
        for (int ch = 0; ch < juce::jmin(channels, kMaxMixChannels); ++ch)
        {
            if (angles[(size_t) ch] >= kOffRing)
                continue;

            // Where the speaker is, seen from the source: before it is to
            // its left, after it to its right.
            const float from = wrapDegrees(angles[(size_t) ch] - azimuth);
            if (std::abs(from) < 1.0e-3f)
            {
                gains.fill(0.0f);
                gains[(size_t) ch] = 1.0f;
                return;
            }
            if (from < 0.0f && from > beforeAt)
            {
                beforeAt = from;
                before   = ch;
            }
            if (from > 0.0f && from < afterAt)
            {
                afterAt = from;
                after   = ch;
            }
        }

        if (before < 0 && after < 0)
            return;
        if (before < 0 || after < 0)
        {
            gains[(size_t) (before < 0 ? after : before)] = 1.0f;
            return;
        }

        const float t = -beforeAt / (afterAt - beforeAt);
        gains[(size_t) before] = std::cos(t * juce::MathConstants<float>::halfPi);
        gains[(size_t) after]  = std::sin(t * juce::MathConstants<float>::halfPi);
    }

    /** AmbiX's gains (ACN order, SN3D) for a source at @p azimuth degrees
        (as the panner has it: 0 ahead, negative to the left, 180 behind) and
        @p elevation degrees up, into the first (order + 1)^2 of @p gains, for
        an @p order of 1 to 3: W 1 everywhere, then Y, Z, X, and the second
        and third orders' harmonics. The rest are 0. Allocates nothing. */
    inline void ambisonicGains(int order, float azimuth, float elevation, std::array<float, kMaxMixChannels>& gains) noexcept
    {
        gains.fill(0.0f);
        order = juce::jlimit(0, kMaxAmbisonicOrder, order);

        // Ambisonics counts azimuth anticlockwise: positive to the left.
        const float phi   = juce::degreesToRadians(-azimuth);
        const float theta = juce::degreesToRadians(juce::jlimit(-90.0f, 90.0f, elevation));
        const float cp = std::cos(phi), sp = std::sin(phi), ct = std::cos(theta), st = std::sin(theta);

        gains[0] = 1.0f;
        if (order >= 1)
        {
            gains[1] = sp * ct;
            gains[2] = st;
            gains[3] = cp * ct;
        }
        if (order >= 2)
        {
            const float r3 = std::sqrt(3.0f) * 0.5f;
            gains[4] = r3 * std::sin(2.0f * phi) * ct * ct;
            gains[5] = r3 * sp * std::sin(2.0f * theta);
            gains[6] = 0.5f * (3.0f * st * st - 1.0f);
            gains[7] = r3 * cp * std::sin(2.0f * theta);
            gains[8] = r3 * std::cos(2.0f * phi) * ct * ct;
        }
        if (order >= 3)
        {
            const float a = std::sqrt(5.0f / 8.0f), b = std::sqrt(15.0f) * 0.5f, c = std::sqrt(3.0f / 8.0f);
            gains[9]  = a * std::sin(3.0f * phi) * ct * ct * ct;
            gains[10] = b * std::sin(2.0f * phi) * st * ct * ct;
            gains[11] = c * sp * ct * (5.0f * st * st - 1.0f);
            gains[12] = 0.5f * st * (5.0f * st * st - 3.0f);
            gains[13] = c * cp * ct * (5.0f * st * st - 1.0f);
            gains[14] = b * std::cos(2.0f * phi) * st * ct * ct;
            gains[15] = a * std::cos(3.0f * phi) * ct * ct * ct;
        }
    }

    /** A first-order decode of ambisonics onto @p speakerLayout's ring
        (ringAngles): for each speaker a virtual cardioid pointing at it,
        (W + X cos a + Y sin a) / 2 in AmbiX's terms, turned down for how many
        share the ring, so that a source, on average round it, comes out as
        loud as it went in. gains[speaker][acn], ACN 0 to 3; Z and the higher
        orders aren't used, and the LFE and anything off the ring get none. */
    inline std::vector<std::array<float, 4>> ambisonicDecode(const juce::AudioChannelSet& speakerLayout)
    {
        const auto angles = ringAngles(speakerLayout);
        int        onRing = 0;
        for (int ch = 0; ch < juce::jmin(speakerLayout.size(), kMaxMixChannels); ++ch)
            onRing += angles[(size_t) ch] < kOffRing ? 1 : 0;

        // A cardioid's mean power round the circle is 3/8.
        const float scale = onRing > 0 ? 1.0f / std::sqrt(0.375f * (float) onRing) : 0.0f;

        std::vector<std::array<float, 4>> gains((size_t) speakerLayout.size(), std::array<float, 4> {});
        for (int ch = 0; ch < juce::jmin(speakerLayout.size(), kMaxMixChannels); ++ch)
        {
            if (angles[(size_t) ch] >= kOffRing)
                continue;
            const float phi = juce::degreesToRadians(-angles[(size_t) ch]); // AmbiX counts to the left
            gains[(size_t) ch] = { 0.5f * scale, 0.5f * scale * std::sin(phi), 0.0f, 0.5f * scale * std::cos(phi) };
        }
        return gains;
    }

    /** BS.1770's weight for each channel of @p layout in a loudness reading:
        the surrounds (beside and behind) count 1.41, the LFE nothing, every
        other channel 1. */
    inline std::vector<double> loudnessWeights(const juce::AudioChannelSet& layout)
    {
        using S = juce::AudioChannelSet;
        std::vector<double> weights;

        // Ambisonics: W, read as a mono sound is on two speakers (counted
        // twice), so a source panned anywhere reads as it would heard on
        // both; the direction channels not at all.
        if (layout.getAmbisonicOrder() > 0)
        {
            weights.assign((size_t) layout.size(), 0.0);
            weights[0] = 2.0;
            return weights;
        }

        for (auto type : layout.getChannelTypes())
        {
            switch (type)
            {
                case S::LFE:
                case S::LFE2:
                    weights.push_back(0.0);
                    break;
                case S::leftSurround:
                case S::rightSurround:
                case S::leftSurroundSide:
                case S::rightSurroundSide:
                case S::leftSurroundRear:
                case S::rightSurroundRear:
                case S::centreSurround:
                    weights.push_back(1.41);
                    break;
                default:
                    weights.push_back(1.0);
                    break;
            }
        }
        return weights;
    }
}

} // namespace soundsplice::engine
