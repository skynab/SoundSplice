#include "MainComponentInternal.h"

#include "CommandTable.h"
#include "LicencesDialog.h"
#include "model/Templates.h"
#include "model/Markers.h"

// Part of MainComponent (shared pieces in MainComponentInternal.h).
// Commands: what each one does and when it's available, and the menu bar built
// from them. The commands themselves are listed in CommandTable.h.

namespace soundsplice
{
juce::ApplicationCommandTarget* MainComponent::getNextCommandTarget()
{
    return nullptr; // MainComponent handles every command itself
}

void MainComponent::getAllCommands(juce::Array<juce::CommandID>& ids)
{
    for (const auto& definition : commands::all())
        ids.add(definition.id);
}

/** A command's name, shortcuts and, from the document, whether it can be used
    right now. The menus and the keyboard both ask this, so a shortcut can't
    act while its menu item is greyed out, or the reverse. */
void MainComponent::getCommandInfo(juce::CommandID commandID, juce::ApplicationCommandInfo& info)
{
    const auto* definition = commands::find(commandID);
    if (definition == nullptr)
        return;

    info.setInfo(definition->name, definition->description, definition->category, 0);
    for (const auto& key : definition->keys)
        info.addDefaultKeypress(key.getKeyCode(), key.getModifiers());

    const bool hasAudio     = selectedAudioClip() != nullptr;
    const bool hasSelection = hasAudio && ! audioEditor_.selection().isEmpty();

    // Cut, copy and paste act on audio only while the Audio pane is in front:
    // they share cmd+X/C/V with the note commands, and this is what hands the
    // keys back to those everywhere else (see CommandTable.h).
    const bool audioInFront = hasAudio && workspace_.isPanelActive("Audio");

    // The arrangement's selections act only in Multitrack: in the Waveform
    // editor every edit is the open file's.
    const bool timeSel  = arrangementSelectionApplies() && ! timeSelection_.isEmpty();
    const bool rangeSel = arrangementSelectionApplies() && timeSelection_.hasTracks();
    const bool razorSel = arrangementSelectionApplies() && ! razorAreas_.empty();

    switch (commandID)
    {
        // The Waveform editor's file, while it's in front with one open.
        case commands::saveFile:
        case commands::saveFileAs:
            info.setActive(activeWorkspace_ == layouts::Workspace::AudioEditing && hasAudio);
            break;

        case commands::saveProject:
            info.setActive(hasUnsavedChanges() || projectFile_ == juce::File{});
            break;

        case commands::exportTranscript:
            info.setActive(! model::textedit::wordsOn(history_.current(), selectedTrackIndex_).empty());
            break;

        case commands::binauralMonitoring:
            info.setTicked(engine_.binauralMonitoring());
            break;

        case commands::followSystemOutput:
            info.setTicked(followSystemOutput_);
            break;

        case commands::compareReference:
            info.setActive(referenceName_.isNotEmpty());
            info.setTicked(engine_.reference().mode() != engine::ReferenceAB::Off);
            break;

        case commands::switchAB:
            info.setActive(engine_.reference().mode() != engine::ReferenceAB::Off);
            info.setTicked(engine_.reference().mode() == engine::ReferenceAB::B);
            break;

        case commands::recordMacro:
            info.shortName = recordingMacro_ ? "Stop Recording Macro" : "Record Macro";
            info.setTicked(recordingMacro_.has_value());
            info.setActive(! runningMacro_);
            break;

        case commands::runMacroOnFiles:
            info.setActive(std::any_of(macros_.begin(), macros_.end(), [](const macros::Macro& m)
                                       { return ! m.steps.empty() && macros::effectsOnly(m).has_value(); }));
            break;

        case commands::punchRecording:
            info.setTicked(settings_.getBoolValue("punchRecording", false));
            break;

        case commands::keepRecentInput:
            info.setTicked(engine_.retroactiveSeconds() > 0.0);
            break;

        case commands::saveRecentInput:
            info.setActive(engine_.retroactiveSeconds() > 0.0 && ! audioTake_.running);
            break;

        case commands::appendRecord:
            info.setActive(! audioTake_.running);
            break;

        case commands::measureLatency:
            info.setActive(! audioTake_.running && ! engine_.isMeasuringLatency());
            break;

        case commands::soundActivatedRecording:
            info.setTicked(settings_.getBoolValue("soundActivated", false));
            break;

        case commands::timerRecord:
            info.setTicked(timerRecord_.isPending());
            break;

        // "Undo Delete track" rather than a bare "Undo": every edit already
        // records what it was.
        case commands::undo:
            info.shortName = withAction("Undo", history_.canUndo(), history_.undoLabel());
            info.setActive(history_.canUndo());
            break;

        case commands::redo:
            info.shortName = withAction("Redo", history_.canRedo(), history_.redoLabel());
            info.setActive(history_.canRedo());
            break;

        // A time selection in the arrangement counts too: these act on it
        // first (see perform).
        // Razor areas too, before either.
        case commands::cutAudio:
        case commands::copyAudio:
            info.setActive((audioInFront && hasSelection) || timeSel || razorSel);
            break;

        case commands::pasteAudio:
            info.setActive((audioInFront && ! audioClipboard_.empty())
                           || (rangeSel && ! rangeClipboard_.isEmpty())
                           || (razorClipboardIsLatest_ && ! razorClipboard_.isEmpty() && (razorSel || rangeSel)));
            break;

        // Delete Audio shares the bare delete key with Delete Selected Clip,
        // so the editor's selection counts only while the Audio pane is in
        // front: a selection left behind in a hidden editor mustn't turn the
        // key from "remove this clip" into "cut a hole in it".
        case commands::deleteAudio:
            info.setActive((audioInFront && hasSelection) || timeSel || razorSel);
            break;

        case commands::silenceAudio:
            info.setActive(hasSelection || timeSel || razorSel);
            break;

        case commands::applyEffects:
            info.setActive(hasSelection || timeSel);
            break;

        case commands::trimToSelection:
        case commands::splitAtCursor:
        case commands::fadeIn:
        case commands::fadeOut:
        case commands::reverseAudio:
            info.setActive(hasSelection);
            break;

        case commands::pasteClip:
            info.setActive(! clipClipboard_.empty());
            break;

        case commands::pasteTrack:
            info.setActive(trackClipboard_.has_value());
            break;

        // Clips and tracks are Multitrack's: in the Waveform editor the bare
        // delete key only ever deletes the selected audio, and a file is
        // closed from Open Files rather than deleted from under the editor.
        case commands::deleteClip:
        case commands::deleteSelectedClip:
            info.setActive(hasSelectedClip() && arrangementSelectionApplies());
            break;

        case commands::splitAtPlayhead:
        case commands::joinClips:
        case commands::closeGaps:
        case commands::detachAtSilences:
            info.setActive(! arrangementEditTracks().empty());
            break;

        case commands::duplicateSelection:
        case commands::crossfadeClips:
        case commands::crossfadeTracks:
        case commands::truncateSilence:
        case commands::repeatSelection:
        case commands::autoDuck:
            info.setActive(! timeSelection_.isEmpty());
            break;

        case commands::findZeroCrossings:
            info.setActive(timeSelection_.hasTracks());
            break;

        case commands::mixAndRender:
            info.setActive(renderJob_ == nullptr && ! arrangementEditTracks().empty());
            break;

        case commands::ambisonicChannels:
        {
            const auto* clip = selectedAudioClip();
            info.setActive(clip != nullptr && engine::speakers::ambisonicOrderFor(selectedClipChannels()) > 0);
            info.setTicked(clip != nullptr && clip->ambisonic);
            break;
        }

        case commands::splitStereoToMono:
        case commands::swapChannels:
        {
            const auto& tracks = history_.current().tracks;
            info.setActive(selectedTrackIndex_ >= 0 && selectedTrackIndex_ < (int) tracks.size()
                           && tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Audio);
            break;
        }

        case commands::resampleTrack:
        {
            const auto& tracks = history_.current().tracks;
            info.setActive(renderJob_ == nullptr && selectedTrackIndex_ >= 0 && selectedTrackIndex_ < (int) tracks.size()
                           && tracks[(size_t) selectedTrackIndex_].type == model::TrackType::Audio);
            break;
        }

        case commands::generateTone:
        case commands::generateChirp:
        case commands::generateNoise:
        case commands::generateSilence:
        case commands::generateDtmf:
        case commands::generatePluck:
        case commands::generateRoomTone:
        case commands::generateRhythm:
            info.setActive(renderJob_ == nullptr);
            break;

        case commands::contrast:
            info.setActive(selectedAudioClip() != nullptr && contrastBackgroundDb_.has_value());
            break;

        case commands::matchEq:
            info.setActive(renderJob_ == nullptr && selectedAudioClip() != nullptr && matchEqReference_.has_value());
            break;

        case commands::separateStems:
            info.setActive(canSeparateStems());
            break;

        case commands::captureRoomTone:
        case commands::vocalReduction:
        case commands::slidingStretch:
        case commands::pitchCorrection:
        case commands::detectPitch:
        case commands::adaptiveNoiseReduction:
        case commands::speechEnhancement:
        case commands::decrackle:
        case commands::dereverb:
        case commands::plotSpectrum:
        case commands::amplitudeStatistics:
        case commands::findClipping:
        case commands::labelSounds:
        case commands::beatFinder:
        case commands::contrastBackground:
        case commands::measureLoudness:
        case commands::normalizeLoudness:
        case commands::normalizePeak:
        case commands::matchEqReference:
        case commands::changeTempo:
        case commands::paulstretch:
            info.setActive(renderJob_ == nullptr && selectedAudioClip() != nullptr);
            break;

        case commands::makeStereoTrack:
        {
            const auto& tracks = history_.current().tracks;
            const int   index  = selectedTrackIndex_;
            info.setActive(renderJob_ == nullptr && index >= 0 && index + 1 < (int) tracks.size()
                           && tracks[(size_t) index].type == model::TrackType::Audio
                           && tracks[(size_t) index + 1].type == model::TrackType::Audio);
            break;
        }

        // The last track isn't deletable: a song with none has no pane that
        // can do anything, and no obvious way back.
        case commands::deleteTrack:
            info.setActive(trackCount() > 1 && arrangementSelectionApplies());
            break;

        case commands::addMarkerFromSelection:
            info.setActive(hasSelection);
            break;

        case commands::previousMarker:
            info.setActive(model::previousMarkerStart(history_.current(), playheadBeat()).has_value());
            break;

        case commands::nextMarker:
            info.setActive(model::nextMarkerStart(history_.current(), playheadBeat()).has_value());
            break;

        case commands::exportMarkers:
        case commands::deleteAllMarkers:
            info.setActive(! history_.current().markers.empty());
            break;

        case commands::timeFormatBarsBeats:
            info.setTicked(timeDisplay_.format == app::TimeFormat::BarsBeats);
            break;

        case commands::timeFormatMinutesSeconds:
            info.setTicked(timeDisplay_.format == app::TimeFormat::MinutesSeconds);
            break;

        case commands::timeFormatSamples:
            info.setTicked(timeDisplay_.format == app::TimeFormat::Samples);
            break;

        case commands::timeFormatTimecode:
            info.setTicked(timeDisplay_.format == app::TimeFormat::Timecode);
            break;

        case commands::timecode24:
            info.setTicked(timeDisplay_.fps == 24);
            break;

        case commands::timecode25:
            info.setTicked(timeDisplay_.fps == 25);
            break;

        case commands::timecode30:
            info.setTicked(timeDisplay_.fps == 30);
            break;

        case commands::zoomIn:
            info.setActive(arrangementView_.canZoomIn());
            break;

        case commands::zoomOut:
            info.setActive(arrangementView_.canZoomOut());
            break;

        case commands::zoomToSelection:
            info.setActive(! timeSelection_.isEmpty());
            break;

        case commands::snapToGrid:
            info.setTicked(arrangementView_.snapsToGrid());
            break;

        case commands::snapToMarkers:
            info.setTicked(arrangementView_.snapsToMarkers());
            break;

        case commands::snapToClipEdges:
            info.setTicked(arrangementView_.snapsToClipEdges());
            break;

        case commands::autoCrossfades:
            info.setTicked(autoCrossfades_);
            break;

        case commands::showClipEnvelopes:
            info.setTicked(arrangementView_.showsEnvelopes());
            break;

        case commands::showTakeLanes:
            info.setTicked(arrangementView_.showsTakeLanes());
            break;

        case commands::trackSpectrograms:
            info.setTicked(arrangementView_.showsSpectrograms());
            break;

        case commands::waveformDbScale:
            info.setTicked(audioEditor_.showsDbScale());
            break;

        case commands::spectrogramView:
            info.setTicked(audioEditor_.showsSpectrogram() && ! audioEditor_.showsSplitView());
            break;

        case commands::spectrogramSplit:
            info.setTicked(audioEditor_.showsSpectrogram() && audioEditor_.showsSplitView());
            break;

        case commands::spectrogramLog:
            info.setTicked(audioEditor_.spectrogramScale() == spectrogramimage::Scale::Logarithmic);
            break;
        case commands::spectrogramLinear:
            info.setTicked(audioEditor_.spectrogramScale() == spectrogramimage::Scale::Linear);
            break;
        case commands::spectrogramMel:
            info.setTicked(audioEditor_.spectrogramScale() == spectrogramimage::Scale::Mel);
            break;

        case commands::spectralDelete:
        case commands::spectralGain:
        case commands::spectralRepair:
            info.setActive(audioEditor_.frequencyBand().has_value() || audioEditor_.spectralBrush().has_value());
            break;

        case commands::spectralEq:
        case commands::spectralShelf:
        case commands::spectralClipEdit:
            info.setActive(audioEditor_.frequencyBand().has_value());
            break;

        case commands::spectralClipEditsRemove:
            info.setActive(selectedAudioClip() != nullptr && ! selectedAudioClip()->spectralEdits.empty());
            break;

        case commands::nextOpenFile:
        case commands::previousOpenFile:
            info.setActive(! openFiles_.isEmpty());
            break;

        case commands::closeOpenFile:
        {
            const auto* clip = selectedAudioClip();
            info.setActive(clip != nullptr && openFiles_.contains(clip->id));
            break;
        }

        case commands::closeAllOpenFiles:
            info.setActive(! openFiles_.isEmpty());
            break;

        case commands::checkForUpdates:
            info.setActive(! updateFetcher_.busy());
            break;

        case commands::crashReports:
            info.setActive(! app::crashreports::reports(app::crashReportsFolder()).isEmpty());
            break;

        default:
            break;
    }
}

bool MainComponent::perform(const juce::ApplicationCommandTarget::InvocationInfo& invocation)
{
    const bool fromKeyPress =
        invocation.invocationMethod == juce::ApplicationCommandTarget::InvocationInfo::fromKeyPress;

    switch (invocation.commandID)
    {
        case commands::newProject:       newProject(); break;
        case commands::openProject:      openProject(); break;
        case commands::saveFile:         saveOpenFile(false); break;
        case commands::saveFileAs:       saveOpenFile(true); break;
        case commands::saveProject:      saveProject(); break;
        case commands::saveProjectAs:    saveProjectAs(); break;
        case commands::previewAudioFile: chooseFile(); break; // preview only - see chooseFile
        case commands::importAudio:      importAudioToNewTrack(); break;
        case commands::importRawData:    importRawDataDialog(); break;
        // In the Waveform editor, the open file; in Multitrack, the mix.
        case commands::exportAudio:
            if (activeWorkspace_ == layouts::Workspace::AudioEditing)
                exportOpenFile();
            else
                exportAudioDialog();
            break;
        case commands::setProjectRoot:   setProjectRootFolderDialog(); break;
        case commands::audioSettings:    showAudioSettings(); break;
        case commands::recordingLatency: showRecordingLatencyDialog(); break;
        case commands::measureLatency:   measureRecordingLatency(); break;
        case commands::pluginManager:    showPluginManager(); break;
        case commands::batchProcess:     startBatchProcess(); break;
        case commands::commandPalette:   showCommandPalette(); break;
        case commands::keyboardShortcuts: showKeyboardShortcuts(); break;
        case commands::aboutApp:         showAbout(); break;
        case commands::checkForUpdates:  checkForUpdates(); break;
        case commands::releaseNotes:     juce::URL(homepageUrl() + "/releases").launchInDefaultBrowser(); break;
        case commands::reportProblem:    juce::URL(homepageUrl() + "/issues/new").launchInDefaultBrowser(); break;
        case commands::crashReports:     showCrashReports(); break;
        case commands::thirdPartyLicences: showLicences(); break;
        case commands::recordMacro:      toggleMacroRecording(); break;
        case commands::manageMacros:     showMacros(); break;
        case commands::runMacroOnFiles:  chooseMacroForFiles(); break;
        case commands::runScript:        chooseScriptToRun(); break;
        case commands::saveAsTemplate:   saveAsTemplate(); break;
        case commands::preferences:      showPreferences(); break;
        case commands::previousTrack:    selectAdjacentTrack(-1); break;
        case commands::nextTrack:        selectAdjacentTrack(1); break;
        case commands::previousClip:     selectAdjacentClip(-1); break;
        case commands::nextClip:         selectAdjacentClip(1); break;
        case commands::nudgeClipEarlier: nudgeSelectedClip(-1.0); break;
        case commands::nudgeClipLater:   nudgeSelectedClip(1.0); break;
        case commands::selectionStartAtPlayhead: setSelectionEdgeAtPlayhead(true); break;
        case commands::selectionEndAtPlayhead:   setSelectionEdgeAtPlayhead(false); break;
        case commands::whereAmI:         announceWhereAmI(); break;
        case commands::projectInfo:      showProjectInfo(); break;
        case commands::exportCdImage:    exportCdImage(); break;
        case commands::exportTranscript: exportTranscript(); break;
        case commands::renderQueue:      showRenderQueue(); break;
        case commands::loadReference:    loadReferenceTrack(); break;
        case commands::compareReference: setReferenceComparing(engine_.reference().mode() == engine::ReferenceAB::Off); break;
        case commands::switchAB:         switchReferenceAB(); break;
        case commands::showHistory:
            if (workspace_.isPanelOpen("History"))
                workspace_.revealPanel("History");
            else
                togglePanel(panelMenuIndex("History"));
            refreshHistoryPane(true);
            break;
        case commands::loadVideo:        loadVideo(); break;
        case commands::transcribe:
            if (workspace_.isPanelOpen("Transcript"))
                workspace_.revealPanel("Transcript");
            else
                togglePanel(panelMenuIndex("Transcript"));
            transcribeSelectedTrack();
            break;
        case commands::checkDelivery:
            if (workspace_.isPanelOpen("Delivery"))
                workspace_.revealPanel("Delivery");
            else
                togglePanel(panelMenuIndex("Delivery"));
            runDeliveryCheck(deliveryPane_.specIndex());
            break;
        case commands::recordingFormat:  showRecordingFormatDialog(); break;

        case commands::keepRecentInput:
        {
            const bool on = engine_.retroactiveSeconds() <= 0.0;
            engine_.setRetroactiveSeconds(on ? kRecentInputSeconds : 0.0);
            settings_.setValue("keepRecentInput", on);
            settings_.saveIfNeeded();
            showStatus(on ? "Keeping the last two minutes of input while playing - Transport > Save Recent Input keeps it"
                          : "No longer keeping recent input");
            break;
        }

        case commands::saveRecentInput: saveRecentInput(); break;

        case commands::punchRecording:
        {
            const bool on = ! settings_.getBoolValue("punchRecording", false);
            settings_.setValue("punchRecording", on);
            settings_.saveIfNeeded();
            showStatus(on ? "Punch recording: a take replaces what's in the time selection, and only that"
                          : "Punch recording off");
            break;
        }

        case commands::binauralMonitoring:
        {
            const bool on = ! engine_.binauralMonitoring();
            engine_.setBinauralMonitoring(on);
            settings_.setValue("binauralMonitoring", on ? "1" : "0");
            settings_.saveIfNeeded();
            commandManager_.commandStatusChanged();
            showStatus(on ? "Listening on headphones: a mix wider than stereo is heard binaurally"
                          : "Listening on speakers: a mix wider than stereo is heard folded down");
            break;
        }

        case commands::followSystemOutput:
            followSystemOutput_ = ! followSystemOutput_;
            settings_.setValue("followSystemOutput", followSystemOutput_ ? "1" : "0");
            settings_.saveIfNeeded();
            if (followSystemOutput_)
                followSystemOutputIfEnabled();
            showStatus(followSystemOutput_ ? "Following the system output device"
                                           : "Staying on the selected output device");
            break;

        case commands::undo:
        case commands::redo:
        {
            const bool undoing = invocation.commandID == commands::undo;
            const auto action  = undoing ? history_.undoLabel() : history_.redoLabel();
            const bool did     = undoing ? history_.canUndo() : history_.canRedo();

            if (undoing)
                history_.undo();
            else
                history_.redo();

            refreshFromModel();

            // The menu named the action; a keystroke has to say it some other
            // way, or undo is a silent jump the user has to work out.
            if (did && fromKeyPress)
                showStatus(withAction(undoing ? "Undo" : "Redo", true, action));
            break;
        }

        // A time selection in the arrangement, when there is one, before the
        // audio editor's own selection.
        case commands::cutAudio:        if (! editTimeSelection("Cut", true, true, true)) cutAudioSelection(); break;
        case commands::copyAudio:       if (! editTimeSelection("Copy", true, false, false)) copyAudioSelection(); break;
        case commands::pasteAudio:      if (! pasteAtTimeSelection()) pasteAudioAtSelection(); break;
        case commands::deleteAudio:     if (! editTimeSelection("Delete", false, true, true)) deleteAudioSelection(); break;
        case commands::trimToSelection: trimToAudioSelection(); break;
        case commands::splitAtCursor:   splitClipAtSelection(); break;
        case commands::silenceAudio:    if (! editTimeSelection("Silence", false, true, false)) silenceAudioSelection(); break;
        case commands::fadeIn:          fadeInAudioSelection(); break;
        case commands::fadeOut:         fadeOutAudioSelection(); break;
        case commands::reverseAudio:    reverseAudioSelection(); break;
        case commands::studioFadeOut:   studioFadeOutAudioSelection(); break;
        case commands::repairAudio:     repairAudioSelection(); break;
        case commands::clickRemoval:    showClickRemovalDialog(); break;
        case commands::vocalReduction:  showVocalReductionDialog(); break;
        case commands::separateStems:   separateSelectedTrackStems(); break;
        case commands::slidingStretch:  showSlidingStretchDialog(); break;
        case commands::pitchCorrection: showPitchCorrectionDialog(); break;
        case commands::detectPitch:     detectPitch(); break;
        case commands::adaptiveNoiseReduction: showAdaptiveNoiseReductionDialog(); break;
        case commands::speechEnhancement: showSpeechEnhancementDialog(); break;
        case commands::decrackle:       showDecrackleDialog(); break;
        case commands::dereverb:        showDereverbDialog(); break;
        case commands::clipFix:         showClipFixDialog(); break;
        case commands::humRemoval:      showHumRemovalDialog(); break;
        case commands::spectralDelete:  scaleSpectralSelection("Spectral delete", 0.0f); break;
        case commands::spectralGain:    showSpectralGainDialog(); break;
        case commands::spectralRepair:  repairSpectralSelection(); break;
        case commands::spectralEq:      showSpectralEqDialog(); break;
        case commands::spectralShelf:   showSpectralShelfDialog(); break;
        case commands::spectralClipEdit:        showSpectralClipEditDialog(); break;
        case commands::spectralClipEditsRemove: removeSpectralClipEdits(); break;
        case commands::crossfadeClips:  crossfadeClipsInSelection(); break;
        case commands::crossfadeTracks: showCrossfadeTracksDialog(); break;
        case commands::truncateSilence: showTruncateSilenceDialog(); break;
        case commands::autoDuck:        showAutoDuckDialog(); break;
        case commands::repeatSelection: showRepeatDialog(); break;
        case commands::changeTempo:     showChangeTempoDialog(); break;
        case commands::paulstretch:     showPaulstretchDialog(); break;
        case commands::applyEffects:    showApplyEffectsDialog(); break;
        case commands::copyClip:        copyClip(); break;
        case commands::pasteClip:       pasteClip(); break;
        case commands::duplicateClip:   duplicateClip(); break;
        case commands::splitAtPlayhead: splitClipsAtPlayhead(); break;
        case commands::joinClips:       joinArrangementClips(); break;
        case commands::closeGaps:       closeArrangementGaps(); break;
        case commands::duplicateSelection: duplicateTimeSelection(); break;
        case commands::detachAtSilences: showDetachAtSilencesDialog(); break;
        case commands::findZeroCrossings: snapTimeSelectionToZeroCrossings(); break;

        case commands::deleteClip:
        case commands::deleteSelectedClip:
            deleteSelectedClip();
            break;

        case commands::copyTrack:       copyTrack(); break;
        case commands::pasteTrack:      pasteTrack(); break;
        case commands::duplicateTrack:  duplicateTrackAt(selectedTrackIndex_); break;
        case commands::addBusTrack:     addBusTrack(); break;
        case commands::splitStereoToMono: splitSelectedTrackToMono(); break;
        case commands::swapChannels:    swapSelectedTrackChannels(); break;
        case commands::ambisonicChannels: toggleSelectedClipAmbisonic(); break;
        case commands::makeStereoTrack: makeStereoTrack(); break;
        case commands::measureLoudness: measureLoudnessOfSelection(); break;
        case commands::plotSpectrum:    analyseSelection(); break;
        case commands::amplitudeStatistics: showAmplitudeStatistics(); break;
        case commands::findClipping:    findClipping(); break;
        case commands::labelSounds:     showLabelSoundsDialog(); break;
        case commands::beatFinder:      showBeatFinderDialog(); break;
        case commands::contrastBackground: setContrastBackground(); break;
        case commands::contrast:        measureContrast(); break;
        case commands::generateTone:    showGenerateDialog(engine::GeneratorKind::Tone); break;
        case commands::generateChirp:   showGenerateDialog(engine::GeneratorKind::Chirp); break;
        case commands::generateNoise:   showGenerateDialog(engine::GeneratorKind::Noise); break;
        case commands::generateSilence: showGenerateDialog(engine::GeneratorKind::Silence); break;
        case commands::generateDtmf:    showGenerateDialog(engine::GeneratorKind::Dtmf); break;
        case commands::generateRhythm:  showGenerateDialog(engine::GeneratorKind::Rhythm); break;
        case commands::generatePluck:   showGenerateDialog(engine::GeneratorKind::Pluck); break;
        case commands::generateRoomTone: showGenerateDialog(engine::GeneratorKind::RoomTone); break;
        case commands::captureRoomTone: captureRoomTone(); break;
        case commands::normalizeLoudness: showNormalizeLoudnessDialog(); break;
        case commands::matchLoudness:     showMatchLoudnessDialog(); break;
        case commands::diagnostics:       runDiagnostics(); break;
        case commands::normalizePeak:   showNormalizeDialog(); break;
        case commands::matchEqReference:  setMatchEqReference(); break;
        case commands::matchEq:           matchEqToReference(); break;
        case commands::resampleTrack:   showResampleTrackDialog(); break;
        case commands::mixAndRender:    mixAndRenderToNewTrack(); break;
        case commands::renameTrack:     renameSelectedTrack(); break;
        case commands::deleteTrack:     deleteSelectedTrack(); break;

        // Transport commands press the buttons rather than repeating what
        // they do: the button stays the one definition of the action, and it
        // visibly reacts, where pressing space and seeing nothing move on
        // screen reads as a dropped keystroke.
        case commands::playPause:     playPauseButton.triggerClick(); break;
        case commands::playFaster:      setPlaySpeed(engine::Varispeed::steppedSpeed(engine_.playSpeed(), 1)); break;
        case commands::playSlower:      setPlaySpeed(engine::Varispeed::steppedSpeed(engine_.playSpeed(), -1)); break;
        case commands::playNormalSpeed: setPlaySpeed(1.0); break;
        case commands::goToStart:     firstFrameButton.triggerClick(); break;
        case commands::goToEnd:       lastFrameButton.triggerClick(); break;
        case commands::backOneBar:    previousFrameButton.triggerClick(); break;
        case commands::forwardOneBar: nextFrameButton.triggerClick(); break;
        case commands::record:        recordButton.triggerClick(); break;
        case commands::appendRecord:  recordAtEndOfTrack(); break;
        case commands::soundActivatedRecording: showSoundActivatedDialog(); break;
        case commands::timerRecord:   showTimerRecordDialog(); break;
        case commands::loop:          loopButton.triggerClick(); break;

        case commands::addMarker:              addMarkerAtPlayhead(); break;
        case commands::addMarkerFromSelection: addMarkerFromAudioSelection(); break;
        case commands::previousMarker:         jumpToMarker(false); break;
        case commands::nextMarker:             jumpToMarker(true); break;
        case commands::importMarkers:          importMarkersDialog(); break;
        case commands::exportMarkers:          exportMarkersDialog(); break;
        case commands::deleteAllMarkers:       deleteAllMarkers(); break;

        // A preference, not an edit: it changes what time is counted in, not
        // the song, so it's saved with the app settings and isn't undoable.
        case commands::timeFormatBarsBeats:
        case commands::timeFormatMinutesSeconds:
        case commands::timeFormatSamples:
        case commands::timeFormatTimecode:
        {
            const auto id = invocation.commandID;
            timeDisplay_.format = id == commands::timeFormatMinutesSeconds ? app::TimeFormat::MinutesSeconds
                                : id == commands::timeFormatSamples        ? app::TimeFormat::Samples
                                : id == commands::timeFormatTimecode       ? app::TimeFormat::Timecode
                                                                           : app::TimeFormat::BarsBeats;
            arrangementView_.setTimeDisplay(timeDisplay_);
            settings_.setValue("timeFormat", (int) timeDisplay_.format);
            settings_.saveIfNeeded();
            break;
        }

        case commands::timecode24:
        case commands::timecode25:
        case commands::timecode30:
            timeDisplay_.fps = invocation.commandID == commands::timecode24 ? 24
                             : invocation.commandID == commands::timecode25 ? 25
                                                                             : 30;
            arrangementView_.setTimeDisplay(timeDisplay_);
            settings_.setValue("timecodeFps", timeDisplay_.fps);
            settings_.saveIfNeeded();
            break;

        case commands::zoomIn:  setTimelineZoom(arrangementView_.zoom() * 1.25f); break;
        case commands::zoomOut: setTimelineZoom(arrangementView_.zoom() / 1.25f); break;
        case commands::zoomToSelection: zoomToTimeSelection(); break;
        case commands::fitProject:      fitProjectInView(); break;
        case commands::fitVertically:   fitTracksVertically(); break;

        case commands::snapToGrid:
        {
            const bool snap = ! arrangementView_.snapsToGrid();
            arrangementView_.setSnapToGrid(snap);
            settings_.setValue("snapClipsToGrid", snap ? "1" : "0");
            settings_.saveIfNeeded();
            showStatus(snap ? "Clips snap to the grid" : "Clips move freely");
            break;
        }

        case commands::snapToMarkers:
        {
            const bool snap = ! arrangementView_.snapsToMarkers();
            arrangementView_.setSnapToMarkers(snap);
            settings_.setValue("snapToMarkers", snap ? "1" : "0");
            settings_.saveIfNeeded();
            showStatus(snap ? "Clips snap to markers and the playhead" : "Clips no longer snap to markers");
            break;
        }

        case commands::autoCrossfades:
        {
            autoCrossfades_ = ! autoCrossfades_;
            settings_.setValue("autoCrossfades", autoCrossfades_ ? "1" : "0");
            settings_.saveIfNeeded();
            showStatus(autoCrossfades_ ? "Overlapping clips crossfade as they're moved"
                                       : "Overlapping clips no longer crossfade by themselves");
            break;
        }

        case commands::snapToClipEdges:
        {
            const bool snap = ! arrangementView_.snapsToClipEdges();
            arrangementView_.setSnapToClipEdges(snap);
            settings_.setValue("snapToClipEdges", snap ? "1" : "0");
            settings_.saveIfNeeded();
            showStatus(snap ? "Clips snap to each other's edges" : "Clips no longer snap to each other");
            break;
        }

        // A view preference, like the snap settings: saved with the app, not
        // the project, and not undoable.
        case commands::trackSpectrograms:
        {
            const bool show = ! arrangementView_.showsSpectrograms();
            arrangementView_.setShowSpectrograms(show);
            settings_.setValue("trackSpectrograms", show ? "1" : "0");
            settings_.saveIfNeeded();
            break;
        }

        case commands::showClipEnvelopes:
        {
            const bool show = ! arrangementView_.showsEnvelopes();
            arrangementView_.setShowEnvelopes(show);
            settings_.setValue("showClipEnvelopes", show ? "1" : "0");
            settings_.saveIfNeeded();
            showStatus(show ? "Volume curves shown - click a clip to add a point, drag to move, Alt-click to remove"
                            : "Volume curves hidden");
            break;
        }

        case commands::showTakeLanes:
        {
            const bool show = ! arrangementView_.showsTakeLanes();
            arrangementView_.setShowTakeLanes(show);
            settings_.setValue("showTakeLanes", show ? "1" : "0");
            settings_.saveIfNeeded();

            // Tall enough for every take of the clip with the most to have a
            // row; never made shorter.
            int most = 0;
            for (const auto& track : history_.current().tracks)
                for (const auto& clip : track.clips)
                    most = juce::jmax(most, (int) clip.takes.size());
            if (show && most >= 2)
                arrangementView_.setLaneHeight(juce::jmax(arrangementView_.laneHeight(), app::laneHeightForTakes(most)));

            showStatus(show ? "Take lanes shown - click a take's row to play it, drag along one to comp to it"
                            : "Take lanes hidden");
            break;
        }

        case commands::nextOpenFile:      stepOpenFile(1); break;
        case commands::previousOpenFile:  stepOpenFile(-1); break;
        case commands::closeOpenFile:
            if (const auto* clip = selectedAudioClip())
                closeOpenFile(clip->id);
            break;
        case commands::closeAllOpenFiles: closeAllOpenFiles(); break;

        case commands::spectrogramLog:
        case commands::spectrogramLinear:
        case commands::spectrogramMel:
        {
            const auto scale = invocation.commandID == commands::spectrogramLinear ? spectrogramimage::Scale::Linear
                             : invocation.commandID == commands::spectrogramMel    ? spectrogramimage::Scale::Mel
                                                                              : spectrogramimage::Scale::Logarithmic;
            audioEditor_.setSpectrogramScale(scale);
            arrangementView_.setSpectrogramStyle(scale, audioEditor_.spectrogramDisplay());
            settings_.setValue("spectrogramScale", (int) scale);
            settings_.saveIfNeeded();
            break;
        }

        case commands::spectrogramSettings:
            showSpectrogramSettingsDialog();
            break;

        case commands::spectrogramView:
        case commands::spectrogramSplit:
        {
            // Each is a view of its own: choosing the one showing goes back
            // to the waveform alone, choosing the other switches to it.
            const bool split   = invocation.commandID == commands::spectrogramSplit;
            const bool showing = audioEditor_.showsSpectrogram() && audioEditor_.showsSplitView() == split;
            const bool on      = ! showing;
            audioEditor_.setSpectrogramView(on);
            if (on)
                audioEditor_.setSplitView(split);
            settings_.setValue("spectrogramView", on ? "1" : "0");
            settings_.setValue("spectrogramSplit", audioEditor_.showsSplitView() ? "1" : "0");
            settings_.saveIfNeeded();
            refreshAudioEditorForSelected(); // builds it for the clip on show
            break;
        }

        case commands::waveformDbScale:
        {
            const bool db = ! audioEditor_.showsDbScale();
            audioEditor_.setDbScale(db);
            settings_.setValue("waveformDbScale", db ? "1" : "0");
            settings_.saveIfNeeded();
            break;
        }

        // Splitting is a drag gesture (drop a tab on a pane's edge), so the
        // only layout command is a way back to this layout's default.
        case commands::resetLayout:
            buildDefaultDockLayout();
            saveDockLayout();
            break;

        default:
            return false;
    }

    return true;
}

juce::StringArray MainComponent::getMenuBarNames()
{
    return { "File", "Edit", "View", "Markers", "Transport", "Generate", "Analyze", "Favorites", "Tools", "Help" };
}

juce::PopupMenu MainComponent::getMenuForIndex(int topLevelMenuIndex, const juce::String&)
{
    juce::PopupMenu menu;

    // A command item takes its text, shortcut, and enabled and ticked state
    // from getCommandInfo, so none of that is repeated here.
    auto add = [this, &menu](commands::Id id) { menu.addCommandItem(&commandManager_, id); };

    if (topLevelMenuIndex == 0) // File
    {
        add(commands::newProject);
        {
            juce::PopupMenu templates;
            for (int i = 0; i < (int) std::size(model::templates::kAll); ++i)
                templates.addItem(kFirstTemplateMenuId + i, model::templates::name(model::templates::kAll[i]));
            const auto own = userTemplates();
            if (! own.empty())
                templates.addSeparator();
            for (int i = 0; i < (int) own.size() && kFirstUserTemplateMenuId + i < kShowTemplatesMenuId; ++i)
                templates.addItem(kFirstUserTemplateMenuId + i, own[(size_t) i].getFileNameWithoutExtension());
            templates.addSeparator();
            templates.addItem(kShowTemplatesMenuId, "Show Templates Folder");
            menu.addSubMenu("New from Template", templates);
        }
        add(commands::openProject);
        add(commands::saveFile);
        add(commands::saveFileAs);
        menu.addSeparator();
        add(commands::saveProject);
        add(commands::saveProjectAs);
        add(commands::saveAsTemplate);
        add(commands::projectInfo);
        menu.addSeparator();
        add(commands::previewAudioFile);
        add(commands::importAudio);
        add(commands::loadVideo);
        add(commands::importRawData);
        add(commands::exportAudio);
        add(commands::exportCdImage);
        add(commands::exportTranscript);
        add(commands::renderQueue);
        add(commands::batchProcess);
        menu.addSeparator();
        add(commands::setProjectRoot);
        menu.addSeparator();
        add(commands::preferences);
        add(commands::audioSettings);
        add(commands::keyboardShortcuts);
        // Right next to Audio Settings, which is where anyone whose sound is
        // coming out of the wrong device goes looking.
        add(commands::followSystemOutput);
        add(commands::binauralMonitoring);
        add(commands::recordingFormat);
        add(commands::recordingLatency);
        add(commands::measureLatency);
        menu.addSeparator();
        add(commands::pluginManager);
    }
    else if (topLevelMenuIndex == 1) // Edit
    {
        add(commands::undo);
        add(commands::redo);
        add(commands::showHistory); // every step, to go back to any of them
        menu.addSeparator();
        // Audio, clips and tracks each get their own commands rather than
        // one set whose meaning depends on which pane has focus.
        add(commands::cutAudio);
        add(commands::copyAudio);
        add(commands::pasteAudio);
        add(commands::deleteAudio);
        add(commands::trimToSelection);
        add(commands::splitAtCursor);
        add(commands::silenceAudio);
        add(commands::fadeIn);
        add(commands::fadeOut);
        add(commands::studioFadeOut);
        add(commands::changeTempo);
        add(commands::paulstretch);
        add(commands::slidingStretch);
        add(commands::pitchCorrection);
        add(commands::reverseAudio);
        add(commands::applyEffects);
        menu.addSeparator();
        add(commands::repairAudio);
        add(commands::clickRemoval);
        add(commands::clipFix);
        add(commands::humRemoval);
        add(commands::decrackle);
        add(commands::adaptiveNoiseReduction);
        add(commands::speechEnhancement);
        add(commands::dereverb);
        add(commands::vocalReduction);
        add(commands::separateStems);
        {
            // All of these act on a box dragged on the spectrogram.
            juce::PopupMenu spectral;
            for (auto id : { commands::spectralRepair, commands::spectralDelete, commands::spectralGain,
                             commands::spectralEq, commands::spectralShelf, commands::spectralClipEdit,
                             commands::spectralClipEditsRemove })
                spectral.addCommandItem(&commandManager_, id);
            menu.addSubMenu("Spectral", spectral);
        }
        menu.addSeparator();
        add(commands::normalizePeak);
        add(commands::normalizeLoudness);
        add(commands::matchLoudness);
        add(commands::matchEqReference);
        add(commands::matchEq);
        menu.addSeparator();
        add(commands::copyClip);
        add(commands::pasteClip);
        add(commands::duplicateClip);
        menu.addSeparator();
        add(commands::splitAtPlayhead);
        add(commands::joinClips);
        add(commands::closeGaps);
        add(commands::crossfadeClips);
        add(commands::crossfadeTracks);
        add(commands::duplicateSelection);
        add(commands::repeatSelection);
        add(commands::detachAtSilences);
        add(commands::truncateSilence);
        add(commands::autoDuck);
        add(commands::findZeroCrossings);
        menu.addSeparator();
        add(commands::copyTrack);
        add(commands::pasteTrack);
        add(commands::duplicateTrack);
        add(commands::addBusTrack);
        add(commands::splitStereoToMono);
        add(commands::swapChannels);
        add(commands::ambisonicChannels);
        add(commands::makeStereoTrack);
        {
            // How many channels the whole mix has: a surround mix's tracks
            // choose their speakers in their settings menu.
            juce::PopupMenu formats;
            const auto&     song    = history_.current();
            const int       current = song.mixAmbisonicOrder > 0 ? 0 : song.mixChannels;
            const auto&     counts  = engine::speakers::mixChannelCounts();
            for (size_t f = 0; f < counts.size(); ++f)
            {
                const int count = counts[f];
                formats.addItem(kFirstMixFormatMenuId + (int) f,
                                engine::speakers::mixFormatName(count)
                                    + (count > 2 ? " (" + juce::String(count) + " channels)" : juce::String()),
                                true, current == count);
            }
            formats.addSeparator();
            for (int order = 1; order <= engine::speakers::kMaxAmbisonicOrder; ++order)
                formats.addItem(kFirstAmbisonicMenuId + order,
                                engine::speakers::ambisonicFormatName(order) + ", AmbiX ("
                                    + juce::String((order + 1) * (order + 1)) + " channels)",
                                true, song.mixAmbisonicOrder == order);
            menu.addSubMenu("Mix Format", formats);
        }
        add(commands::resampleTrack);
        add(commands::mixAndRender);
        add(commands::deleteClip);
        menu.addSeparator();
        add(commands::renameTrack);
        add(commands::deleteTrack);
    }
    else if (topLevelMenuIndex == 2) // View
    {
        // Every pane, ticked when it's open. This is the only way back to a
        // pane once its tab has been closed, so the list is built from what
        // the workspace *knows about* rather than what's currently on screen.
        for (const auto& name : workspace_.registeredPanels())
        {
            const int id = kFirstPanelMenuId + panelMenuIndex(name);
            menu.addItem(id, name, true, workspace_.isPanelOpen(name));
        }

        menu.addSeparator();

        juce::PopupMenu layoutMenu;
        for (int i = 0; i < layouts::kNumWorkspaces; ++i)
        {
            const auto workspace = (layouts::Workspace) i;
            layoutMenu.addItem(kFirstLayoutMenuId + i, layouts::workspaceTitle(workspace),
                               true, workspace == activeWorkspace_);
        }
        if (! screensets_.empty())
            layoutMenu.addSeparator();
        for (int i = 0; i < (int) screensets_.size() && i < kMaxScreensets; ++i)
            layoutMenu.addItem(kFirstScreensetMenuId + i, screensets_[(size_t) i].name);
        layoutMenu.addSeparator();
        layoutMenu.addItem(kSaveScreensetMenuId, "Save Current Layout As...", (int) screensets_.size() < kMaxScreensets);
        juce::PopupMenu removeMenu;
        for (int i = 0; i < (int) screensets_.size() && i < kMaxScreensets; ++i)
            removeMenu.addItem(kFirstRemoveScreensetMenuId + i, screensets_[(size_t) i].name);
        layoutMenu.addSubMenu("Remove Saved Layout", removeMenu, ! screensets_.empty());
        menu.addSubMenu("Layout", layoutMenu);

        juce::PopupMenu timeMenu;
        for (auto id : { commands::timeFormatBarsBeats, commands::timeFormatMinutesSeconds,
                         commands::timeFormatSamples, commands::timeFormatTimecode })
            timeMenu.addCommandItem(&commandManager_, id);
        timeMenu.addSeparator();
        for (auto id : { commands::timecode24, commands::timecode25, commands::timecode30 })
            timeMenu.addCommandItem(&commandManager_, id);
        menu.addSubMenu("Time Format", timeMenu);
        menu.addSeparator();
        add(commands::zoomIn);
        add(commands::zoomOut);
        add(commands::zoomToSelection);
        add(commands::fitProject);
        add(commands::fitVertically);
        add(commands::showClipEnvelopes);
        add(commands::showTakeLanes);
        add(commands::waveformDbScale);
        add(commands::spectrogramView);
        add(commands::spectrogramSplit);
        {
            juce::PopupMenu scaleMenu;
            for (auto id : { commands::spectrogramLog, commands::spectrogramLinear, commands::spectrogramMel })
                scaleMenu.addCommandItem(&commandManager_, id);
            menu.addSubMenu("Spectrogram Scale", scaleMenu);
        }
        add(commands::spectrogramSettings);
        add(commands::trackSpectrograms);
        menu.addSeparator();
        add(commands::nextOpenFile);
        add(commands::previousOpenFile);
        add(commands::closeOpenFile);
        add(commands::closeAllOpenFiles);
        menu.addSeparator();
        add(commands::snapToGrid);
        add(commands::snapToMarkers);
        add(commands::snapToClipEdges);
        add(commands::autoCrossfades);
        add(commands::resetLayout);
        add(commands::showHistory);
        menu.addSeparator();
        {
            juce::PopupMenu navigate;
            for (auto id : { commands::previousTrack, commands::nextTrack, commands::previousClip, commands::nextClip,
                             commands::nudgeClipEarlier, commands::nudgeClipLater, commands::selectionStartAtPlayhead,
                             commands::selectionEndAtPlayhead, commands::whereAmI })
                navigate.addCommandItem(&commandManager_, id);
            menu.addSubMenu("Keyboard Navigation", navigate);
        }
        add(commands::commandPalette);
    }
    else if (topLevelMenuIndex == 3) // Markers
    {
        add(commands::addMarker);
        add(commands::addMarkerFromSelection);
        menu.addSeparator();
        add(commands::previousMarker);
        add(commands::nextMarker);
        menu.addSeparator();
        add(commands::importMarkers);
        add(commands::exportMarkers);
        menu.addSeparator();
        add(commands::deleteAllMarkers);
    }
    else if (topLevelMenuIndex == 4) // Transport
    {
        add(commands::playPause);
        add(commands::loop);
        add(commands::record);
        add(commands::appendRecord);
        add(commands::soundActivatedRecording);
        add(commands::timerRecord);
        add(commands::punchRecording);
        menu.addSeparator();
        add(commands::loadReference);
        add(commands::compareReference);
        add(commands::switchAB);
        menu.addSeparator();
        add(commands::keepRecentInput);
        add(commands::saveRecentInput);
        menu.addSeparator();
        add(commands::goToStart);
        add(commands::goToEnd);
        add(commands::backOneBar);
        add(commands::forwardOneBar);
        menu.addSeparator();
        add(commands::playFaster);
        add(commands::playSlower);
        add(commands::playNormalSpeed);
    }
    else if (topLevelMenuIndex == 5) // Generate
    {
        add(commands::generateTone);
        add(commands::generateChirp);
        add(commands::generateNoise);
        add(commands::generateDtmf);
        add(commands::generateRhythm);
        add(commands::generatePluck);
        menu.addSeparator();
        add(commands::captureRoomTone);
        add(commands::generateRoomTone);
        menu.addSeparator();
        add(commands::generateSilence);
    }
    else if (topLevelMenuIndex == 6) // Analyze
    {
        add(commands::plotSpectrum);
        add(commands::measureLoudness);
        add(commands::diagnostics);
        add(commands::checkDelivery);
        add(commands::transcribe);
        add(commands::amplitudeStatistics);
        menu.addSeparator();
        add(commands::findClipping);
        add(commands::labelSounds);
        add(commands::beatFinder);
        add(commands::detectPitch);
        menu.addSeparator();
        add(commands::contrastBackground);
        add(commands::contrast);
    }
    else if (topLevelMenuIndex == 7) // Favorites: built from what's saved
    {
        if (favorites_.empty())
            menu.addItem(1, "Save one from Apply Effects, or from a track's effects", false, false);
        for (int i = 0; i < (int) favorites_.size(); ++i)
            menu.addItem(kFirstFavoriteMenuId + i, favorites_[(size_t) i].name);
        menu.addSeparator();

        const bool trackHasEffects = selectedTrackIndex_ >= 0 && selectedTrackIndex_ < trackCount()
                                  && ! history_.current().tracks[(size_t) selectedTrackIndex_].effectChain.empty();
        menu.addItem(kSaveTrackFavoriteMenuId, "Save Selected Track's Effects as Favorite...", trackHasEffects);
        juce::PopupMenu remove;
        for (int i = 0; i < (int) favorites_.size(); ++i)
            remove.addItem(kFirstRemoveFavoriteMenuId + i, favorites_[(size_t) i].name);
        menu.addSubMenu("Remove Favorite", remove, ! favorites_.empty());
    }
    else if (topLevelMenuIndex == 8) // Tools: the macros, to run, and the commands about them
    {
        if (macros_.empty())
            menu.addItem(1, "Record one, or build one in Macros...", false, false);
        for (int i = 0; i < (int) macros_.size(); ++i)
            menu.addItem(kFirstMacroMenuId + i, macros_[(size_t) i].name, ! macros_[(size_t) i].steps.empty() && ! runningMacro_);
        menu.addSeparator();
        add(commands::recordMacro);
        add(commands::manageMacros);
        add(commands::runMacroOnFiles);
        menu.addSeparator();
        add(commands::runScript);
        menu.addSeparator();
        add(commands::commandPalette);
        add(commands::keyboardShortcuts);
    }
    else if (topLevelMenuIndex == 9) // Help
    {
        add(commands::releaseNotes);
        add(commands::reportProblem);
        add(commands::crashReports);
        menu.addSeparator();
        add(commands::checkForUpdates);
        add(commands::thirdPartyLicences);
        add(commands::aboutApp);
    }

    return menu;
}

/** Everything the command palette lists: every command, each pane and
    layout, and the Favorites - what the menus offer, in one searchable list. */
std::vector<palette::Entry> MainComponent::paletteEntries()
{
    std::vector<palette::Entry> entries;
    auto* mappings = commandManager_.getKeyMappings();

    for (const auto& definition : commands::all())
    {
        juce::ApplicationCommandInfo info(definition.id);
        getCommandInfo(definition.id, info);

        palette::Entry entry;
        // Menu hints ("   (or drag files in)") aren't part of the name.
        entry.name        = info.shortName.upToFirstOccurrenceOf("   ", false, false);
        entry.category    = definition.category;
        entry.description = definition.description;
        entry.enabled     = (info.flags & juce::ApplicationCommandInfo::isDisabled) == 0;
        entry.ticked      = (info.flags & juce::ApplicationCommandInfo::isTicked) != 0;
        if (const auto keys = mappings->getKeyPressesAssignedToCommand(definition.id); ! keys.isEmpty())
            entry.shortcut = keys.getFirst().getTextDescriptionWithIcons();
        entry.key = "cmd:" + juce::String(definition.name);
        const auto id = definition.id;
        entry.run = [this, id] { commandManager_.invokeDirectly(id, true); };
        entries.push_back(std::move(entry));
    }

    for (const auto& name : workspace_.registeredPanels())
    {
        palette::Entry entry;
        entry.name        = (workspace_.isPanelOpen(name) ? "Close " : "Show ") + name + " Pane";
        entry.category    = "View";
        entry.description = "Open the " + name + " pane, or close it if it's in front.";
        entry.key         = "pane:" + name;
        entry.run         = [this, name] { togglePanel(panelMenuIndex(name)); };
        entries.push_back(std::move(entry));
    }

    for (int i = 0; i < layouts::kNumWorkspaces; ++i)
    {
        const auto workspace = (layouts::Workspace) i;
        palette::Entry entry;
        entry.name        = juce::String("Layout: ") + layouts::workspaceTitle(workspace);
        entry.category    = "View";
        entry.description = "Arrange the panes for this kind of work.";
        entry.ticked      = workspace == activeWorkspace_;
        entry.key         = juce::String("layout:") + layouts::workspaceName(workspace);
        entry.run         = [this, workspace] { applyWorkspaceLayout(workspace); };
        entries.push_back(std::move(entry));
    }

    for (int i = 0; i < (int) screensets_.size(); ++i)
    {
        palette::Entry entry;
        entry.name        = "Layout: " + screensets_[(size_t) i].name;
        entry.category    = "View";
        entry.description = "A saved arrangement of the panes.";
        entry.key         = "screenset:" + screensets_[(size_t) i].name;
        entry.run         = [this, i] { applyScreenset(i); };
        entries.push_back(std::move(entry));
    }

    for (int i = 0; i < (int) favorites_.size(); ++i)
    {
        palette::Entry entry;
        entry.name        = "Favorite: " + juce::String(favorites_[(size_t) i].name);
        entry.category    = "Favorites";
        entry.description = "Apply this effect chain to the selection.";
        entry.key         = "fav:" + juce::String(favorites_[(size_t) i].name);
        entry.run         = [this, i] { applyFavorite(i); };
        entries.push_back(std::move(entry));
    }

    for (const auto which : model::templates::kAll)
    {
        palette::Entry entry;
        entry.name        = juce::String("New from Template: ") + model::templates::name(which);
        entry.category    = "File";
        entry.description = model::templates::description(which);
        entry.key         = juce::String("template:") + model::templates::name(which);
        entry.run         = [this, which] { newFromTemplate(model::templates::make(which)); };
        entries.push_back(std::move(entry));
    }

    for (int i = 0; i < (int) macros_.size(); ++i)
    {
        palette::Entry entry;
        entry.name        = "Macro: " + juce::String(macros_[(size_t) i].name);
        entry.category    = "Tools";
        entry.description = juce::String((int) macros_[(size_t) i].steps.size()) + " steps, run in order on the selection.";
        entry.enabled     = ! macros_[(size_t) i].steps.empty() && ! runningMacro_;
        entry.key         = "macro:" + juce::String(macros_[(size_t) i].name);
        entry.run         = [this, i] { runMacro(i); };
        entries.push_back(std::move(entry));
    }

    return entries;
}

/** About SoundSplice: the version, what it's built with and under what
    licences, with the way to Third-Party Licences. */
void MainComponent::showAbout()
{
    if (headless_)
        return;
    auto options = juce::MessageBoxOptions()
                       .withIconType(juce::MessageBoxIconType::InfoIcon)
                       .withTitle("About SoundSplice")
                       .withMessage(juce::String("SoundSplice ") + JUCE_APPLICATION_VERSION_STRING + "\n"
                                    + "An audio editor. Its own code is free under the MIT licence; as distributed, it's "
                                      "under the AGPLv3, which JUCE comes under.\n\n"
                                    + "Built with " + juce::SystemStats::getJUCEVersion()
                                    + " and other open-source libraries and data: Third-Party Licences lists them all, "
                                      "with their licences.\n\n"
                                    + homepageUrl())
                       .withButton("Third-Party Licences...")
                       .withButton("OK")
                       .withAssociatedComponent(this);

    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer<MainComponent>(this)](int result)
    {
        if (result == 1 && safe != nullptr)
            safe->showLicences();
    });
}

/** Help > Third-Party Licences: what SoundSplice is built with, the licence
    each comes under, and the licences in full - this build's own notices
    (cmake/notices.cmake). */
void MainComponent::showLicences()
{
    if (headless_)
        return;
    if (licencesDialog_ != nullptr)
    {
        if (auto* window = licencesDialog_->findParentComponentOfClass<juce::DialogWindow>())
            window->toFront(true);
        return;
    }

    auto dialog     = std::make_unique<LicencesDialog>(notices::thisBuild());
    licencesDialog_ = dialog.get();

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(dialog.release());
    options.dialogTitle                  = "Third-Party Licences";
    options.dialogBackgroundColour       = getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar            = true;
    options.resizable                    = true;
    options.launchAsync();
}

/** The first launch after a crash: says a report was saved, and offers to
    show it or to report the problem with it. Told once - Help > Crash
    Reports shows them after. */
void MainComponent::offerCrashReport()
{
    const auto folder = app::crashReportsFolder();
    const auto fresh  = app::crashreports::unseen(folder);
    if (headless_ || fresh.isEmpty())
        return;
    app::crashreports::markSeen(folder);

    const auto newest = fresh.getLast();
    auto       options = juce::MessageBoxOptions()
                       .withIconType(juce::MessageBoxIconType::WarningIcon)
                       .withTitle("SoundSplice Quit Unexpectedly")
                       .withMessage((fresh.size() == 1 ? juce::String("SoundSplice crashed the last time it ran. ")
                                                       : "SoundSplice has crashed " + juce::String(fresh.size()) + " times since you were last told. ")
                                    + "A report of where was saved on this computer; nothing has been sent.\n\n"
                                      "To help fix it, report the problem on GitHub and attach the report.")
                       .withButton("Show Report")
                       .withButton("Report a Problem...")
                       .withButton("Close")
                       .withAssociatedComponent(this);

    juce::AlertWindow::showAsync(options, [newest](int result)
    {
        if (result == 1 || result == 2)
            newest.revealToUser();
        if (result == 2)
            juce::URL(homepageUrl() + "/issues/new").launchInDefaultBrowser();
    });
}

/** Help > Crash Reports: the newest, picked out among the others. */
void MainComponent::showCrashReports()
{
    const auto folder = app::crashReportsFolder();
    const auto all    = app::crashreports::reports(folder);
    if (all.isEmpty())
        return;
    app::crashreports::markSeen(folder);
    if (! headless_)
        all.getLast().revealToUser();
}

/** Check for Updates: GitHub's latest release against this build, on a thread
    so the window doesn't wait on the network. Where this build can't ask over
    HTTPS (Linux, without curl), the latest release's page instead. */
void MainComponent::checkForUpdates()
{
    if (headless_)
        return; // a test or a headless render never goes to the network

    if constexpr (! app::updates::canAskHere())
    {
        juce::URL(app::updates::latestReleasePage(homepageUrl())).launchInDefaultBrowser();
        showStatus(juce::String("Opened the latest release's page. This is ") + JUCE_APPLICATION_VERSION_STRING + ".");
        return;
    }

    showStatus("Checking for updates...");
    updateFetcher_.fetch(app::updates::latestReleaseApi(homepageUrl()),
                         // GitHub's API turns away a request that doesn't name its client.
                         juce::String("Accept: application/vnd.github+json\r\nUser-Agent: SoundSplice/")
                             + JUCE_APPLICATION_VERSION_STRING,
                         [safe = juce::Component::SafePointer<MainComponent>(this)](int status, juce::String body)
                         {
                             if (safe != nullptr)
                                 safe->showUpdateOutcome(status, body);
                         });
    commandManager_.commandStatusChanged();
}

void MainComponent::showUpdateOutcome(int status, const juce::String& body)
{
    commandManager_.commandStatusChanged();
    const juce::String running = JUCE_APPLICATION_VERSION_STRING;
    const auto outcome = app::updates::judge(running, status, body);
    const auto message = app::updates::describe(outcome, running);
    showStatus(message.title);

    auto options = juce::MessageBoxOptions()
                       .withIconType(outcome.kind == app::updates::Outcome::Kind::Failed ? juce::MessageBoxIconType::WarningIcon
                                                                                       : juce::MessageBoxIconType::InfoIcon)
                       .withTitle(message.title)
                       .withMessage(message.text)
                       .withAssociatedComponent(this);
    if (! message.offerDownload)
    {
        juce::AlertWindow::showAsync(options.withButton("OK"), nullptr);
        return;
    }

    juce::AlertWindow::showAsync(options.withButton("Download...").withButton("Later"),
                                 [page = outcome.latest->page](int result)
                                 {
                                     if (result == 1)
                                         page.launchInDefaultBrowser();
                                 });
}

/** Keyboard Shortcuts: changes take effect at once and are saved as they're
    made, as the commands whose keys differ from the defaults. */
void MainComponent::showKeyboardShortcuts()
{
    if (shortcutsDialog_ != nullptr)
    {
        if (auto* window = shortcutsDialog_->findParentComponentOfClass<juce::DialogWindow>())
            window->toFront(true);
        return;
    }

    auto dialog       = std::make_unique<KeyboardShortcutsDialog>(*commandManager_.getKeyMappings());
    dialog->onChanged = [this]
    {
        const auto custom = shortcutsets::customised(*commandManager_.getKeyMappings());
        if (custom.empty())
            settings_.removeValue("shortcuts");
        else
            settings_.setValue("shortcuts", shortcutsets::toXml(custom));
        settings_.saveIfNeeded();
    };
    shortcutsDialog_ = dialog.get();

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(dialog.release());
    options.dialogTitle                  = "Keyboard Shortcuts";
    options.dialogBackgroundColour       = getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar            = true;
    options.resizable                    = true;
    options.launchAsync();
}

void MainComponent::showCommandPalette()
{
    if (palette_.isVisible())
    {
        palette_.close();
        return;
    }
    resized();
    palette_.open(paletteEntries(), juce::StringArray::fromLines(settings_.getValue("paletteRecent")));
}

/** The View menu's own entries: its pane toggles and layouts, which are built
    from what the workspace holds and so aren't fixed commands. */
void MainComponent::menuItemSelected(int menuItemID, int)
{
    // A command item has already been performed by the command manager.
    if (menuItemID >= commands::kFirstId)
        return;

    // Checked before the panel range, which is unbounded above.
    if (menuItemID == kSaveTrackFavoriteMenuId)
    {
        if (selectedTrackIndex_ >= 0 && selectedTrackIndex_ < trackCount())
            promptSaveFavorite(history_.current().tracks[(size_t) selectedTrackIndex_].effectChain);
        return;
    }
    if (menuItemID >= kFirstRemoveFavoriteMenuId)
    {
        removeFavorite(menuItemID - kFirstRemoveFavoriteMenuId);
        return;
    }
    if (menuItemID >= kFirstMacroMenuId)
    {
        runMacro(menuItemID - kFirstMacroMenuId);
        return;
    }
    if (menuItemID >= kFirstFavoriteMenuId)
    {
        applyFavorite(menuItemID - kFirstFavoriteMenuId);
        return;
    }
    if (menuItemID > kFirstAmbisonicMenuId && menuItemID <= kFirstAmbisonicMenuId + engine::speakers::kMaxAmbisonicOrder)
    {
        setMixAmbisonic(menuItemID - kFirstAmbisonicMenuId);
        return;
    }
    if (menuItemID >= kFirstMixFormatMenuId
        && menuItemID < kFirstMixFormatMenuId + (int) engine::speakers::mixChannelCounts().size())
    {
        setMixChannels(engine::speakers::mixChannelCounts()[(size_t) (menuItemID - kFirstMixFormatMenuId)]);
        return;
    }
    if (menuItemID == kShowTemplatesMenuId)
    {
        templatesFolder().createDirectory();
        templatesFolder().revealToUser();
        return;
    }
    if (menuItemID >= kFirstUserTemplateMenuId && menuItemID < kShowTemplatesMenuId)
    {
        const auto own  = userTemplates();
        const int  index = menuItemID - kFirstUserTemplateMenuId;
        if (index < (int) own.size())
        {
            model::Song song;
            std::string error;
            if (model::deserialize(own[(size_t) index].loadFileAsString().toStdString(), song, &error))
                newFromTemplate(std::move(song));
            else
                showError("Could not read the template " + own[(size_t) index].getFileName() + ": " + error);
        }
        return;
    }
    if (menuItemID >= kFirstTemplateMenuId && menuItemID < kFirstTemplateMenuId + (int) std::size(model::templates::kAll))
    {
        newFromTemplate(model::templates::make(model::templates::kAll[menuItemID - kFirstTemplateMenuId]));
        return;
    }
    if (menuItemID == kSaveScreensetMenuId)
    {
        promptSaveScreenset();
        return;
    }
    if (menuItemID >= kFirstRemoveScreensetMenuId && menuItemID < kFirstRemoveScreensetMenuId + kMaxScreensets)
    {
        removeScreenset(menuItemID - kFirstRemoveScreensetMenuId);
        return;
    }
    if (menuItemID >= kFirstScreensetMenuId && menuItemID < kFirstScreensetMenuId + kMaxScreensets)
    {
        applyScreenset(menuItemID - kFirstScreensetMenuId);
        return;
    }
    if (menuItemID >= kFirstLayoutMenuId && menuItemID < kFirstLayoutMenuId + layouts::kNumWorkspaces)
    {
        applyWorkspaceLayout((layouts::Workspace) (menuItemID - kFirstLayoutMenuId));
        return;
    }

    // Opening an already-open pane would be a no-op the user would read as
    // broken, so togglePanel reveals a buried one and closes one that's
    // already in front.
    if (menuItemID >= kFirstPanelMenuId)
        togglePanel(menuItemID - kFirstPanelMenuId);
}

} // namespace soundsplice
