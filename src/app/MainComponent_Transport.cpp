#include "MainComponentInternal.h"

#include "model/Timebase.h"

// Part of MainComponent (shared pieces in MainComponentInternal.h).
// The transport: position, tempo, time signature, looping and seeking.

namespace soundsplice
{
/** Changes the bar length. Structural document state, so it goes through the
    history like a track's colour rather than being a live tweak like tempo —
    a bar length is part of the piece, not a knob you ride while listening.

    Everything that measures bars has to follow: the engine's metronome and
    count-in, the loop region, and the tracks pane's grid. */
void MainComponent::setTimeSignature(int numerator, int denominator)
{
    if (numerator <= 0 || denominator <= 0)
        return;

    const auto& song = history_.current();
    if (song.timeSigNumerator == numerator && song.timeSigDenominator == denominator)
        return;

    history_.edit("Change time signature", [numerator, denominator](model::Song& s)
    {
        s.timeSigNumerator   = numerator;
        s.timeSigDenominator = denominator;
    });

    uiTempoMap_.setTimeSignature(numerator, denominator);
    post(Cmd::SetTimeSignature, (double) numerator, (double) denominator);

    updateTimeSignatureControls();
    updateLoopRegion();               // bars just changed length, so the loop did too
    arrangementView_.setSong(history_.current());

    showStatus("Time signature: " + juce::String(numerator) + "/" + juce::String(denominator));
}

/** Points the control at whatever the document says, without reporting it
    straight back as a user edit. */
void MainComponent::updateTimeSignatureControls()
{
    const auto& song = history_.current();

    for (int i = 0; i < kNumTimeSignatures; ++i)
    {
        if (kTimeSignatures[i].numerator == song.timeSigNumerator
            && kTimeSignatures[i].denominator == song.timeSigDenominator)
        {
            timeSigBox_.setSelectedId(i + 1, juce::dontSendNotification);
            return;
        }
    }

    // A signature loaded from a project that isn't in the list — show nothing
    // rather than a wrong one.
    timeSigBox_.setSelectedId(0, juce::dontSendNotification);
}

/** The beat the playhead is on, for the tempo controls. */
double MainComponent::playheadBeat() const
{
    return juce::jmax(0.0, uiTempoMap_.ppqFromSamples(engine_.playheadSamples()));
}

/** The tempo the tempo control shows and sets: the starting tempo, or the
    tempo change in force at the playhead. */
double MainComponent::tempoAtPlayhead() const
{
    const auto&  song = history_.current();
    const double at   = model::tempoedit::changeInForceAt(song, playheadBeat());
    const int    i    = model::tempoedit::changeAt(song, at);
    return i >= 0 ? song.tempoChanges[(size_t) i].bpm : song.bpm;
}

/** Sets the tempo in force at the playhead - the starting tempo, or the
    change the playhead is past - as one undoable edit. Audio tracks keep
    their clips and automation at the same time in seconds: see
    model::tempoedit. */
void MainComponent::setProjectTempo(double bpm)
{
    if (std::abs(tempoAtPlayhead() - bpm) < 1.0e-9)
        return;

    const double at = model::tempoedit::changeInForceAt(history_.current(), playheadBeat());
    history_.edit("Tempo", [at, bpm](model::Song& s) { model::tempoedit::setTempo(s, at, bpm); });
    afterTempoEdit();
}

/** Everything that follows a change to the tempo map. */
void MainComponent::afterTempoEdit()
{
    pushTempoMap();

    // Audio clips' beat positions just changed, so the engine's windows and
    // the panes showing them have to follow.
    syncEngineTracks();
    refreshAudioEditorForSelected();
    refreshAutomationPaneForSelected();
}

/** Adds or edits the tempo change at @p beat, asking for the tempo. */
void MainComponent::editTempoChangeAt(double beat)
{
    const auto& song     = history_.current();
    const int   existing = model::tempoedit::changeAt(song, beat);
    const double current = existing >= 0 ? song.tempoChanges[(size_t) existing].bpm
                                         : model::tempoedit::tempoAt(song, beat);


    dialog(existing >= 0 ? "Edit Tempo Change" : "Add Tempo Change",
           "Bar " + juce::String((int) std::round(beat / beatsPerBar()) + 1))
        .text("bpm", "Tempo (BPM):", juce::String(current, 2))
        .unsaved()
        .show("OK", [this, beat](const FormDialog::Values& v)
        {
            const double bpm = v.text("bpm").getDoubleValue();
            if (bpm < 10.0 || bpm > 999.0)
            {
                showError("A tempo between 10 and 999 BPM, please");
                return;
            }
            setTempoChangeAt(beat, bpm);
        });
}

/** Sets the tempo at @p beat to @p bpm, adding a change there if there isn't
    one: the Add or Edit Tempo Change dialog's OK. One undo step. */
void MainComponent::setTempoChangeAt(double beat, double bpm)
{
    history_.edit("Tempo change", [beat, bpm](model::Song& s) { model::tempoedit::setTempo(s, beat, bpm); });
    afterTempoEdit();
}

void MainComponent::removeTempoChangeAt(double beat)
{
    history_.edit("Remove tempo change", [beat](model::Song& s) { model::tempoedit::removeChange(s, beat); });
    afterTempoEdit();
}

void MainComponent::toggleTempoRamp(double beat)
{
    history_.edit("Tempo ramp", [beat](model::Song& s) { model::tempoedit::toggleRamp(s, beat); });
    afterTempoEdit();
}

void MainComponent::moveTempoChange(double from, double to)
{
    auto trial = history_.current();
    if (! model::tempoedit::moveChange(trial, from, to))
        return;
    history_.edit("Move tempo change", [from, to](model::Song& s) { model::tempoedit::moveChange(s, from, to); });
    afterTempoEdit();
}

/** Hands the tempo map to the engine and the UI's own map when it has
    changed, and refreshes everything that depends on where beats fall. */
void MainComponent::pushTempoMap()
{
    const auto& song = history_.current();

    const auto map = model::tempoedit::mapFor(song);
    if (map != pushedTempoMap_)
    {
        pushedTempoMap_ = map;
        uiTempoMap_.setTempoChanges(map);
        engine_.setTempoChanges(map);
    }

    // The loop region is a musical position, so where it lands in samples
    // changed with the tempo.
    updateLoopRegion();

    arrangementView_.setSong(song);
}

/** Moves the playhead to @p beat, clamped at zero. */
void MainComponent::seekToBeat(double beat)
{
    const double sampleRate = engine_.sampleRate() > 0.0 ? engine_.sampleRate() : 48000.0;
    uiTempoMap_.setSampleRate(sampleRate);
    post(Cmd::Seek, (double) uiTempoMap_.samplesFromPpq(juce::jmax(0.0, beat)));
}

void MainComponent::setPlaySpeed(double speed)
{
    speed = engine::Varispeed::clampSpeed(speed);
    engine_.setPlaySpeed(speed);

    if (std::abs(speed - 1.0) < 1.0e-6)
        showStatus("Playing at normal speed");
    else
        showStatus("Playing at " + juce::String(speed, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".")
                   + "x speed (not while recording)");
}

/** Steps the playhead by whole bars — what "previous/next frame" means in a
    DAW, where the musical unit is a bar rather than a video frame. */
void MainComponent::stepByBars(int bars)
{
    const double sampleRate = engine_.sampleRate() > 0.0 ? engine_.sampleRate() : 48000.0;
    uiTempoMap_.setSampleRate(sampleRate);

    const double current = uiTempoMap_.ppqFromSamples(engine_.playheadSamples());
    const double perBar  = juce::jmax(1.0, uiTempoMap_.quartersPerBar());

    // Snap to the bar line first, so stepping from mid-bar lands on a bar
    // rather than carrying the offset along.
    const double currentBar = std::floor(current / perBar + 1.0e-9);
    seekToBeat((currentBar + bars) * perBar);
}

/** The end of the song's content — the furthest point any clip reaches. Zero
    for an empty project, so "go to end" is simply "go to start" there. */
/** Stops the transport once it has played everything that was arranged.

    Without this the playhead runs on for ever past the last clip, playing
    silence — the arrangement has an end, so the transport should have one
    too. Looping is left alone: that is the case where running past the last
    clip is the whole point, and the engine wraps it in the audio thread.

    Checked on the UI timer rather than in the engine: 30Hz is a thirtieth of
    a second of overshoot on a transport that is playing silence by then, and
    it costs the audio thread nothing. */
void MainComponent::stopAtEndOfArrangement()
{
    if (! engine_.isPlaying() || loopButton.getToggleState() || audioTake_.running)
        return;

    const double end = songEndBeats();
    if (end <= 0.0)
        return; // nothing arranged: there is no end to stop at

    const double playhead = uiTempoMap_.ppqFromSamples(engine_.playheadSamples());
    if (playhead < end)
        return;

    post(Cmd::SetPlaying, 0.0);
    showStatus("Reached the end of the arrangement");
}

/** The arrangement's time selection and razor areas are Multitrack's: in
    the Waveform editor every edit is the open file's alone. */
bool MainComponent::arrangementSelectionApplies() const
{
    return activeWorkspace_ != layouts::Workspace::AudioEditing;
}

/** Switching between the Waveform editor and Multitrack switches what's
    edited and heard. Whatever was playing stops; the song engine goes
    silent for Waveform, which plays the open file alone, and Multitrack gets
    its mix back without the Waveform-only files; Multitrack's playhead is
    put back where it was, since the Waveform editor's cursor moves it; and
    each view shows its own selection - Multitrack has no lane for a
    Waveform file, and Waveform goes back to the file it showed last. */
void MainComponent::workspaceChanged(layouts::Workspace from)
{
    const bool toWaveform = activeWorkspace_ == layouts::Workspace::AudioEditing;
    juce::ignoreUnused(from);

    stopFilePlayback(false);
    if (engine_.isPlaying() && ! audioTake_.running)
        post(Cmd::SetPlaying, 0.0);

    syncEngineTracks(); // engineMutes follows the view

    const auto& song = history_.current();
    if (toWaveform)
    {
        sessionPlayheadBeat_ = playheadBeat();
        const auto* showing  = selectedAudioClip();
        const bool  waveformFile = showing != nullptr && song.tracks[(size_t) selectedTrackIndex_].waveformOnly;
        if (! waveformFile && lastWaveformClipId_ != 0 && app::OpenFiles::locate(song, lastWaveformClipId_).isValid())
            showOpenFile(lastWaveformClipId_);
        return;
    }

    if (selectedTrackIndex_ >= 0 && selectedTrackIndex_ < (int) song.tracks.size()
        && song.tracks[(size_t) selectedTrackIndex_].waveformOnly)
    {
        if (const auto* showing = selectedAudioClip())
            lastWaveformClipId_ = showing->id;

        int first = -1;
        for (int i = 0; i < (int) song.tracks.size() && first < 0; ++i)
            if (! song.tracks[(size_t) i].waveformOnly)
                first = i;
        if (first >= 0)
            selectTrackAndClip(first, -1);
    }
    seekToBeat(sessionPlayheadBeat_);
}

/** Whether the transport plays the open file rather than the song: in the
    Waveform view, with a file open in it. That view edits one file, and
    hearing everything else on the timeline under it - or nothing, when the
    clip sits later in the song than the playhead - isn't hearing the file. */
bool MainComponent::playsOpenFile() const
{
    return activeWorkspace_ == layouts::Workspace::AudioEditing && ! audioTake_.running
        && selectedAudioClip() != nullptr && ! audioEditor_.showsLiveTake();
}

/** Plays the open file from the cursor, or the selection, on its own; or,
    when it's already playing, pauses it where it is. */
void MainComponent::toggleFilePlayback()
{
    if (filePlayback_.active)
    {
        stopFilePlayback(false);
        return;
    }

    // The song playing under the Waveform view (started from Multitrack)
    // stops: the file is heard on its own.
    if (engine_.isPlaying())
        post(Cmd::SetPlaying, 0.0);

    const auto* clip = selectedAudioClip();
    ClipAudio   audio;
    if (clip == nullptr || ! openSelectedClipAudio(audio) || audio.window.isEmpty())
    {
        showError("Could not read that clip");
        return;
    }

    const double rate     = audio.sequence.sampleRate > 0.0 ? audio.sequence.sampleRate : 48000.0;
    const double length   = (double) audio.window.length() / rate;
    const auto   range    = audioEditor_.selection();
    double       from     = range.isEmpty() ? audioEditor_.cursorSeconds() : range.startSeconds;
    double       to       = range.isEmpty() ? length : juce::jmin(length, range.endSeconds);
    if (from >= length - 1.0e-6)
        from = 0.0; // at the end: play it again, rather than nothing
    to = juce::jmax(from, to);

    // Held in memory while it plays: a long file plays its first stretch.
    const bool cut = to - from > kFilePlaybackMaxSeconds;
    to = juce::jmin(to, from + kFilePlaybackMaxSeconds);

    const int  first    = (int) std::llround(from * rate);
    const int  last     = (int) std::llround(to * rate);
    const auto channels = readClipAudio(audio, first, last);
    if (channels.empty() || last <= first)
    {
        showError("Could not read " + audio.file.getFileName());
        return;
    }

    const int count = (int) channels.front().size();
    juce::AudioBuffer<float> block((int) channels.size(), count);
    for (int ch = 0; ch < block.getNumChannels(); ++ch)
        std::copy(channels[(size_t) ch].begin(), channels[(size_t) ch].end(), block.getWritePointer(ch));
    // At the level the waveform is drawn at; a file of more than two
    // channels folded down to the two speakers it's heard on.
    block.applyGain(juce::Decibels::decibelsToGain(clip->gainDb));

    engine_.startAudition(block, rate, selectedClipLayout(block.getNumChannels()));
    filePlayback_ = { true, clip->id, from, from + (double) count / rate, rate };
    audioEditor_.setPlaybackState(true, from);
    if (cut)
        showStatus("Playing the first " + juce::String((int) (kFilePlaybackMaxSeconds / 60.0))
                   + " minutes from the cursor");
}

/** Stops the open file playing. Paused, the cursor stays where it got to,
    as the song's transport leaves its playhead; played out, it goes back to
    where playing started, so play plays the same stretch again. */
void MainComponent::stopFilePlayback(bool backToStart)
{
    if (! filePlayback_.active)
        return;

    const double at = backToStart ? filePlayback_.fromSeconds : filePlaybackSeconds();
    engine_.stopAudition();
    filePlayback_.active = false;

    // The cursor is the song's playhead seen from the clip (one timeline;
    // see onSeekRequested), so it's put there by moving that.
    if (const auto* clip = selectedAudioClip(); clip != nullptr && clip->id == filePlayback_.clipId)
        seekToBeat(songBeatForClipSeconds(at));
    audioEditor_.setPlaybackState(false, at);
}

/** Where the open file is playing, or the cursor when it isn't, in seconds
    into the clip. */
double MainComponent::filePlaybackSeconds() const
{
    if (! filePlayback_.active)
        return audioEditor_.cursorSeconds();
    return juce::jmin(filePlayback_.toSeconds,
                      filePlayback_.fromSeconds + engine_.auditionPositionSamples() / filePlayback_.sampleRate);
}

/** The UI timer's half of file playback: the editor's playhead follows it,
    and it ends when the audio does, or when the clip it was playing is no
    longer the one on show. */
void MainComponent::followFilePlayback()
{
    const auto* clip = selectedAudioClip();
    if (clip == nullptr || clip->id != filePlayback_.clipId)
    {
        engine_.stopAudition();
        filePlayback_.active = false;
        return;
    }

    if (! engine_.isAuditioning())
    {
        stopFilePlayback(true);
        return;
    }

    audioEditor_.setPlaybackState(true, filePlaybackSeconds());
}

double MainComponent::songEndBeats() const
{
    double end = 0.0;
    // The arrangement's: a file open only in the Waveform editor isn't in it.
    for (const auto& track : history_.current().tracks)
        if (! track.waveformOnly)
            for (const auto& clip : track.clips)
            end = juce::jmax(end, clip.startBeats + clip.lengthBeats);
    return end;
}

/** The loop runs over the time selection when there is one, so the part
    being worked on plays round and round as it does in Audacity; otherwise
    over what has actually been arranged, rounded up to a bar.

    It used to be a hardcoded four bars whatever the song contained, so
    arranging anything longer than that silently looped only its opening —
    and arranging less looped several bars of nothing. */
void MainComponent::updateLoopRegion()
{
    const double sampleRate = engine_.sampleRate();
    if (sampleRate <= 0.0)
        return;

    uiTempoMap_.setSampleRate(sampleRate);

    const bool   selected = ! timeSelection_.isEmpty();
    const double from     = selected ? timeSelection_.startBeats : 0.0;
    const double to       = selected ? timeSelection_.endBeats : loopEndBeats();

    // Through the map, not a multiplication: a loop edge is a musical
    // position, and where it falls in samples depends on every tempo before it.
    post(Cmd::SetLoopRegion, (double) uiTempoMap_.samplesFromPpq(from), (double) uiTempoMap_.samplesFromPpq(to));
}

/** Where the arrangement ends, rounded up to a whole bar — an empty song
    still gets one bar, so the loop is never zero-length. */
double MainComponent::loopEndBeats() const
{
    return engine::loopEndForContent(songEndBeats(), juce::jmax(1.0, uiTempoMap_.quartersPerBar()));
}

} // namespace soundsplice
