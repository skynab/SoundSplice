#pragma once

#include <array>

#include "engine/ClipChannels.h"
#include "engine/SpeakerLayout.h"

namespace soundsplice::engine
{
/** Which speakers of a mix wider than stereo a track's mono and stereo
    audio plays on (model::Track::speakers): its two channels on a pair, or
    folded to one speaker. In a stereo mix every choice is the front pair.
    Written to the project file: append, never renumber. */
enum class TrackSpeakers
{
    Front    = 0, // L and R
    Centre   = 1, // C
    Lfe      = 2, // the LFE
    Surround = 3, // Ls and Rs
    Side     = 4, // a 7.x mix's side pair, Lss and Rss
    Panned   = 5  // anywhere around: the track's surround panner places it
};

inline constexpr int kNumTrackSpeakers = 6;

/** Reads a stored value, falling back to Front for anything unknown. */
inline TrackSpeakers trackSpeakersFrom(int value)
{
    return value >= 0 && value < kNumTrackSpeakers ? (TrackSpeakers) value : TrackSpeakers::Front;
}

inline juce::String displayNameFor(TrackSpeakers speakers)
{
    switch (speakers)
    {
        case TrackSpeakers::Front:    return "Front (L R)";
        case TrackSpeakers::Centre:   return "Centre (C)";
        case TrackSpeakers::Lfe:      return "LFE";
        case TrackSpeakers::Surround: return "Surround (Ls Rs)";
        case TrackSpeakers::Side:     return "Side (Lss Rss)";
        case TrackSpeakers::Panned:   return "Panned Around";
    }
    return "Front (L R)";
}

/** The channels of @p mix that @p speakers names, as (first, second): the
    same channel twice for a single speaker. A speaker the mix hasn't got
    falls back - the side pair to the surrounds, everything to the front
    pair, which every mix has. */
inline std::pair<int, int> speakerChannels(const juce::AudioChannelSet& mix, TrackSpeakers speakers)
{
    using S = juce::AudioChannelSet;
    const auto pairOf = [&mix](S::ChannelType a, S::ChannelType b) -> std::pair<int, int>
    {
        return { mix.getChannelIndexForType(a), mix.getChannelIndexForType(b) };
    };
    const auto have = [](std::pair<int, int> channels) { return channels.first >= 0 && channels.second >= 0; };

    std::pair<int, int> chosen { -1, -1 };
    switch (speakers)
    {
        case TrackSpeakers::Centre:   chosen = pairOf(S::centre, S::centre); break;
        case TrackSpeakers::Lfe:      chosen = pairOf(S::LFE, S::LFE); break;
        case TrackSpeakers::Surround: chosen = pairOf(S::leftSurround, S::rightSurround); break;
        case TrackSpeakers::Side:
            chosen = pairOf(S::leftSurroundSide, S::rightSurroundSide);
            if (! have(chosen))
                chosen = pairOf(S::leftSurround, S::rightSurround);
            break;
        case TrackSpeakers::Front:
        case TrackSpeakers::Panned: // its source is a stereo pair, panned after its fader
            break;
    }
    if (have(chosen))
        return chosen;

    const auto front = pairOf(S::left, S::right);
    if (have(front))
        return front;
    return { 0, juce::jmin(1, juce::jmax(0, mix.size() - 1)) };
}

/** Whether @p mix has the speakers @p speakers names, rather than falling
    back to others (speakerChannels): the front pair always. */
inline bool mixHasSpeakers(const juce::AudioChannelSet& mix, TrackSpeakers speakers)
{
    using S = juce::AudioChannelSet;

    // Ambisonics has every direction and no LFE.
    if (mix.getAmbisonicOrder() > 0)
        return speakers != TrackSpeakers::Lfe;

    const auto has = [&mix](S::ChannelType type) { return mix.getChannelIndexForType(type) >= 0; };
    switch (speakers)
    {
        case TrackSpeakers::Front:    return true;
        case TrackSpeakers::Centre:   return has(S::centre);
        case TrackSpeakers::Lfe:      return has(S::LFE);
        case TrackSpeakers::Surround: return has(S::leftSurround) && has(S::rightSurround);
        case TrackSpeakers::Side:     return has(S::leftSurroundSide) && has(S::rightSurroundSide);
        case TrackSpeakers::Panned:   return mix.size() > 2;
    }
    return false;
}

/** Where @p speakers are, as the panner counts degrees (0 ahead, negative
    to the left): the two of a pair, or one twice. What a track on them is
    encoded at in an ambisonic mix. */
inline std::pair<float, float> speakerAngles(TrackSpeakers speakers)
{
    switch (speakers)
    {
        case TrackSpeakers::Centre:
        case TrackSpeakers::Lfe:      return { 0.0f, 0.0f };
        case TrackSpeakers::Surround: return { -110.0f, 110.0f };
        case TrackSpeakers::Side:     return { -90.0f, 90.0f };
        case TrackSpeakers::Front:
        case TrackSpeakers::Panned:   break;
    }
    return { -30.0f, 30.0f };
}

/**
    How a clip's channels reach a mix's: for each channel of the mix, the
    clip channels added into it and at what gain. Worked out on the message
    thread when the clip list is (routeClip), read on the audio thread by
    AudioFilePlayerNode.

    A slot made without routes (valid false) plays as the player always
    has: model::Clip::channels's rule onto the first two channels.
*/
struct ClipRoutes
{
    static constexpr int kMaxOutputs = speakers::kMaxMixChannels;
    static constexpr int kMaxTerms   = 32; // clip channels into one mix channel; more are left out

    struct Term
    {
        int   source = 0;
        float gain   = 0.0f;
    };

    bool                                                  valid   = false;
    int                                                   outputs = 0;
    std::array<int, kMaxOutputs>                          count {};
    std::array<std::array<Term, kMaxTerms>, kMaxOutputs>  terms {};

    /** Adds @p gain of clip channel @p source into mix channel @p output -
        to what it already takes of that channel, if any. */
    void add(int output, int source, float gain)
    {
        if (output < 0 || output >= kMaxOutputs || gain == 0.0f)
            return;
        auto& list = terms[(size_t) output];
        auto& n    = count[(size_t) output];
        for (int t = 0; t < n; ++t)
            if (list[(size_t) t].source == source)
            {
                list[(size_t) t].gain += gain;
                return;
            }
        if (n < kMaxTerms)
            list[(size_t) n++] = { source, gain };
    }
};

namespace detail
{
    /** The speaker of @p mix nearest to @p type, when the mix hasn't got
        @p type itself: a rear speaker to the side, a side one to the
        surround, a surround to the side. -1 if none of those either. */
    inline int nearestSpeaker(const juce::AudioChannelSet& mix, juce::AudioChannelSet::ChannelType type)
    {
        using S = juce::AudioChannelSet;
        const auto tryTypes = [&mix](std::initializer_list<S::ChannelType> types)
        {
            for (auto t : types)
                if (const int index = mix.getChannelIndexForType(t); index >= 0)
                    return index;
            return -1;
        };

        switch (type)
        {
            case S::leftSurroundRear:  return tryTypes({ S::leftSurroundSide, S::leftSurround });
            case S::rightSurroundRear: return tryTypes({ S::rightSurroundSide, S::rightSurround });
            case S::leftSurroundSide:  return tryTypes({ S::leftSurround });
            case S::rightSurroundSide: return tryTypes({ S::rightSurround });
            case S::leftSurround:      return tryTypes({ S::leftSurroundSide });
            case S::rightSurround:     return tryTypes({ S::rightSurroundSide });
            case S::leftCentre:
            case S::wideLeft:          return tryTypes({ S::left });
            case S::rightCentre:
            case S::wideRight:         return tryTypes({ S::right });
            default:                   return -1;
        }
    }
}

/**
    The routes for a clip whose file's channels are for @p clip's speakers,
    on a track playing @p mode (model::Clip::channels) on @p speakers, into
    a mix of @p mix's.

    - A mono or stereo clip plays as it always has, onto the track's
      speakers: its two channels on a pair, or both at half on one speaker
      (so a mono file still reaches it whole). Any other @p mode on a wider
      clip takes its first two channels the same way.
    - A wider clip into a stereo mix folds down as ITU-R BS.775 has it
      (speakers::stereoFoldDown).
    - A wider clip into a mix of its own speakers plays in place; into
      another mix, each speaker the mix has goes to it, one it lacks to the
      nearest it has, and failing that folds to the front pair. Numbered
      channels go channel for channel, as far as the mix has channels.
*/
inline ClipRoutes routeClip(const juce::AudioChannelSet& clip, const juce::AudioChannelSet& mix,
                            ClipChannels mode, TrackSpeakers speakers)
{
    ClipRoutes routes;
    routes.valid   = true;
    routes.outputs = juce::jmin(mix.size(), ClipRoutes::kMaxOutputs);

    const int inputs = clip.size();
    if (inputs <= 0 || routes.outputs <= 0)
        return routes;

    // Into an ambisonic mix every channel is encoded at where it's for
    // (speakers::ambisonicGains): a mono or stereo clip at its track's
    // speakers, a speaker layout's channels at their speakers (the LFE,
    // which ambisonics has no place for, left out), an ambisonic clip in
    // place, as far as the mix's order goes, and numbered channels the same.
    if (const int order = mix.getAmbisonicOrder(); order > 0)
    {
        std::array<float, speakers::kMaxMixChannels> gains {};
        const auto encode = [&](int source, float angle, float gain)
        {
            speakers::ambisonicGains(order, angle, 0.0f, gains);
            for (int ch = 0; ch < routes.outputs; ++ch)
                routes.add(ch, source, gain * gains[(size_t) ch]);
        };

        if (clip.getAmbisonicOrder() > 0 || clip.isDiscreteLayout())
        {
            for (int ch = 0; ch < juce::jmin(inputs, routes.outputs); ++ch)
                routes.add(ch, ch, 1.0f);
        }
        else if (inputs <= 2 || mode != ClipChannels::Both)
        {
            const auto [left, right] = speakerAngles(speakers);
            const int  a             = sourceChannelFor(mode, 0, inputs);
            const int  b             = sourceChannelFor(mode, 1, inputs);
            if (left != right)
            {
                encode(a, left, 1.0f);
                encode(b, right, 1.0f);
            }
            else if (a == b)
                encode(a, left, 1.0f);
            else
            {
                encode(a, left, 0.5f);
                encode(b, left, 0.5f);
            }
        }
        else
        {
            const auto angles = speakers::ringAngles(clip);
            for (int ch = 0; ch < juce::jmin(inputs, speakers::kMaxMixChannels); ++ch)
                if (angles[(size_t) ch] < speakers::kOffRing)
                    encode(ch, angles[(size_t) ch], 1.0f);
        }
        return routes;
    }

    if (inputs <= 2 || mode != ClipChannels::Both)
    {
        const auto [first, second] = speakerChannels(mix, speakers);
        const int  a               = sourceChannelFor(mode, 0, inputs);
        const int  b               = sourceChannelFor(mode, 1, inputs);
        if (first != second)
        {
            routes.add(first, a, 1.0f);
            routes.add(second, b, 1.0f);
        }
        else if (a == b)
            routes.add(first, a, 1.0f);
        else
        {
            routes.add(first, a, 0.5f);
            routes.add(first, b, 0.5f);
        }
        return routes;
    }

    if (mix.size() <= 2)
    {
        const auto gains = speakers::stereoFoldDown(clip);
        const int  right = juce::jmin(1, mix.size() - 1);
        for (int ch = 0; ch < inputs; ++ch)
        {
            routes.add(0, ch, gains[(size_t) ch].left);
            routes.add(right, ch, gains[(size_t) ch].right);
        }
        return routes;
    }

    // Ambisonics onto a ring of speakers: decoded, a cardioid at each.
    if (clip.getAmbisonicOrder() > 0)
    {
        const auto decode = speakers::ambisonicDecode(mix);
        for (int ch = 0; ch < routes.outputs && ch < (int) decode.size(); ++ch)
            for (int acn = 0; acn < juce::jmin(4, inputs); ++acn)
                routes.add(ch, acn, decode[(size_t) ch][(size_t) acn]);
        return routes;
    }

    if (clip == mix)
    {
        for (int ch = 0; ch < routes.outputs; ++ch)
            routes.add(ch, ch, 1.0f);
        return routes;
    }

    if (clip.isDiscreteLayout() || mix.isDiscreteLayout())
    {
        for (int ch = 0; ch < juce::jmin(inputs, routes.outputs); ++ch)
            routes.add(ch, ch, 1.0f);
        return routes;
    }

    const auto folded = speakers::stereoFoldDown(clip);
    const auto front  = speakerChannels(mix, TrackSpeakers::Front);
    const auto types  = clip.getChannelTypes();
    for (int ch = 0; ch < inputs; ++ch)
    {
        int to = mix.getChannelIndexForType(types[ch]);
        if (to < 0)
            to = detail::nearestSpeaker(mix, types[ch]);
        if (to >= 0)
            routes.add(to, ch, 1.0f);
        else
        {
            routes.add(front.first, ch, folded[(size_t) ch].left);
            routes.add(front.second, ch, folded[(size_t) ch].right);
        }
    }
    return routes;
}

} // namespace soundsplice::engine
