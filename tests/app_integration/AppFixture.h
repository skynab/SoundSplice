#pragma once

#include <memory>

#include <juce_audio_utils/juce_audio_utils.h>

#include "MainComponent.h"

namespace soundsplice
{
/**
    The whole app, headless, for the app tests: a real MainComponent - the
    document, the panes, the commands and the engine, with no audio device
    and no window - whose settings, autosave and audio folders are in a
    folder of its own, deleted afterwards. Nothing a test does reaches the
    user's settings or files.

    Its private parts are reached through MainComponentTestAccess, so a test
    does what the user's gesture would (the action the button calls) rather
    than poking at the document behind the app's back.
*/
struct MainComponentTestAccess
{
    static auto& history(MainComponent& m)               { return m.history_; }
    static auto& editor(MainComponent& m)                { return m.audioEditor_; }
    static auto& arrangement(MainComponent& m)           { return m.arrangementView_; }
    static auto& engine(MainComponent& m)                { return m.engine_; }
    static auto& openFilesPane(MainComponent& m)         { return m.openFilesPane_; }
    static auto& filePlayback(MainComponent& m)          { return m.filePlayback_; }
    static int   selectedTrack(MainComponent& m)         { return m.selectedTrackIndex_; }
    static const model::Clip* selectedClip(MainComponent& m) { return m.selectedAudioClip(); }

    static void workspace(MainComponent& m, layouts::Workspace w) { m.applyWorkspaceLayout(w); }
    static void open(MainComponent& m, const juce::File& file)   { m.importAudioFileAtBeat(file, 0.0, -1); }
    /** A file dropped at @p beat on track @p track (-1: a new one). */
    static void importAt(MainComponent& m, const juce::File& file, double beat, int track) { m.importAudioFileAtBeat(file, beat, track); }
    static void play(MainComponent& m)                           { m.playPauseButton.onClick(); }
    static void setTimeSelection(MainComponent& m, const model::TimeSelection& s) { m.setTimeSelection(s); }
    static bool modified(MainComponent& m, const model::Track& t) { return m.isWaveformFileModified(t); }
    static void save(MainComponent& m)                           { m.saveOpenFile(false); }
    static bool canSaveInPlace(MainComponent& m)
    {
        const auto* clip = m.selectedAudioClip();
        return clip != nullptr && m.canSaveOpenFileInPlace(clip->id);
    }
    static void closeFile(MainComponent& m, int clipId)          { m.closeOpenFile(clipId); }
    static void addToMultitrack(MainComponent& m, int clipId)    { m.addOpenFileToMultitrack(clipId); }
    static void refreshOpenFiles(MainComponent& m)               { m.updateOpenFilesPane(); }
    /** The title strip, brought up to date as the timer does. */
    static auto& titleStrip(MainComponent& m)                    { m.updateShell(); return m.titleStrip_; }
    static juce::File editsFolder(MainComponent& m)              { return m.editsDirectory(); }
    static void closeAll(MainComponent& m)                       { m.closeAllOpenFiles(); }
    static auto& askToCloseModified(MainComponent& m)            { return m.askToCloseModified_; }
    using CloseChoice = MainComponent::CloseChoice;

    static void setGainDb(MainComponent& m, float db)            { m.setSelectedClipGainDb(db); }
    /** Apply Effects' Apply, with @p chain, on the editor's selection. */
    static void applyEffects(MainComponent& m, const std::vector<model::EffectSlot>& chain) { m.applyEffectsToSelection(chain); }
    static bool saveProjectTo(MainComponent& m, const juce::File& f) { return m.writeProjectTo(f); }
    /** Export Audio, once the file is chosen; finishJob waits for it. */
    static void exportTo(MainComponent& m, const juce::File& f, const app::ExportChoice& choice) { m.exportProjectTo(f, choice); }
    /** Edit > Mix Format, and a track's Speakers in its settings menu. */
    static void setMixChannels(MainComponent& m, int channels)          { m.setMixChannels(channels); }
    static void setTrackSpeakers(MainComponent& m, int track, int speakers) { m.setTrackSpeakers(track, speakers); }
    /** A track's settings menu > Channels. */
    static void setTrackChannels(MainComponent& m, int track, int channels) { m.setTrackChannels(track, channels); }
    /** The surround panner moved, as a value typed into it does: one edit. */
    static void setSurroundPan(MainComponent& m, int track, float angle, float width, float lfe, float elevation = 0.0f)
    {
        m.moveSurroundPan(m.history_.current().tracks[(size_t) track].id, { angle, width, lfe, elevation });
    }
    static void setMixAmbisonic(MainComponent& m, int order) { m.setMixAmbisonic(order); }
    /** A clip's menu > Warp to Song Tempo (or off again). */
    static void toggleWarp(MainComponent& m, int track, int clipId) { m.toggleClipWarp(track, clipId); }
    /** The ruler's Add or Edit Tempo Change, once its tempo is typed in. */
    static void setTempoChangeAt(MainComponent& m, double beat, double bpm) { m.setTempoChangeAt(beat, bpm); }
    /** The ruler's tempo flag menu > Ramp. */
    static void toggleTempoRamp(MainComponent& m, double beat) { m.toggleTempoRamp(beat); }
    static void setProjectFile(MainComponent& m, const juce::File& f) { m.projectFile_ = f; }
    static void syncEngine(MainComponent& m)                     { m.syncEngineTracks(); }
    static double songEndBeats(MainComponent& m)                 { return m.songEndBeats(); }
    static void selectAdjacentTrack(MainComponent& m, int delta) { m.selectAdjacentTrack(delta); }
    static auto& tracksZoom(MainComponent& m)                    { return m.zoomControl_; }
    static auto& tracksViewport(MainComponent& m)                { return m.arrangementViewport_; }
    static void selectTrack(MainComponent& m, int index)         { m.selectTrack(index); }
    static bool writeTranscript(MainComponent& m, const juce::File& f) { return m.writeTranscriptTo(f); }
    static auto& settings(MainComponent& m)                      { return m.settings_; }
    /** Separate Stems, as its dialog's Separate does. */
    static void separateStems(MainComponent& m, int trackId, bool vocalsAndInstrumental = false, bool muteOriginal = true)
    {
        m.separateTrackStems(trackId, vocalsAndInstrumental, muteOriginal);
    }
    static const auto& status(MainComponent& m)                  { return m.status_; }

    /** Runs the message loop until the background job (a render, a
        separation) is done and its result is in, for at most @p ms. */
    static bool finishJob(MainComponent& m, int ms = 60000)
    {
        for (int waited = 0; m.renderJob_ != nullptr && waited < ms; waited += 20)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        return m.renderJob_ == nullptr;
    }

    /** Whether the menus and keys would offer command @p id now. */
    static bool active(MainComponent& m, int id)
    {
        juce::ApplicationCommandInfo info(id);
        m.getCommandInfo(id, info);
        return (info.flags & juce::ApplicationCommandInfo::isDisabled) == 0;
    }

    /** A key pressed with the app focused, as the keyboard does it: through
        the key mappings, to the first command that's enabled for it. The
        command runs from the message queue, so the queue is run too. */
    static bool press(MainComponent& m, const juce::KeyPress& key)
    {
        const bool used = m.commandManager_.getKeyMappings()->keyPressed(key, &m);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        return used;
    }

    /** Runs a command as the menus and the keyboard do - refused when it
        isn't enabled - but at once rather than from the message queue. */
    static bool run(MainComponent& m, int commandId) { return m.commandManager_.invokeDirectly(commandId, false); }

    /** The menu bar's menus, by name, and one of them as it would open. */
    static juce::StringArray menuBarNames(MainComponent& m) { return m.getMenuBarNames(); }
    static juce::PopupMenu   menu(MainComponent& m, int index) { return m.getMenuForIndex(index, {}); }

    static bool checkingForUpdates(MainComponent& m) { return m.updateFetcher_.busy(); }

    // For the marketing shots (MarketingShots.cpp).
    /** An edit to the document, as one undo step, and the app brought up to date with it. */
    template <typename Fn>
    static void editSong(MainComponent& m, const juce::String& label, Fn&& fn)
    {
        m.history_.edit(label.toStdString(), std::forward<Fn>(fn));
        m.refreshFromModel();
    }
    static void hideStatus(MainComponent& m)                      { m.status_.setVisible(false); }
    static void setFilesRoot(MainComponent& m, const juce::File& d)
    {
        m.fileBrowser_.setProjectRootFolder(d);
        m.fileBrowser_.showDirectory(d);
    }
    /** What the app's 30 Hz timer does, which a headless app never starts. */
    static void uiTick(MainComponent& m)                          { m.timerCallback(); }
    static void applyTheme(MainComponent& m)                      { m.applyTheme(); }
    static void analyse(MainComponent& m)                         { m.analyseSelection(); }
    static auto& diagnostics(MainComponent& m)                    { return m.diagnosticsPane_; }
    static void selectDiagnostic(MainComponent& m, const DiagnosticsPane::Row& row) { m.selectDiagnostic(row); }
    static auto& palette(MainComponent& m)                        { return m.palette_; }
    /** Normalize's Apply: the editor's selection, or the whole clip, to @p peak. */
    static void normalize(MainComponent& m, float peak)            { m.normalizeWithOptions(peak, false, false); }
    /** Runs @p transform over the editor's selection, as its edit buttons do. */
    static bool editSelection(MainComponent& m, const juce::String& label,
                              const std::function<void(std::vector<std::vector<float>>&, double)>& transform)
    {
        return m.editSelection(label, false, transform);
    }
};

struct AppFixture
{
    AppFixture();
    ~AppFixture();

    MainComponent& operator*() { return *app; }
    MainComponent* operator->() { return app.get(); }

    /** A stereo sine of @p seconds at 48 kHz, 24-bit, in the test's folder. */
    juce::File writeTone(const juce::String& name, double seconds) const;

    /** How long @p file is, in seconds, read as the app reads it. */
    static double secondsIn(const juce::File& file);

    juce::ScopedJuceInitialiser_GUI juceGui;
    juce::File                      folder;
    std::unique_ptr<MainComponent>  app;
};

} // namespace soundsplice
