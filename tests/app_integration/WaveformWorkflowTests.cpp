#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>

#include "AppFixture.h"
#include "CommandTable.h"
#include "engine/AudioExport.h"
#include "engine/AudioFormats.h"

using namespace soundsplice;
using T = MainComponentTestAccess;

namespace
{
    const model::Track* waveformTrack(MainComponent& app)
    {
        for (const auto& track : T::history(app).current().tracks)
            if (track.waveformOnly)
                return &track;
        return nullptr;
    }

    int waveformTrackCount(MainComponent& app)
    {
        int count = 0;
        for (const auto& track : T::history(app).current().tracks)
            count += track.waveformOnly ? 1 : 0;
        return count;
    }

    /** How many tracks the Multitrack timeline gives a lane. */
    int lanesShown(MainComponent& app)
    {
        auto&       view = T::arrangement(app);
        const float top  = view.rulerHeightForTesting();
        const float lane = view.laneHeightForTesting();
        int         rows = 0;
        while (view.trackAtYForTesting(top + lane * ((float) rows + 0.5f)) >= 0)
            ++rows;
        return rows;
    }

    bool engineHearsAnyTrack(MainComponent& app)
    {
        for (int i = 0; i < (int) T::history(app).current().tracks.size(); ++i)
            if (T::engine(app).trackContributesToMix(i))
                return true;
        return false;
    }
}

TEST_CASE("A file opened in the Waveform editor isn't on the Multitrack timeline", "[app][waveform]")
{
    AppFixture app;
    const auto lanesBefore = lanesShown(*app);
    T::workspace(*app, layouts::Workspace::AudioEditing);

    const auto file = app.writeTone("take", 2.0);
    T::open(*app, file);

    const auto* track = waveformTrack(*app);
    REQUIRE(track != nullptr);
    REQUIRE(track->waveformSource == file.getFullPathName().toStdString());
    REQUIRE(T::selectedClip(*app) != nullptr); // it's what the editor shows
    REQUIRE(T::editor(*app).file() == file);

    T::workspace(*app, layouts::Workspace::MusicCreation);
    REQUIRE(lanesShown(*app) == lanesBefore);
    REQUIRE(T::selectedClip(*app) == nullptr); // Multitrack has no lane to select it on
}

TEST_CASE("The Waveform editor hears only its file, and Multitrack only the arrangement", "[app][waveform]")
{
    AppFixture app;

    // A clip in the arrangement, imported in Multitrack...
    T::open(*app, app.writeTone("song", 2.0));
    const int sessionTrack = T::selectedTrack(*app);
    REQUIRE_FALSE(T::history(*app).current().tracks[(size_t) sessionTrack].waveformOnly);

    // ...and a file opened in the Waveform editor.
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));

    SECTION("in Waveform the song engine is silent, and play plays the file")
    {
        REQUIRE_FALSE(engineHearsAnyTrack(*app));

        T::play(*app);
        REQUIRE(T::filePlayback(*app).active);
        REQUIRE(T::engine(*app).isAuditioning());
        REQUIRE_FALSE(T::engine(*app).isPlaying());

        T::play(*app); // pause
        REQUIRE_FALSE(T::filePlayback(*app).active);
    }

    SECTION("in Multitrack the arrangement plays, without the Waveform file")
    {
        T::play(*app);
        T::workspace(*app, layouts::Workspace::MusicCreation);
        REQUIRE_FALSE(T::filePlayback(*app).active); // switching stops it

        const auto& tracks = T::history(*app).current().tracks;
        for (int i = 0; i < (int) tracks.size(); ++i)
            if (tracks[(size_t) i].waveformOnly)
                REQUIRE_FALSE(T::engine(*app).trackContributesToMix(i));
        REQUIRE(T::engine(*app).trackContributesToMix(sessionTrack));
    }
}

TEST_CASE("A Waveform edit changes the open file, not Multitrack's time selection", "[app][waveform]")
{
    AppFixture app;

    T::open(*app, app.writeTone("song", 2.0));
    const int  sessionTrack = T::selectedTrack(*app);
    const auto sessionClip  = T::history(*app).current().tracks[(size_t) sessionTrack].clips.front();
    T::setTimeSelection(*app, { 0.0, 2.0, { T::history(*app).current().tracks[(size_t) sessionTrack].id } });

    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));
    const auto before = *T::selectedClip(*app);

    T::editor(*app).selectRange({ 0.5, 1.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));

    // The arrangement's clip is as it was; the file lost half a second.
    REQUIRE(T::history(*app).current().tracks[(size_t) sessionTrack].clips.front() == sessionClip);
    const auto* after = T::selectedClip(*app);
    REQUIRE(after != nullptr);
    REQUIRE_FALSE(*after == before);
    REQUIRE(std::abs(AppFixture::secondsIn(juce::File(juce::String::fromUTF8(after->audioFile.c_str()))) - 1.5) < 0.01);
}

TEST_CASE("An edited Waveform file is named as the file it was opened from", "[app][waveform]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = app.writeTone("Interview (raw)", 2.0);
    T::open(*app, file);
    REQUIRE(T::titleStrip(*app).document() == "Interview (raw).wav");

    // A cut, then a few quieter passes: after each the clip plays a sequence
    // of the edits in the edits folder rather than the file.
    T::editor(*app).selectRange({ 0.5, 1.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));
    for (int i = 0; i < 3; ++i)
    {
        T::editor(*app).selectRange({ 0.1 * i, 0.1 * i + 0.05 });
        REQUIRE(T::editSelection(*app, "Quieter", [](std::vector<std::vector<float>>& channels, double)
        {
            for (auto& channel : channels)
                for (auto& sample : channel)
                    sample *= 0.5f;
        }));
    }
    const juce::File playing(juce::String::fromUTF8(T::selectedClip(*app)->audioFile.c_str()));
    REQUIRE(playing != file);
    REQUIRE(playing.hasFileExtension(".sseq"));

    REQUIRE(T::titleStrip(*app).document() == "Interview (raw).wav");
    REQUIRE(T::titleStrip(*app).isDirty());
    T::refreshOpenFiles(*app);
    REQUIRE(T::openFilesPane(*app).entries().size() == 1);
    REQUIRE(T::openFilesPane(*app).entries().front().name == juce::String::fromUTF8("\xe2\x80\xa2 ") + "Interview (raw)");

    // Saved, it's the same name, no longer marked as changed.
    REQUIRE(T::canSaveInPlace(*app));
    T::save(*app);
    REQUIRE(T::titleStrip(*app).document() == "Interview (raw).wav");
    REQUIRE(T::openFilesPane(*app).entries().front().name == "Interview (raw)");

    // Multitrack's title is the project's, as it was.
    T::workspace(*app, layouts::Workspace::MusicCreation);
    REQUIRE(T::titleStrip(*app).document() == "Untitled");
}

TEST_CASE("Delete with nothing selected in the Waveform editor leaves the file be", "[app][waveform]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));
    const auto tracks = T::history(*app).current().tracks.size();

    // Delete Audio has nothing to delete, and clips and tracks are Multitrack's.
    REQUIRE_FALSE(T::run(*app, commands::deleteAudio));
    REQUIRE_FALSE(T::run(*app, commands::deleteSelectedClip));
    REQUIRE_FALSE(T::run(*app, commands::deleteTrack));
    REQUIRE(T::history(*app).current().tracks.size() == tracks);
    REQUIRE(waveformTrack(*app)->clips.size() == 1);
}

TEST_CASE("Save writes the edits into the file, and undoing it brings the old audio back", "[app][waveform][save]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = app.writeTone("take", 2.0);
    T::open(*app, file);
    REQUIRE_FALSE(T::modified(*app, *waveformTrack(*app)));

    T::editor(*app).selectRange({ 0.5, 1.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));
    REQUIRE(T::modified(*app, *waveformTrack(*app)));

    T::save(*app);

    // On disk: the edit. In the editor: that file, unchanged since the save.
    REQUIRE(std::abs(AppFixture::secondsIn(file) - 1.5) < 0.01);
    REQUIRE(T::selectedClip(*app)->audioFile == file.getFullPathName().toStdString());
    REQUIRE(T::selectedClip(*app)->sourceOffsetSeconds == 0.0);
    REQUIRE_FALSE(T::modified(*app, *waveformTrack(*app)));

    // The file as it was is kept, for the undo.
    const auto kept = T::editsFolder(*app).findChildFiles(juce::File::findFiles, true, "*before save*");
    REQUIRE(kept.size() == 1);
    REQUIRE(std::abs(AppFixture::secondsIn(kept.getFirst()) - 2.0) < 0.01);

    REQUIRE(T::run(*app, commands::undo));
    const auto* undone = T::selectedClip(*app);
    REQUIRE(undone != nullptr);
    REQUIRE(undone->audioFile != file.getFullPathName().toStdString());
    REQUIRE(std::abs(AppFixture::secondsIn(juce::File(juce::String::fromUTF8(undone->audioFile.c_str()))) - 1.5) < 0.01);

    REQUIRE(T::run(*app, commands::undo)); // and the delete
    const auto* original = T::selectedClip(*app);
    REQUIRE(std::abs(AppFixture::secondsIn(juce::File(juce::String::fromUTF8(original->audioFile.c_str()))) - 2.0) < 0.01);
}

namespace
{
    /** Two seconds of tone written as @p format at 16 bits, beside the
        fixture's other files. */
    juce::File writeToneAs(AppFixture& app, const juce::String& name, engine::ExportFormat format)
    {
        juce::AudioBuffer<float> tone(2, 96000);
        for (int i = 0; i < tone.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch)
                tone.setSample(ch, i, 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * i / 48000.0));
        engine::ExportOptions options;
        options.format        = format;
        options.sampleRate    = 48000.0;
        options.bitsPerSample = 16;
        const auto file       = app.folder.getChildFile(name + "." + engine::extensionFor(format));
        return engine::writeAudioFile(file, tone, options) ? file : juce::File();
    }

    /** Opens @p file, deletes half a second of it and saves it in place. */
    void editAndSave(AppFixture& app, const juce::File& file)
    {
        T::open(*app, file);
        REQUIRE(waveformTrack(*app) != nullptr);
        T::editor(*app).selectRange({ 0.5, 1.0 });
        REQUIRE(T::run(*app, commands::deleteAudio));
        REQUIRE(T::canSaveInPlace(*app)); // or Save would ask where, in a window
        T::save(*app);
    }
}

TEST_CASE("Save keeps a BW64 file BW64, at its depth", "[app][waveform][save]")
{
    // A .wav that's BW64 inside: JUCE's WAV writer would write it back as
    // a plain WAV, so the save makes its header BW64's again.
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = writeToneAs(app, "broadcast", engine::ExportFormat::Bw64);
    REQUIRE(file.existsAsFile());
    REQUIRE(engine::audioformats::storedSamples(file)->bits == 16);

    editAndSave(app, file);

    juce::MemoryBlock saved;
    REQUIRE(file.loadFileAsData(saved));
    REQUIRE(saved.getSize() > 4);
    CHECK(std::memcmp(saved.getData(), "BW64", 4) == 0);
    CHECK(engine::audioformats::storedSamples(file)->bits == 16);
    CHECK(std::abs(AppFixture::secondsIn(file) - 1.5) < 0.01);
}

TEST_CASE("Save writes a Wave64 file back as Wave64, at its depth", "[app][waveform][save]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = writeToneAs(app, "long take", engine::ExportFormat::Wave64);
    REQUIRE(file.existsAsFile());

    editAndSave(app, file);

    const auto stored = engine::audioformats::storedSamples(file);
    REQUIRE(stored);
    CHECK(stored->bits == 16);
    CHECK_FALSE(stored->floating);
    juce::MemoryBlock saved;
    REQUIRE(file.loadFileAsData(saved));
    CHECK(std::memcmp(saved.getData(), "riff", 4) == 0); // Wave64's own header
    CHECK(std::abs(AppFixture::secondsIn(file) - 1.5) < 0.01);
}

TEST_CASE("Closing a Waveform file removes it, and undo brings it back to Open Files", "[app][waveform]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));
    const int clipId = T::selectedClip(*app)->id;

    T::closeFile(*app, clipId);
    REQUIRE(waveformTrackCount(*app) == 0);
    REQUIRE(T::openFilesPane(*app).entries().empty());

    REQUIRE(T::run(*app, commands::undo));
    T::refreshOpenFiles(*app);
    REQUIRE(waveformTrackCount(*app) == 1);
    REQUIRE(T::openFilesPane(*app).entries().size() == 1);
    REQUIRE(T::openFilesPane(*app).entries().front().clipId == clipId);
}

TEST_CASE("Add to Multitrack puts a copy of the file on the timeline", "[app][waveform]")
{
    AppFixture app;
    const auto lanesBefore = lanesShown(*app);
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = app.writeTone("take", 2.0);
    T::open(*app, file);
    const int clipId = T::selectedClip(*app)->id;

    T::addToMultitrack(*app, clipId);

    // It goes to Multitrack to show it, and the Waveform file is still open.
    REQUIRE(lanesShown(*app) == lanesBefore + 1);
    REQUIRE(waveformTrackCount(*app) == 1);
    const auto* shown = T::selectedClip(*app);
    REQUIRE(shown != nullptr);
    REQUIRE(shown->id != clipId);
    REQUIRE(shown->audioFile == file.getFullPathName().toStdString());
}

TEST_CASE("Opening a file that's already open in the Waveform editor shows it", "[app][waveform]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto first  = app.writeTone("first", 1.0);
    const auto second = app.writeTone("second", 1.0);
    T::open(*app, first);
    const int firstId = T::selectedClip(*app)->id;
    T::open(*app, second);
    REQUIRE(T::selectedClip(*app)->id != firstId);

    T::open(*app, first);
    REQUIRE(waveformTrackCount(*app) == 2);
    REQUIRE(T::selectedClip(*app)->id == firstId);
}

TEST_CASE("Save writes over a file long enough to be streamed from disk", "[app][waveform][save]")
{
    // Past AudioEngine::kStreamClipsFromSeconds the engine reads the clip
    // from its file as it plays, so the file is open while it's saved over -
    // which Windows refuses unless the engine lets go of it first.
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = app.writeTone("long", 61.0); // past the 60 s the engine streams from
    T::open(*app, file);

    T::editor(*app).selectRange({ 1.0, 2.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));
    T::save(*app);

    REQUIRE(std::abs(AppFixture::secondsIn(file) - 60.0) < 0.01);
    REQUIRE(T::selectedClip(*app)->audioFile == file.getFullPathName().toStdString());
    REQUIRE_FALSE(T::modified(*app, *waveformTrack(*app)));
}

// ---- closing a file with unsaved changes

TEST_CASE("Closing a Waveform file with nothing unsaved doesn't ask", "[app][waveform][close]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));
    int asked = 0;
    T::askToCloseModified(*app) = [&](const juce::String&, bool, std::function<void(T::CloseChoice)>) { ++asked; };

    T::closeFile(*app, T::selectedClip(*app)->id);
    REQUIRE(asked == 0);
    REQUIRE(waveformTrackCount(*app) == 0);
}

TEST_CASE("Closing a Waveform file with unsaved changes asks first", "[app][waveform][close]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = app.writeTone("take", 2.0);
    T::open(*app, file);
    const int clipId = T::selectedClip(*app)->id;

    int  asked   = 0;
    bool offered = false;
    auto answer  = T::CloseChoice::cancel;
    T::askToCloseModified(*app) = [&](const juce::String&, bool canSave, std::function<void(T::CloseChoice)> reply)
    {
        ++asked;
        offered = canSave;
        reply(answer);
    };

    T::editor(*app).selectRange({ 0.5, 1.0 });
    REQUIRE(T::run(*app, commands::deleteAudio));

    SECTION("Cancel keeps it open")
    {
        T::closeFile(*app, clipId);
        REQUIRE(asked == 1);
        REQUIRE(offered); // a WAV it came from can be saved back
        REQUIRE(waveformTrackCount(*app) == 1);
    }

    SECTION("Close Without Saving closes it and leaves the file as it was")
    {
        answer = T::CloseChoice::discard;
        T::closeFile(*app, clipId);
        REQUIRE(waveformTrackCount(*app) == 0);
        REQUIRE(std::abs(AppFixture::secondsIn(file) - 2.0) < 0.01);
    }

    SECTION("Save and Close writes the file, then closes it")
    {
        answer = T::CloseChoice::saveAndClose;
        T::closeFile(*app, clipId);
        REQUIRE(waveformTrackCount(*app) == 0);
        REQUIRE(std::abs(AppFixture::secondsIn(file) - 1.5) < 0.01);
    }

    SECTION("Close All asks once, and Cancel keeps every file")
    {
        T::open(*app, app.writeTone("other", 1.0));
        T::closeAll(*app);
        REQUIRE(asked == 1);
        REQUIRE(waveformTrackCount(*app) == 2);

        answer = T::CloseChoice::discard;
        T::closeAll(*app);
        REQUIRE(waveformTrackCount(*app) == 0);
    }
}

// ---- the delete key

TEST_CASE("The Delete key deletes the Waveform selection, and in Multitrack the selected clip", "[app][keys]")
{
    AppFixture app;
    const juce::KeyPress deleteKey(juce::KeyPress::deleteKey);

    SECTION("in Waveform, the selected audio")
    {
        T::workspace(*app, layouts::Workspace::AudioEditing);
        T::open(*app, app.writeTone("take", 2.0));
        T::editor(*app).selectRange({ 0.5, 1.0 });

        REQUIRE(T::press(*app, deleteKey));
        const auto* clip = T::selectedClip(*app);
        REQUIRE(clip != nullptr);
        REQUIRE(std::abs(AppFixture::secondsIn(juce::File(juce::String::fromUTF8(clip->audioFile.c_str()))) - 1.5) < 0.01);
    }

    SECTION("in Multitrack, with no time selection, the selected clip")
    {
        T::open(*app, app.writeTone("song", 2.0));
        const int track = T::selectedTrack(*app);
        REQUIRE(T::history(*app).current().tracks[(size_t) track].clips.size() == 1);

        REQUIRE(T::press(*app, deleteKey));
        REQUIRE(T::history(*app).current().tracks[(size_t) track].clips.empty());
    }
}

// ---- files dropped on the timeline

TEST_CASE("A file dropped on a track's lane goes on that track, and below the tracks on a new one", "[app][drop]")
{
    AppFixture app;
    auto&       view   = T::arrangement(*app);
    auto&       target = static_cast<juce::FileDragAndDropTarget&>(view);
    const float top    = view.rulerHeightForTesting();
    const float lane   = view.laneHeightForTesting();
    const int   x      = (int) view.gutterWidthForTesting() + 100;
    const auto  tracks = T::history(*app).current().tracks.size();

    const juce::StringArray first { app.writeTone("first", 1.0).getFullPathName() };
    target.filesDropped(first, x, (int) (top + lane * 0.5f)); // on the first track
    REQUIRE(T::history(*app).current().tracks.size() == tracks);
    REQUIRE(T::history(*app).current().tracks.front().clips.size() == 1);

    const juce::StringArray second { app.writeTone("second", 1.0).getFullPathName() };
    target.filesDropped(second, x, (int) (top + lane * ((float) tracks + 0.5f))); // the empty lane below
    REQUIRE(T::history(*app).current().tracks.size() == tracks + 1);
    REQUIRE_FALSE(T::history(*app).current().tracks.back().waveformOnly); // Multitrack's, not the editor's
}

// ---- zooming the timeline

TEST_CASE("The Tracks zoom control zooms in, out and to fit", "[app][zoom]")
{
    AppFixture app;
    T::open(*app, app.writeTone("song", 8.0));
    auto&       view = T::arrangement(*app);
    auto&       zoom = T::tracksZoom(*app);
    const float was  = view.zoom();

    zoom.onZoomIn();
    REQUIRE(view.zoom() > was);
    zoom.onZoomOut();
    zoom.onZoomOut();
    REQUIRE(view.zoom() < was);

    zoom.onFit();
    REQUIRE(view.zoom() != was); // eight seconds don't fill the view at x1 exactly
    REQUIRE(zoom.position() > 0.0);
    REQUIRE(zoom.position() < 1.0);
}

TEST_CASE("Scrolling zooms the timeline about the mouse", "[app][zoom]")
{
    AppFixture app;
    T::open(*app, app.writeTone("song", 8.0));
    auto& view     = T::arrangement(*app);
    auto& viewport = T::tracksViewport(*app);
    REQUIRE(viewport.getViewWidth() > 0);

    const float  anchor = view.gutterWidthForTesting() + 300.0f;
    const double beat   = view.beatForXForTesting(anchor);
    const int    onView = (int) anchor - viewport.getViewPositionX();
    const float  was    = view.zoom();

    view.onZoomWheel(1.0f, anchor);
    REQUIRE(view.zoom() > was);

    // The beat that was under the mouse is still under it.
    const float nowAt = view.geometry().xForBeat(beat) - (float) viewport.getViewPositionX();
    REQUIRE(std::abs(nowAt - (float) onView) <= 1.5f);
}

TEST_CASE("Save writes over a long file the engine is streaming, unedited but for its gain", "[app][waveform][save]")
{
    // The hardest case for Windows: the clip plays the file itself, so the
    // engine's stream has it open right up to the save.
    AppFixture app;
    T::workspace(*app, layouts::Workspace::AudioEditing);
    const auto file = app.writeTone("long", 61.0);
    T::open(*app, file);
    T::setGainDb(*app, -6.0f);
    REQUIRE(T::selectedClip(*app)->audioFile == file.getFullPathName().toStdString());

    T::save(*app);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    REQUIRE(reader != nullptr);
    juce::Range<float> level[2];
    reader->readMaxLevels(0, reader->lengthInSamples, level, 2);
    REQUIRE(std::abs(level[0].getEnd() - 0.5f * juce::Decibels::decibelsToGain(-6.0f)) < 0.01f); // the gain is in it
    REQUIRE(T::selectedClip(*app)->gainDb == 0.0f);                                            // and not applied twice
    REQUIRE_FALSE(T::modified(*app, *waveformTrack(*app)));
}

TEST_CASE("A long file open in the Waveform editor doesn't lengthen the song", "[app][waveform]")
{
    // The song ends where its arrangement does: that's what an export of the
    // whole song renders, where play stops, and what Fit fits. A file open
    // only in the Waveform editor isn't part of it, however long it is.
    AppFixture app;
    T::open(*app, app.writeTone("song", 2.0));
    const double songEnd = T::songEndBeats(*app);
    const double viewEnd = T::arrangement(*app).arrangedEndBeats();
    REQUIRE(songEnd > 0.0);

    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("long take", 30.0));
    T::workspace(*app, layouts::Workspace::MusicCreation);

    REQUIRE(T::songEndBeats(*app) == songEnd);
    REQUIRE(T::arrangement(*app).arrangedEndBeats() == viewEnd);
}

TEST_CASE("A Multitrack time selection never takes in a file open in the Waveform editor", "[app][waveform]")
{
    // Tracks in document order: a Multitrack one, the Waveform file, another
    // Multitrack one - so the Waveform file sits between two lanes that a
    // drag, a region marker or a script can select across.
    AppFixture app;
    T::open(*app, app.writeTone("first", 2.0));
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 2.0));
    const auto waveformClip = waveformTrack(*app)->clips.front();
    T::workspace(*app, layouts::Workspace::MusicCreation);
    T::open(*app, app.writeTone("second", 2.0));

    model::TimeSelection everything { 0.0, 2.0, {} };
    for (const auto& track : T::history(*app).current().tracks)
        everything.trackIds.push_back(track.id);
    T::setTimeSelection(*app, everything);
    REQUIRE(T::run(*app, commands::deleteAudio));

    REQUIRE(waveformTrack(*app)->clips.size() == 1);
    REQUIRE(waveformTrack(*app)->clips.front() == waveformClip);
}

TEST_CASE("Moving between tracks in Multitrack steps over files open in the Waveform editor", "[app][waveform][keys]")
{
    AppFixture app;
    const int first = 0; // the new project's own track
    T::workspace(*app, layouts::Workspace::AudioEditing);
    T::open(*app, app.writeTone("take", 1.0)); // second in the document, hidden in Multitrack
    T::workspace(*app, layouts::Workspace::MusicCreation);
    T::open(*app, app.writeTone("song", 1.0)); // third
    const int third = T::selectedTrack(*app);
    REQUIRE(T::history(*app).current().tracks[1].waveformOnly);

    T::selectAdjacentTrack(*app, -1);
    REQUIRE(T::selectedTrack(*app) == first);
    T::selectAdjacentTrack(*app, +1);
    REQUIRE(T::selectedTrack(*app) == third);
}

TEST_CASE("Ctrl+scroll moves through the tracks", "[app][zoom]")
{
    AppFixture app;
    for (int i = 0; i < 12; ++i) // more than the view holds
        T::open(*app, app.writeTone("song " + juce::String(i), 1.0));
    auto& view     = T::arrangement(*app);
    auto& viewport = T::tracksViewport(*app);
    viewport.setViewPosition(viewport.getViewPositionX(), 0);
    REQUIRE(view.getHeight() > viewport.getViewHeight());

    const float zoom = view.zoom();
    view.onScrollTracksWheel(-1.0f); // a notch down
    REQUIRE(viewport.getViewPositionY() > 0);
    REQUIRE(view.zoom() == zoom);
}
