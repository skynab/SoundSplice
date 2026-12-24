#pragma once

// Private to MainComponent's own .cpp files: the includes they share, and the
// constants and helpers that more than one of them uses. MainComponent is one
// class split across several files by area (see src/app/CMakeLists.txt); this
// is what those files have in common. Not for use anywhere else.

#include "SettingsLocation.h"
#include "MainComponent.h"

#include "Shortcuts.h"

#include "Icons.h"

#include "app/BatchProcess.h"
#include "app/EffectRender.h"
#include "app/ExportAudioDialog.h"
#include "app/ImportRawDialog.h"
#include "app/RowWrapLayout.h"
#include "app/OfflineRenderJob.h"
#include "app/PluginManagerDialog.h"
#include "app/PluginProbe.h"
#include "app/RenderProgress.h"
#include "app/StemNaming.h"
#include "app/TimelineZoom.h"
#include "engine/EffectSlotFactory.h"
#include "engine/OfflineRenderer.h"
#include "engine/SequenceAudioFormat.h"
#include "engine/ClipRouting.h"
#include "engine/SpeakerLayout.h"
#include "model/RazorEdits.h"
#include "model/Favorites.h"
#include "model/Folders.h"
#include "model/Routing.h"
#include "model/TempoChanges.h"
#include "model/Warp.h"
#include "model/TrackGroups.h"
#include "model/TrackChannels.h"
#include "model/MasteringPresets.h"
#include "model/Serialization.h"
#include "app/CrashReports.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>

namespace soundsplice
{
/** The longest stretch of the open file the Waveform view's transport plays
    in one go: it's read into memory to play. */
inline constexpr double kFilePlaybackMaxSeconds = 20.0 * 60.0;

/** View-menu ids for panels start well clear of the fixed commands, so adding
    a pane can never collide with one. */
inline constexpr int kFirstPanelMenuId = 100;

/** Layout entries in the View menu. Between the fixed commands (1..32) and
    the panel toggles (kFirstPanelMenuId upward), which is the only free
    range — the panel list is unbounded above, so this can't sit past it. */
inline constexpr int kFirstLayoutMenuId = 40;

// Saved screensets in View > Layout: applying one (60-77), removing one
// (78-95), and Save Current Layout As (99). Below the panel toggles.
inline constexpr int kFirstScreensetMenuId       = 60;
inline constexpr int kFirstRemoveScreensetMenuId = 78;
inline constexpr int kMaxScreensets              = 18;
inline constexpr int kSaveScreensetMenuId        = 99;

// The Favorites menu: one item per favorite to apply, then one per favorite
// to remove. Under the command ids, and checked before the panel range.
inline constexpr int kFirstFavoriteMenuId       = 0x1000;
inline constexpr int kFirstRemoveFavoriteMenuId = 0x1800;
inline constexpr int kFirstMacroMenuId          = 0x1400; // within the favorites' range, which stops short of it

// File > New from Template: the built-in templates, then the user's own
// (from kFirstUserTemplateMenuId), then Show Templates Folder.
inline constexpr int kFirstTemplateMenuId       = 0x0E00;
inline constexpr int kFirstUserTemplateMenuId   = 0x0E10;
inline constexpr int kShowTemplatesMenuId       = 0x0EFF;

// Edit > Mix Format: one item per mix format (engine::speakers::mixChannelCounts),
// then the ambisonic orders, from kFirstAmbisonicMenuId + 1.
inline constexpr int kFirstMixFormatMenuId      = 0x0F00;
inline constexpr int kFirstAmbisonicMenuId      = 0x0F10;
inline constexpr int kSaveTrackFavoriteMenuId   = 0x1FFF;

/** Colour entries in the per-track gear menu, clear of that menu's own
    fixed items. */
inline constexpr int kFirstColourMenuId = 200;
inline constexpr int kFirstEditGroupMenuId = 300; // None, then each group
inline constexpr int kFirstSpeakersMenuId  = 400; // each engine::TrackSpeakers
inline constexpr int kFirstChannelsMenuId  = 500; // As the Mix, then + each model::Track::channels

/** The project's home page, project(HOMEPAGE_URL): where Help's commands
    and the update check go. */
inline juce::String homepageUrl()
{
#ifdef SOUNDSPLICE_HOMEPAGE_URL
    return SOUNDSPLICE_HOMEPAGE_URL;
#else
    return "https://github.com/skynab/SoundSplice";
#endif
}

/** The Multitrack mix's channels and what they're for: a mix format's
    speakers, or ambisonics (model::Song::mixAmbisonicOrder). */
inline juce::AudioChannelSet mixLayoutOf(const model::Song& song)
{
    return engine::speakers::mixLayoutFor(song.mixChannels, song.mixAmbisonicOrder);
}

/** What the mix's format is called: "Stereo", "5.1", "First-order ambisonics"... */
inline juce::String mixFormatName(const juce::AudioChannelSet& mix)
{
    if (const int order = mix.getAmbisonicOrder(); order > 0)
        return engine::speakers::ambisonicFormatName(order);
    return engine::speakers::mixFormatName(mix.size());
}

/** What a track of @p channels of its own is called: "Mono", "Stereo", "5.1"... */
inline juce::String trackChannelsName(int channels)
{
    return channels == 1 ? juce::String("Mono") : engine::speakers::mixFormatName(channels);
}

/** Whether the mix is wider than stereo: surround or ambisonic. */
inline bool isSurroundMix(const model::Song& song) { return mixLayoutOf(song).size() > 2; }
inline constexpr int kIndentTrackMenuId    = 3;
inline constexpr int kOutdentTrackMenuId   = 4;
inline constexpr int kSurroundPannerMenuId = 5;

/** Extra beats rendered past the last clip when bouncing, so reverb and delay
    tails decay into the file instead of being chopped off at the final beat.
    Two bars at 4/4 — comfortably longer than the master reverb's tail at its
    largest room size. */
inline constexpr double kBounceTailBeats = 8.0;

/** What Normalize aims the loudest sample at. Just under full scale rather
    than at it: a clip normalised to exactly 1.0 has no headroom left for the
    track fader, pan law, or any effect that can overshoot, so it would be
    the first thing to clip the master bus. */
inline constexpr float kNormaliseTargetPeak = 0.98f;

/** The time signatures offered. A fixed list because these are the ones
    people write in; a free numerator and denominator invites 4/7, which the
    rest of the app would have to have an opinion about. */
struct TimeSignatureOption { int numerator, denominator; };

inline constexpr TimeSignatureOption kTimeSignatures[] = {
    { 4, 4 }, { 3, 4 }, { 2, 4 }, { 5, 4 }, { 6, 8 }, { 7, 8 }, { 12, 8 },
};

inline constexpr int kNumTimeSignatures = (int) (sizeof(kTimeSignatures) / sizeof(kTimeSignatures[0]));

using Cmd = engine::EngineCommand::Type;



namespace mainui
{
    /** Adds a menu item that advertises its shortcut. PopupMenu's plain
        addItem overload has nowhere to put one, and an undiscoverable
        shortcut may as well not exist. */
    inline void addItem(juce::PopupMenu& menu, int id, const juce::String& text,
                 const juce::KeyPress& shortcut, bool enabled = true)
    {
        juce::PopupMenu::Item item(text);
        item.itemID                = id;
        item.isEnabled             = enabled;
        item.shortcutKeyDescription = shortcut.getTextDescriptionWithIcons();
        menu.addItem(std::move(item));
    }

    /** "Undo Delete track" rather than a bare "Undo". Every edit already
        records what it was; not showing it left the user to remember what
        they'd done, which is the one thing undo exists to spare them. */
    inline juce::String withAction(const char* verb, bool available, const std::string& action)
    {
        juce::String text(verb);
        if (available && ! action.empty())
            text += " " + juce::String(action);
        return text;
    }

    /** "Play / pause  (space)" — a control with no menu entry has nowhere
        else to say what its shortcut is. */
    inline juce::String withShortcut(const juce::String& text, const juce::KeyPress& key)
    {
        return text + "  (" + key.getTextDescriptionWithIcons() + ")";
    }

    inline juce::PropertiesFile::Options makeSettingsOptions()
    {
        return app::settingsOptions();
    }
}

/** Live tweak from the Track FX pane — updates the document in place (not a
    separate undo step per knob notch) and mirrors it into the engine, the
    same pattern the mixer faders use. */
/** One chain slot's parameters in the engine's terms. `enabled` is the
    slot's own bypass, not the per-settings flag — bypass has to mean the same
    thing for a hosted plugin as for a built-in. */
/** How long the blend back to the unprocessed audio takes at each edge of a
    rendered selection. Long enough to remove the step an effect's level
    change leaves, far too short to hear as a fade. */
inline constexpr double kEffectEdgeFadeSeconds = 0.005;

using model::pluginFormatName;

/** Converts a track's model automation lanes into the engine's curve form.
    The engine can't use model::AutomationLane directly — `model` already
    depends on `engine`, so the dependency can't run both ways — and this is
    the single place the two representations meet, used by both live playback
    and the offline exporter. */
inline engine::TrackAutomation toTrackAutomation(const model::Track& track)
{
    engine::TrackAutomation curves;

    auto copyLane = [&track](model::TrackParam param, engine::AutomationCurve& into)
    {
        if (const auto* lane = track.lane(param))
        {
            for (const auto& point : lane->points())
                into.addPoint(point.beat, point.value, point.shape);
            into.sortPoints();
        }
    };

    copyLane(model::TrackParam::Gain, curves.gain);
    copyLane(model::TrackParam::Pan, curves.pan);
    copyLane(model::TrackParam::SurroundAngle, curves.angle);

    for (size_t s = 0; s < track.effectChain.size(); ++s)
    {
        const auto& slot = track.effectChain[s];
        for (const auto& [paramId, lane] : slot.automation)
        {
            if (lane.empty())
                continue;

            engine::EffectParamCurve effectCurve { (int) s, slot.kind, paramId, {} };
            for (const auto& point : lane.points())
                effectCurve.curve.addPoint(point.beat, point.value, point.shape);
            effectCurve.curve.sortPoints();
            curves.effects.push_back(std::move(effectCurve));
        }
    }
    return curves;
}

/** How many of @p chain's slots are enabled, built-ins and plugins alike:
    the ones rendering it would run. */
inline int enabledEffectCount(const std::vector<model::EffectSlot>& chain)
{
    return (int) std::count_if(chain.begin(), chain.end(), [](const auto& slot) { return slot.enabled; });
}

/** A plugin instance's own state, base64'd the way model::PluginRef stores it. */
inline std::string pluginStateOf(juce::AudioPluginInstance& instance)
{
    juce::MemoryBlock block;
    instance.getStateInformation(block);
    return block.toBase64Encoding().toStdString();
}

/** How much of a selection Preview plays: enough to judge an effect by,
    short enough that rendering it doesn't stall the UI on a long selection. */
inline constexpr double kEffectPreviewSeconds = 10.0;

/** What the engine builds a slot's node from: its kind and, for a plugin,
    which one and its saved state. */
inline engine::EffectSlotSpec effectSlotSpecFor(const model::EffectSlot& slot)
{
    engine::EffectSlotSpec spec;
    spec.kind = slot.kind;
    if (slot.kind == model::EffectKind::Plugin)
    {
        spec.pluginFormat     = pluginFormatName(slot.plugin.format);
        spec.pluginIdentifier = slot.plugin.identifier;
        spec.pluginState      = slot.plugin.state;
    }
    return spec;
}

/** Reads the value a fader controls, straight from the document. */
inline float readFader(const model::Song& song, int index, MixerStrip::Fader fader)
{
    if (index < 0 || index >= (int) song.tracks.size())
        return 0.0f;

    const auto& track = song.tracks[(size_t) index];
    switch (fader)
    {
        case MixerStrip::Fader::Gain: return track.gainDb;
        case MixerStrip::Fader::Pan:  return track.pan;
    }
    return 0.0f;
}

/** writeFader for a track and its edit group: the others move by as much,
    measured from @p base (see model::groupedit::setRelative), or from
    @p song itself when there's none. */
inline void writeGroupFader(model::Song& song, int index, MixerStrip::Fader fader, float value,
                            const model::Song* base = nullptr)
{
    const auto& from = base != nullptr ? *base : song;
    if (fader == MixerStrip::Fader::Gain)
        model::groupedit::setRelative(song, from, index, value, -60.0f, 6.0f,
                                      [](const model::Track& t) { return t.gainDb; },
                                      [](model::Track& t, float v) { t.gainDb = v; });
    else
        model::groupedit::setRelative(song, from, index, value, -1.0f, 1.0f,
                                      [](const model::Track& t) { return t.pan; },
                                      [](model::Track& t, float v) { t.pan = v; });
}

inline void writeFader(model::Song& song, int index, MixerStrip::Fader fader, float value)
{
    if (index < 0 || index >= (int) song.tracks.size())
        return;

    auto& track = song.tracks[(size_t) index];
    switch (fader)
    {
        case MixerStrip::Fader::Gain: track.gainDb    = value; break;
        case MixerStrip::Fader::Pan:  track.pan       = value; break;
    }
}

inline const char* faderName(MixerStrip::Fader fader)
{
    switch (fader)
    {
        case MixerStrip::Fader::Gain: return "Set track gain";
        case MixerStrip::Fader::Pan:  return "Set track pan";
    }
    return "Set track level";
}

/** How long unsaved changes can go unprotected. Long enough that writing the
    project costs nothing noticeable, short enough that a crash loses little. */
inline constexpr double kAutosaveIntervalSeconds = 30.0;

using namespace mainui;

} // namespace soundsplice
