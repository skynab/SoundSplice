#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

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
            if (type >= juce::AudioChannelSet::discreteChannel0 || type == juce::AudioChannelSet::unknown)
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
}

} // namespace soundsplice::engine
