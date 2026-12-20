#pragma once

#include <memory>

#include "engine/ClipChannels.h"
#include "engine/ClipData.h"
#include "engine/ClipRouting.h"
#include "engine/ClipEnvelope.h"
#include "engine/ClipFade.h"
#include "engine/EffectChain.h"

namespace soundsplice::engine
{
/**
    One audio clip's placement on a track's timeline: decoded audio data plus
    its [startBeats, startBeats + lengthBeats) window. AudioFilePlayerNode
    is given a track's whole list of AudioClipSlots and plays whichever one's
    window covers the current transport position (they're expected not to
    overlap); playback never loops within a clip — it just plays once from the
    clip's start and goes silent once the file runs out or the window ends,
    whichever comes first.

    clipData is shared (not owned outright) so the same decoded file can back
    multiple slots or tracks without re-decoding — see
    AudioEngine::setTrackAudioClips, which caches decoded audio by file path.
    A single-clip track is given an effectively unbounded lengthBeats by the
    caller so it just plays once with no window gating — the original
    single-clip behaviour, preserved as the lengthBeats==huge special case.
*/
struct AudioClipSlot
{
    std::shared_ptr<ClipData> clipData;
    double startBeats  = 0.0;
    double lengthBeats = 0.0;

    /** Linear, already converted from model::Clip::gainDb by the caller —
        the audio thread shouldn't be doing decibel conversions per block. */
    float  gain        = 1.0f;

    /** How far into the file the clip starts playing, in seconds — see
        model::Clip::sourceOffsetSeconds. Last, so aggregate initialisers
        written before it existed still mean what they did. */
    double sourceOffsetSeconds = 0.0;

    /** The clip's fades — see model::Clip::fades. Applied over the clip's
        audible length, which the player works out per block. */
    ClipFades fades;

    /** Which of the file's channels plays on each output — see
        model::Clip::channels. */
    ClipChannels channels = ClipChannels::Both;

    /** The clip's volume curve — see model::Clip::envelope. Built on the
        message thread with the rest of the slot; only read on the audio
        thread. */
    ClipEnvelope envelope;

    /** The clip's own effects (model::Clip::effects), run on its audio before
        it's mixed into the track, or null for none. Shared with the engine's
        cache of clip chains so resubmitting the clip list keeps the same
        chain, and its tails, rather than building a new one; the audio thread
        only reads it through the raw pointer, like clipData. */
    std::shared_ptr<EffectChain> effects;

    /** Where each of the file's channels goes in the mix (routeClip): worked
        out from the file's speakers, the mix's and the track's. Left invalid,
        @c channels's rule plays onto the first two channels. */
    ClipRoutes routes;
};

} // namespace soundsplice::engine
