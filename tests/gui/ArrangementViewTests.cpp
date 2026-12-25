#include <catch2/catch_test_macros.hpp>

#include <juce_gui_basics/juce_gui_basics.h>

#include <app/ArrangementView.h>
#include <app/TrackColours.h>

#include <algorithm>
#include <cmath>
#include <string>

using namespace soundsplice;

namespace
{
    struct JuceFixture
    {
        juce::ScopedJuceInitialiser_GUI juce;
    };
}

TEST_CASE("Timeline zoom stays inside its range", "[gui][arrangement]")
{
    JuceFixture fixture;
    ArrangementView view;

    view.setZoom(1000.0f);
    REQUIRE(view.zoom() == ArrangementView::kMaxZoom);

    view.setZoom(0.0f);
    REQUIRE(view.zoom() == ArrangementView::kMinZoom);
}

TEST_CASE("The zoom buttons know when they would do nothing", "[gui][arrangement]")
{
    // This is what greys them out. A button that silently does nothing at the
    // limit is indistinguishable from one that's broken — which is roughly
    // what "I don't understand what these are doing" describes.
    JuceFixture fixture;
    ArrangementView view;

    view.setZoom(ArrangementView::kMaxZoom);
    REQUIRE_FALSE(view.canZoomIn());
    REQUIRE(view.canZoomOut());

    view.setZoom(ArrangementView::kMinZoom);
    REQUIRE(view.canZoomIn());
    REQUIRE_FALSE(view.canZoomOut());

    view.setZoom(1.0f);
    REQUIRE(view.canZoomIn());
    REQUIRE(view.canZoomOut());
}

TEST_CASE("Zooming changes how much timeline a pixel covers", "[gui][arrangement]")
{
    // The whole point of the control: if this didn't change, the buttons
    // really would be doing nothing.
    JuceFixture fixture;
    ArrangementView view;
    view.setSize(800, 400);

    view.setZoom(1.0f);
    const double beatAtMiddleNormal = view.beatForXForTesting(400.0f);

    view.setZoom(2.0f);
    const double beatAtMiddleZoomed = view.beatForXForTesting(400.0f);

    REQUIRE(beatAtMiddleZoomed < beatAtMiddleNormal);
}

namespace
{
    /** A song with @p count tracks, each holding one clip. */
    model::Song songWithTracks(int count)
    {
        model::Song song;
        for (int i = 0; i < count; ++i)
        {
            const int id = model::addTrack(song, model::TrackType::Audio,
                                           "Track " + std::to_string(i + 1)).id;
            model::Clip clip;
            clip.lengthBeats = 4.0;
            model::addClip(song, id, clip);
        }
        return song;
    }

    std::unique_ptr<ArrangementView> viewWith(int trackCount)
    {
        auto view = std::make_unique<ArrangementView>();
        view->setVisible(true);
        view->setSize(900, 500);
        view->setSong(songWithTracks(trackCount));
        return view;
    }
}

TEST_CASE("Every track gets a mute button, inside the gutter", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(4);

    for (int i = 0; i < 4; ++i)
    {
        const auto bounds = view->muteButtonBoundsForTesting(i);
        INFO("track " << i << " mute at " << bounds.toString());

        REQUIRE(bounds.getWidth() > 0.0f);
        REQUIRE(bounds.getHeight() > 0.0f);
        REQUIRE(bounds.getRight() <= view->gutterWidthForTesting()); // clear of the timeline
        REQUIRE(bounds.getX() >= 0.0f);
    }
}

TEST_CASE("Mute buttons don't overlap each other", "[gui][arrangement]")
{
    // One per lane: overlapping ones would mute the wrong track at the edges.
    JuceFixture fixture;
    auto view = viewWith(5);

    for (int i = 1; i < 5; ++i)
    {
        const auto above = view->muteButtonBoundsForTesting(i - 1);
        const auto here  = view->muteButtonBoundsForTesting(i);
        INFO("tracks " << (i - 1) << " and " << i);
        REQUIRE(here.getY() >= above.getBottom());
    }
}

TEST_CASE("A click on a mute button reports that track and no other", "[gui][arrangement]")
{
    // The hit-test and the painting must agree about where the button is.
    // Worked out separately they drift, and the control responds somewhere
    // other than where it's drawn.
    JuceFixture fixture;
    auto view = viewWith(4);

    for (int i = 0; i < 4; ++i)
    {
        const auto centre = view->muteButtonBoundsForTesting(i).getCentre();
        INFO("track " << i << " centre " << centre.toString());
        REQUIRE(view->muteButtonAtForTesting(centre) == i);
    }
}

TEST_CASE("A click on the timeline is not a mute", "[gui][arrangement]")
{
    // The gutter check runs before the clip hit-test, so it must not claim
    // anything outside the gutter — otherwise clicking a clip would mute.
    JuceFixture fixture;
    auto view = viewWith(3);

    const float laneY = view->muteButtonBoundsForTesting(1).getCentreY();
    REQUIRE(view->muteButtonAtForTesting({ view->gutterWidthForTesting() + 50.0f, laneY }) == -1);
    REQUIRE(view->muteButtonAtForTesting({ 400.0f, laneY }) == -1);
}

TEST_CASE("A click in the gutter but off a button is not a mute", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(3);

    // Over the track name, well left of the button.
    const float laneY = view->muteButtonBoundsForTesting(0).getCentreY();
    REQUIRE(view->muteButtonAtForTesting({ 10.0f, laneY }) == -1);
}

TEST_CASE("The gear sits beside the mute without overlapping it", "[gui][arrangement]")
{
    // mouseDown checks mute first, so any overlap makes the gear unreachable
    // in exactly that region — a button that works everywhere except where
    // it's drawn.
    JuceFixture fixture;
    auto view = viewWith(4);

    for (int i = 0; i < 4; ++i)
    {
        const auto mute = view->muteButtonBoundsForTesting(i);
        const auto gear = view->gearButtonBoundsForTesting(i);

        INFO("track " << i << " mute " << mute.toString() << " gear " << gear.toString());
        REQUIRE_FALSE(mute.intersects(gear));
        REQUIRE(gear.getRight() <= view->gutterWidthForTesting());
        REQUIRE(gear.getWidth() > 0.0f);
    }
}

TEST_CASE("A click on the gear reports that track, and mute doesn't claim it", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(4);

    for (int i = 0; i < 4; ++i)
    {
        const auto centre = view->gearButtonBoundsForTesting(i).getCentre();
        INFO("track " << i);
        REQUIRE(view->gearButtonAtForTesting(centre) == i);
        REQUIRE(view->muteButtonAtForTesting(centre) == -1); // checked first, must not win here
    }
}

TEST_CASE("The gear claims nothing outside itself", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(3);

    const float laneY = view->gearButtonBoundsForTesting(1).getCentreY();
    REQUIRE(view->gearButtonAtForTesting({ 10.0f, laneY }) == -1);                                  // the name
    REQUIRE(view->gearButtonAtForTesting({ view->gutterWidthForTesting() + 40.0f, laneY }) == -1);   // the timeline
    REQUIRE(view->gearButtonAtForTesting(view->muteButtonBoundsForTesting(1).getCentre()) == -1);
}

TEST_CASE("Every track type has a tag, and they are distinct", "[gui][arrangement]")
{
    // Renaming a track is only free if something else still says what kind it
    // is. Two types sharing a tag would defeat that for one of them.
    const model::TrackType types[] = { model::TrackType::Audio, model::TrackType::Bus };

    std::vector<std::string> tags;
    for (auto type : types)
    {
        const juce::String tag = trackTypeTag(type);
        INFO("type " << (int) type << " tag " << tag);
        REQUIRE(tag.isNotEmpty());
        REQUIRE(tag.length() <= 4); // it has to fit the badge
        tags.push_back(tag.toStdString());
    }

    std::sort(tags.begin(), tags.end());
    REQUIRE(std::adjacent_find(tags.begin(), tags.end()) == tags.end());
}

TEST_CASE("The default colour leaves a track looking as it always did", "[gui][arrangement]")
{
    // Colour 0 means "untouched", and an existing project must not change
    // appearance because the feature was added.
    REQUIRE(trackColour(0) == juce::Colour(kDefaultTrackColour));
    REQUIRE(trackColour(0xff36618e) == juce::Colour(0xff36618e));
}

TEST_CASE("The palette offers distinguishable colours", "[gui][arrangement]")
{
    // The point of a fixed palette rather than a picker is telling parts
    // apart; two entries that look alike would waste a slot.
    for (int i = 1; i < kNumTrackColours; ++i)
    {
        for (int j = i + 1; j < kNumTrackColours; ++j)
        {
            const auto a = juce::Colour(kTrackColours[i].argb);
            const auto b = juce::Colour(kTrackColours[j].argb);
            INFO(kTrackColours[i].name << " vs " << kTrackColours[j].name);
            REQUIRE(std::abs(a.getHue() - b.getHue()) > 0.03f);
        }
    }
}

TEST_CASE("The gear is drawn smaller than the area it responds to", "[gui][arrangement]")
{
    // The gear's artwork is square and fills its box, while the speaker
    // beside it is wider than tall and fills only part of one — at equal box
    // sizes the gear reads as the heaviest thing in the gutter. It is drawn
    // smaller deliberately, and the hit target is deliberately not, so
    // shrinking the glyph doesn't make the button harder to hit.
    JuceFixture fixture;
    auto view = viewWith(2);

    const float glyph = ArrangementView::gearGlyphSizeForTesting();
    const float hit   = ArrangementView::muteSizeForTesting();

    REQUIRE(glyph < hit);
    REQUIRE(glyph >= 8.0f); // still legible as a gear rather than a dot

    // Mute is drawn inside its hit area too, and larger than the gear: it is
    // the control, the gear is settings.
    const float mute = ArrangementView::muteGlyphSizeForTesting();
    REQUIRE(mute < hit);
    REQUIRE(mute > glyph);

    for (int i = 0; i < 2; ++i)
    {
        const auto bounds = view->gearButtonBoundsForTesting(i);
        INFO("track " << i << " hit area " << bounds.toString());
        REQUIRE(bounds.getWidth() == hit);   // unchanged by the glyph shrinking
        REQUIRE(bounds.getHeight() == hit);
    }
}

TEST_CASE("The ruler is a scrub target, the gutter above it isn't", "[gui][arrangement]")
{
    // The strip over the gutter is above the track names, not above any part
    // of the timeline, so there is no position for it to scrub to.
    JuceFixture fixture;
    auto view = viewWith(2);

    const float rulerY = view->rulerHeightForTesting() * 0.5f;
    const float gutter = view->gutterWidthForTesting();

    REQUIRE(view->isOnRulerForTesting({ gutter + 10.0f, rulerY }));
    REQUIRE(view->isOnRulerForTesting({ gutter + 400.0f, rulerY }));
    REQUIRE_FALSE(view->isOnRulerForTesting({ gutter - 10.0f, rulerY })); // over the names
    REQUIRE_FALSE(view->isOnRulerForTesting({ 4.0f, rulerY }));
}

TEST_CASE("The ruler ends where the lanes begin", "[gui][arrangement]")
{
    // Below the ruler a press belongs to the clips, not to scrubbing.
    JuceFixture fixture;
    auto view = viewWith(2);

    const float x      = view->gutterWidthForTesting() + 50.0f;
    const float height = view->rulerHeightForTesting();

    REQUIRE(view->isOnRulerForTesting({ x, 0.0f }));
    REQUIRE(view->isOnRulerForTesting({ x, height - 0.5f }));
    REQUIRE_FALSE(view->isOnRulerForTesting({ x, height }));
    REQUIRE_FALSE(view->isOnRulerForTesting({ x, height + 20.0f }));
}

TEST_CASE("Scrubbing across the ruler maps to increasing beats", "[gui][arrangement]")
{
    // What the drag actually reports. If this didn't rise with x, dragging
    // would move the playhead somewhere unrelated to the mouse.
    JuceFixture fixture;
    auto view = viewWith(2);
    view->setZoom(1.0f);

    const float gutter = view->gutterWidthForTesting();

    const double atStart  = view->beatForXForTesting(gutter);
    const double atMiddle = view->beatForXForTesting(gutter + 100.0f);
    const double atEnd    = view->beatForXForTesting(gutter + 400.0f);

    REQUIRE(atStart == 0.0);
    REQUIRE(atMiddle > atStart);
    REQUIRE(atEnd > atMiddle);

    // Dragging left of the timeline pins to the start rather than going
    // negative — a playhead before bar 1 isn't a position.
    REQUIRE(view->beatForXForTesting(gutter - 50.0f) == 0.0);
}

TEST_CASE("A point in the gutter maps to the lane it is over", "[gui][arrangement]")
{
    // Alt-dragging a header duplicates that track, so picking the wrong lane
    // here duplicates the wrong track — and the copy looks plausible enough
    // that it might not be noticed until later.
    JuceFixture fixture;
    auto view = viewWith(4);

    const float ruler = view->rulerHeightForTesting();
    const float lane  = view->laneHeightForTesting();

    for (int i = 0; i < 4; ++i)
    {
        const float middle = ruler + lane * (float) i + lane * 0.5f;
        INFO("lane " << i << " at y " << middle);
        REQUIRE(view->trackAtYForTesting(middle) == i);
    }
}

TEST_CASE("Lane boundaries belong to the lane below them", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(3);

    const float ruler = view->rulerHeightForTesting();
    const float lane  = view->laneHeightForTesting();

    REQUIRE(view->trackAtYForTesting(ruler) == 0);                    // first pixel of lane 0
    REQUIRE(view->trackAtYForTesting(ruler + lane - 0.5f) == 0);      // last of lane 0
    REQUIRE(view->trackAtYForTesting(ruler + lane) == 1);             // first of lane 1
}

TEST_CASE("The ruler and the space past the last lane are not tracks", "[gui][arrangement]")
{
    // Alt-dragging above or below the tracks must duplicate nothing rather
    // than clamping onto the nearest one.
    JuceFixture fixture;
    auto view = viewWith(2);

    const float ruler = view->rulerHeightForTesting();
    const float lane  = view->laneHeightForTesting();

    REQUIRE(view->trackAtYForTesting(0.0f) == -1);
    REQUIRE(view->trackAtYForTesting(ruler - 0.5f) == -1);
    REQUIRE(view->trackAtYForTesting(ruler + lane * 2.0f) == -1);      // just past the last
    REQUIRE(view->trackAtYForTesting(ruler + lane * 50.0f) == -1);
}

TEST_CASE("A clip can only be dragged from one audio track to another", "[gui][arrangement]")
{
    // A bus holds no clips, so it can neither give nor take one.
    using Type = model::TrackType;

    REQUIRE(ArrangementView::typesAreCompatibleForClipMoveForTesting(Type::Audio, Type::Audio));
    REQUIRE_FALSE(ArrangementView::typesAreCompatibleForClipMoveForTesting(Type::Audio, Type::Bus));
    REQUIRE_FALSE(ArrangementView::typesAreCompatibleForClipMoveForTesting(Type::Bus, Type::Audio));
    REQUIRE_FALSE(ArrangementView::typesAreCompatibleForClipMoveForTesting(Type::Bus, Type::Bus));
}

namespace
{
    /** A song with @p count tracks of mixed types, for exercising
        cross-track drag compatibility end to end. Tracks 0 and 1 are audio,
        a clip each (compatible with each other); track 2, if present, is a
        bus (incompatible with the other two). */
    model::Song mixedTypeSongWithTracks(int count)
    {
        model::Song song;
        for (int i = 0; i < count; ++i)
        {
            const auto type = i == 2 ? model::TrackType::Bus : model::TrackType::Audio;
            const int  id   = model::addTrack(song, type, "Track " + std::to_string(i + 1)).id;
            if (type == model::TrackType::Bus)
                continue;
            model::Clip clip;
            clip.lengthBeats = 4.0;
            model::addClip(song, id, clip);
        }
        return song;
    }
}

namespace
{
    /** A synthetic mouse event at @p position, with @p mouseDownPosition as
        where the gesture started, so a drag sequence (down at one point, up
        at another) is expressible, not just a single click. */
    juce::MouseEvent dragEventAt(juce::Component& target, juce::Point<float> position,
                                 juce::Point<float> mouseDownPosition,
                                 juce::ModifierKeys mods = juce::ModifierKeys())
    {
        const auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now     = juce::Time::getCurrentTime();
        return juce::MouseEvent(source, position, mods, 1.0f,
                                0.0f, 0.0f, 0.0f, 0.0f, &target, &target,
                                now, mouseDownPosition, now, 1, false);
    }

    /** ArrangementView's mouseDown/mouseDrag/mouseUp overrides are private
        (they only need to be reachable as juce::Component event-handler
        overrides, not as part of this class's own public surface) - a test
        driving them synthetically dispatches through the base class
        reference instead of adding test-only public access to the
        production class. */
    void sendMouseDown(ArrangementView& view, const juce::MouseEvent& e) { static_cast<juce::Component&>(view).mouseDown(e); }
    void sendMouseDrag(ArrangementView& view, const juce::MouseEvent& e) { static_cast<juce::Component&>(view).mouseDrag(e); }
    void sendMouseUp(ArrangementView& view, const juce::MouseEvent& e)   { static_cast<juce::Component&>(view).mouseUp(e); }
}

TEST_CASE("Dragging a clip onto a compatible track fires onClipMovedToTrack, not onClipMoved",
          "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = std::make_unique<ArrangementView>();
    view->setVisible(true);
    view->setSize(900, 500);
    view->setSong(mixedTypeSongWithTracks(3)); // 0: audio, 1: audio, 2: bus
    view->setZoom(1.0f);

    bool movedSameTrack = false;
    int  destTrack = -1, srcTrack = -1, srcClip = -1;
    view->onClipMoved = [&](int, int, double) { movedSameTrack = true; };
    view->onClipMovedToTrack = [&](int s, int c, int d, double) { srcTrack = s; srcClip = c; destTrack = d; };

    const float lane0Y = view->rulerHeightForTesting() + view->laneHeightForTesting() * 0.5f;
    const float lane1Y = view->rulerHeightForTesting() + view->laneHeightForTesting() * 1.5f;
    const float clipX  = view->gutterWidthForTesting() + 20.0f; // inside the one clip on track 0, away from its resize edge

    const juce::Point<float> grab { clipX, lane0Y };
    sendMouseDown(*view, dragEventAt(*view, grab, grab));
    sendMouseDrag(*view, dragEventAt(*view, { clipX, lane1Y }, grab));
    sendMouseUp(*view, dragEventAt(*view, { clipX, lane1Y }, grab));

    REQUIRE_FALSE(movedSameTrack);
    REQUIRE(srcTrack == 0);
    REQUIRE(srcClip == 0);
    REQUIRE(destTrack == 1);
}

TEST_CASE("Dragging across empty lanes selects time on every lane it crosses", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(4); // each track's one clip covers beats 0-4
    view->setZoom(1.0f);

    int                  changes = 0;
    bool                 seeked  = false;
    model::TimeSelection latest;
    view->onTimeSelectionChanged = [&](const model::TimeSelection& s) { latest = s; ++changes; };
    view->onSeek                 = [&](double) { seeked = true; };

    const float lane0Y = view->rulerHeightForTesting() + view->laneHeightForTesting() * 0.5f;
    const float lane2Y = view->rulerHeightForTesting() + view->laneHeightForTesting() * 2.5f;

    // Well right of the clips, so both ends are in empty space.
    const juce::Point<float> press { 700.0f, lane2Y };
    sendMouseDown(*view, dragEventAt(*view, press, press));

    // A press alone is a cursor on its lane, and still moves the playhead.
    REQUIRE(seeked);
    REQUIRE(latest.hasTracks());
    REQUIRE(latest.isEmpty());
    REQUIRE(latest.trackIds.size() == 1);

    sendMouseDrag(*view, dragEventAt(*view, { 500.0f, lane0Y }, press));
    sendMouseUp(*view, dragEventAt(*view, { 500.0f, lane0Y }, press));

    const auto& selection = view->timeSelection();
    REQUIRE(selection == latest);
    REQUIRE(selection.trackIds.size() == 3); // lanes 2, 1 and 0
    REQUIRE(selection.startBeats < selection.endBeats);
    REQUIRE(selection.startBeats > 4.0);

    // Snapped to whole beats, as a clip edge would be.
    REQUIRE(selection.startBeats == std::round(selection.startBeats));
    REQUIRE(selection.endBeats == std::round(selection.endBeats));

    // Picking up a clip clears it.
    const int before = changes;
    const juce::Point<float> onClip { view->gutterWidthForTesting() + 20.0f, lane0Y };
    sendMouseDown(*view, dragEventAt(*view, onClip, onClip));
    sendMouseUp(*view, dragEventAt(*view, onClip, onClip));

    REQUIRE(changes == before + 1);
    REQUIRE_FALSE(view->timeSelection().hasTracks());
}

TEST_CASE("A range marker is selected by a click and moved by a drag", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = std::make_unique<ArrangementView>();
    view->setVisible(true);
    view->setSize(900, 500);
    view->setZoom(1.0f);

    auto song = songWithTracks(2);
    const int markerId = model::addMarker(song, 8.0, 4.0, "Verse");
    view->setSong(song);

    // Beats to x, from the view's own mapping.
    const float  gutter      = view->gutterWidthForTesting();
    const double beatAt100px = view->beatForXForTesting(gutter + 100.0f) - view->beatForXForTesting(gutter);
    const auto   xForBeat    = [&](double beat) { return gutter + (float) ((beat - view->beatForXForTesting(gutter)) * 100.0 / beatAt100px); };
    const float  rulerY      = view->rulerHeightForTesting() * 0.5f;

    double               seekedTo = -1.0;
    int                  movedId  = -1;
    double               movedTo  = -1.0;
    model::TimeSelection selection;
    view->onSeek                 = [&](double beat) { seekedTo = beat; };
    view->onMarkerMoved          = [&](int id, double beat) { movedId = id; movedTo = beat; };
    view->onTimeSelectionChanged = [&](const model::TimeSelection& s) { selection = s; };

    SECTION("a click goes to it and selects its range on every track")
    {
        const juce::Point<float> press { xForBeat(9.0), rulerY };
        sendMouseDown(*view, dragEventAt(*view, press, press));
        sendMouseUp(*view, dragEventAt(*view, press, press));

        REQUIRE(movedId == -1);
        REQUIRE(seekedTo == 8.0);
        REQUIRE(selection.startBeats == 8.0);
        REQUIRE(selection.endBeats == 12.0);
        REQUIRE(selection.trackIds.size() == 2);
    }

    SECTION("a drag moves it, snapped to the grid, without scrubbing")
    {
        const juce::Point<float> press { xForBeat(9.0), rulerY };
        sendMouseDown(*view, dragEventAt(*view, press, press));
        sendMouseDrag(*view, dragEventAt(*view, { xForBeat(13.1), rulerY }, press));
        sendMouseUp(*view, dragEventAt(*view, { xForBeat(13.1), rulerY }, press));

        REQUIRE(movedId == markerId);
        REQUIRE(movedTo == 12.0);
        REQUIRE(seekedTo == -1.0);
        REQUIRE_FALSE(selection.hasTracks());
    }
}

TEST_CASE("With volume curves shown, a click on an audio clip adds a point and a drag moves it", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = std::make_unique<ArrangementView>();
    view->setVisible(true);
    view->setSize(900, 500);
    view->setZoom(1.0f);

    model::Song song;
    song.bpm = 120.0;
    const int trackId = model::addTrack(song, model::TrackType::Audio, "Voice").id;

    model::Clip clip;
    clip.audioFile           = "voice.wav";
    clip.lengthBeats         = 16.0;
    clip.sourceOffsetSeconds = 1.0;
    model::addClip(song, trackId, clip);

    view->setSong(song);
    view->setShowEnvelopes(true);

    const float  gutter      = view->gutterWidthForTesting();
    const double beatAt100px = view->beatForXForTesting(gutter + 100.0f) - view->beatForXForTesting(gutter);
    const auto   xForBeat    = [&](double beat) { return gutter + (float) (beat * 100.0 / beatAt100px); };
    const float  clipTop     = view->rulerHeightForTesting() + 3.0f;
    const float  clipHeight  = view->laneHeightForTesting() - 6.0f;

    int                  changes = 0;
    engine::ClipEnvelope latest;
    view->onClipEnvelopeChanged = [&](int, int, const engine::ClipEnvelope& envelope) { latest = envelope; ++changes; };

    // Beat 4 at 120 bpm is 2 s into the clip, 3 s into its file; a quarter of
    // the way down the clip is a gain of 1.5.
    const juce::Point<float> press { xForBeat(4.0), clipTop + clipHeight * 0.25f };
    sendMouseDown(*view, dragEventAt(*view, press, press));
    sendMouseUp(*view, dragEventAt(*view, press, press));

    REQUIRE(changes == 1);
    REQUIRE(latest.points().size() == 1);
    REQUIRE(std::abs(latest.points()[0].seconds - 3.0) < 0.05);
    REQUIRE(std::abs(latest.points()[0].gain - 1.5f) < 0.05f);

    // The owner puts the curve on the clip, as MainComponent does.
    song.tracks[0].clips[0].envelope = latest;
    view->setSong(song);

    // Pressing on the point picks it up rather than adding another.
    const juce::Point<float> bottom { xForBeat(4.0), clipTop + clipHeight };
    sendMouseDown(*view, dragEventAt(*view, press, press));
    sendMouseDrag(*view, dragEventAt(*view, bottom, press));
    sendMouseUp(*view, dragEventAt(*view, bottom, press));

    REQUIRE(changes == 2);
    REQUIRE(latest.points().size() == 1);
    REQUIRE(latest.points()[0].gain == 0.0f);
}

TEST_CASE("Dragging a clip onto an incompatible track is refused", "[gui][arrangement]")
{
    // Track 2 is a bus; tracks 0/1 are audio. The ghost never follows
    // into track 2's lane (see mouseDrag's compatibility gate), so a
    // mouse-up there must still read as "stayed on its own track."
    JuceFixture fixture;
    auto view = std::make_unique<ArrangementView>();
    view->setVisible(true);
    view->setSize(900, 500);
    view->setSong(mixedTypeSongWithTracks(3)); // 0: audio, 1: audio, 2: bus
    view->setZoom(1.0f);

    bool movedToTrack = false;
    bool movedSameTrack = false;
    view->onClipMovedToTrack = [&](int, int, int, double) { movedToTrack = true; };
    view->onClipMoved = [&](int, int, double) { movedSameTrack = true; };

    const float lane0Y = view->rulerHeightForTesting() + view->laneHeightForTesting() * 0.5f;
    const float lane2Y = view->rulerHeightForTesting() + view->laneHeightForTesting() * 2.5f;
    const float clipX  = view->gutterWidthForTesting() + 20.0f;

    const juce::Point<float> grab { clipX, lane0Y };
    sendMouseDown(*view, dragEventAt(*view, grab, grab));
    sendMouseDrag(*view, dragEventAt(*view, { clipX, lane2Y }, grab));
    sendMouseUp(*view, dragEventAt(*view, { clipX, lane2Y }, grab));

    REQUIRE_FALSE(movedToTrack);
    // The x position alone moved (clipX is unchanged here, so onClipMoved
    // shouldn't fire either) - this asserts no cross-track move happened,
    // which is the property under test.
    REQUIRE_FALSE(movedSameTrack);
}

namespace
{
    /** Drags the one clip on track 0 sideways by @p pixels and reports where
        it was dropped, or a negative number if the drag never landed. */
    double dragClipSideways(ArrangementView& view, float pixels)
    {
        double landedOn = -1.0;
        view.onClipMoved = [&](int, int, double startBeats) { landedOn = startBeats; };

        const float laneY = view.rulerHeightForTesting() + view.laneHeightForTesting() * 0.5f;
        const float clipX = view.gutterWidthForTesting() + 20.0f;

        const juce::Point<float> grab { clipX, laneY };
        const juce::Point<float> to   { clipX + pixels, laneY };

        sendMouseDown(view, dragEventAt(view, grab, grab));
        sendMouseDrag(view, dragEventAt(view, to, grab));
        sendMouseUp(view, dragEventAt(view, to, grab));

        return landedOn;
    }

    std::unique_ptr<ArrangementView> viewForSnapTest()
    {
        auto view = std::make_unique<ArrangementView>();
        view->setVisible(true);
        view->setSize(900, 500);
        view->setSong(mixedTypeSongWithTracks(2));
        view->setZoom(1.0f);
        return view;
    }
}

TEST_CASE("Snapping is on by default and rounds a drag to whole beats",
          "[gui][arrangement]")
{
    JuceFixture fixture;
    auto        view = viewForSnapTest();

    REQUIRE(view->snapsToGrid());

    // A deliberately fractional distance: at the default zoom this is not a
    // whole number of beats, so an unsnapped drag could not land on one by
    // accident.
    const double landedOn = dragClipSideways(*view, 37.0f);

    INFO("landed on beat " << landedOn);
    REQUIRE(landedOn >= 0.0); // the drag really happened
    REQUIRE(std::abs(landedOn - std::round(landedOn)) < 1.0e-9);
}

TEST_CASE("Turning snapping off lets a clip land off the grid", "[gui][arrangement]")
{
    // The whole point of the option: the same drag that rounded before must
    // now be able to stop between beats.
    JuceFixture fixture;
    auto        view = viewForSnapTest();
    view->setSnapToGrid(false);

    REQUIRE_FALSE(view->snapsToGrid());

    const double landedOn = dragClipSideways(*view, 37.0f);

    INFO("landed on beat " << landedOn);
    REQUIRE(landedOn >= 0.0);
    REQUIRE(std::abs(landedOn - std::round(landedOn)) > 1.0e-9);
}

TEST_CASE("Ctrl-dragging an audio clip slips its audio and leaves it in place", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = std::make_unique<ArrangementView>();
    view->setVisible(true);
    view->setSize(900, 500);

    auto song = mixedTypeSongWithTracks(3); // track 0 is audio
    auto& clip = song.tracks[0].clips.at(0);
    clip.audioFile           = "not-scanned.wav"; // no length known, so only the file's start limits a slip
    clip.sourceOffsetSeconds = 4.0;
    view->setSong(song);
    view->setZoom(1.0f);

    bool   moved  = false;
    int    track  = -1, clipIndex = -1;
    double offset = -1.0;
    view->onClipMoved   = [&](int, int, double) { moved = true; };
    view->onClipSlipped = [&](int t, int c, double seconds) { track = t; clipIndex = c; offset = seconds; };

    const float laneY  = view->rulerHeightForTesting() + view->laneHeightForTesting() * 0.5f;
    const float clipX  = view->gutterWidthForTesting() + 20.0f;
    const auto  ctrl   = juce::ModifierKeys(juce::ModifierKeys::commandModifier);
    const auto  source = juce::Desktop::getInstance().getMainMouseSource();
    const auto  now    = juce::Time::getCurrentTime();
    const juce::Point<float> grab { clipX, laneY };

    const auto eventAt = [&](juce::Point<float> position)
    {
        return juce::MouseEvent(source, position, ctrl, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, view.get(), view.get(),
                                now, grab, now, 1, false);
    };

    sendMouseDown(*view, eventAt(grab));
    sendMouseDrag(*view, eventAt({ clipX + 10.0f, laneY }));
    sendMouseUp(*view, eventAt({ clipX + 10.0f, laneY }));

    REQUIRE_FALSE(moved);
    REQUIRE(track == 0);
    REQUIRE(clipIndex == 0);
    // Dragged right, so the clip shows audio from earlier in its file.
    REQUIRE(offset < 4.0);
    REQUIRE(offset >= 0.0);
}

namespace
{
    /** The x of @p beat on @p view's timeline, from the two points of the
        mapping the view lets the tests read. */
    float xForBeat(const ArrangementView& view, double beat)
    {
        const float  left      = view.gutterWidthForTesting();
        const double atLeft    = view.beatForXForTesting(left);
        const double perPixels = view.beatForXForTesting(left + 100.0f) - atLeft;
        return left + (float) ((beat - atLeft) / perPixels * 100.0);
    }
}

TEST_CASE("A dragged clip's ghost is the clip the drop will leave: its fades go with it, a trim cuts its audio",
          "[gui][arrangement]")
{
    // The ghost's fades and waveform are measured from the clip's start and
    // length, and it used to be drawn with the clip's own while its box moved:
    // a moved clip's fade stayed behind where it had been, and a trimmed one
    // squeezed all its audio into the shorter box.
    JuceFixture fixture;
    auto view = std::make_unique<ArrangementView>();
    view->setVisible(true);
    view->setSize(900, 500);

    model::Song song; // 120 bpm: a beat is half a second
    const int   id = model::addTrack(song, model::TrackType::Audio, "Track 1").id;
    model::Clip clip;
    clip.audioFile        = "not-scanned.wav";
    clip.lengthBeats      = 8.0;
    clip.fades.inSeconds  = 0.5;
    clip.fades.outSeconds = 1.0;
    model::addClip(song, id, clip);
    view->setSong(song);
    view->setZoom(1.0f);

    const float laneY  = view->rulerHeightForTesting() + view->laneHeightForTesting() * 0.5f; // below the fade handles
    const auto  source = juce::Desktop::getInstance().getMainMouseSource();
    const auto  now    = juce::Time::getCurrentTime();
    const auto  drag   = [&](float fromX, float toX)
    {
        const juce::Point<float> grab { fromX, laneY };
        const auto eventAt = [&](juce::Point<float> at)
        {
            return juce::MouseEvent(source, at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, view.get(), view.get(),
                                    now, grab, now, 1, false);
        };
        sendMouseDown(*view, eventAt(grab));
        sendMouseDrag(*view, eventAt({ toX, laneY }));
        return eventAt({ toX, laneY });
    };

    REQUIRE_FALSE(view->draggedClipForTesting().has_value());

    SECTION("Moved along its lane, it's drawn where it would land, fades and all")
    {
        const auto release = drag(xForBeat(*view, 2.0), xForBeat(*view, 6.0));

        const auto ghost = view->draggedClipForTesting();
        REQUIRE(ghost.has_value());
        CHECK(std::abs(ghost->startBeats - 4.0) < 1.0e-6);
        CHECK(std::abs(ghost->lengthBeats - 8.0) < 1.0e-6);
        CHECK(ghost->fades.inSeconds == 0.5);
        CHECK(ghost->fades.outSeconds == 1.0);
        CHECK(ghost->sourceOffsetSeconds == 0.0);
        sendMouseUp(*view, release);
    }

    SECTION("Its right edge trimmed in, its audio is cut where the edge is, not squeezed")
    {
        const auto release = drag(xForBeat(*view, 8.0) - 2.0f, xForBeat(*view, 5.0));

        const auto ghost = view->draggedClipForTesting();
        REQUIRE(ghost.has_value());
        CHECK(std::abs(ghost->startBeats - 0.0) < 1.0e-6);
        CHECK(std::abs(ghost->lengthBeats - 5.0) < 1.0e-6); // 2.5 seconds of its file, from where it started
        CHECK(ghost->sourceOffsetSeconds == 0.0);
        sendMouseUp(*view, release);
    }

    SECTION("Its left edge trimmed in, it starts later in its file, as before")
    {
        const auto release = drag(xForBeat(*view, 0.0) + 2.0f, xForBeat(*view, 2.0));

        const auto ghost = view->draggedClipForTesting();
        REQUIRE(ghost.has_value());
        CHECK(std::abs(ghost->startBeats - 2.0) < 1.0e-6);
        CHECK(std::abs(ghost->lengthBeats - 6.0) < 1.0e-6);
        CHECK(std::abs(ghost->sourceOffsetSeconds - 1.0) < 1.0e-6);
        sendMouseUp(*view, release);
    }

    CHECK_FALSE(view->draggedClipForTesting().has_value());
}

namespace
{
    /** A view of @p song at zoom 1, snapping off, that keeps its selection as
        the app does: a clip reported selected is set back as the selected one. */
    std::unique_ptr<ArrangementView> selectingView(const model::Song& song)
    {
        auto view = std::make_unique<ArrangementView>();
        view->setVisible(true);
        view->setSize(900, 500);
        view->setSong(song);
        view->setZoom(1.0f);
        view->setSnapToGrid(false);
        auto* raw = view.get();
        view->onClipSelected = [raw](int track, int clip) { raw->setSelectedClip(track, clip); };
        view->setSelectedClip(0, 0);
        return view;
    }

    /** A press at @p beat on lane @p lane, moved to @p toBeat and @p toLane,
        with @p mods: released unless @p release is false. */
    void gestureOn(ArrangementView& view, int lane, double beat, double toBeat, juce::ModifierKeys mods = {},
                   bool release = true, int toLane = -1)
    {
        const auto laneY = [&](int l) { return view.rulerHeightForTesting() + view.laneHeightForTesting() * ((float) l + 0.5f); };
        const juce::Point<float> from { xForBeat(view, beat), laneY(lane) };
        const juce::Point<float> to { xForBeat(view, toBeat), laneY(toLane < 0 ? lane : toLane) };
        const auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now    = juce::Time::getCurrentTime();
        const auto event  = [&](juce::Point<float> at)
        {
            return juce::MouseEvent(source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view, now, from, now, 1, false);
        };
        sendMouseDown(view, event(from));
        if (to != from)
            sendMouseDrag(view, event(to));
        if (release)
            sendMouseUp(view, event(to));
    }

    const auto kCtrl = juce::ModifierKeys(juce::ModifierKeys::commandModifier);

    /** Three audio tracks; clips at 0-4 and 8-12 on the first, 2-6 on the second. */
    struct ThreeClips
    {
        model::Song song;
        int         a = 0, b = 0, c = 0;

        ThreeClips()
        {
            for (int i = 0; i < 3; ++i)
                model::addTrack(song, model::TrackType::Audio, "Track " + std::to_string(i + 1));
            const auto add = [this](int track, double start)
            {
                model::Clip clip;
                clip.startBeats  = start;
                clip.lengthBeats = 4.0;
                return model::addClip(song, song.tracks[(size_t) track].id, clip)->id;
            };
            a = add(0, 0.0);
            b = add(0, 8.0);
            c = add(1, 2.0);
        }
    };

    bool holds(const std::vector<int>& ids, int id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }
}

TEST_CASE("Ctrl-click adds a clip to the selection, and again takes it out", "[gui][arrangement]")
{
    JuceFixture fixture;
    ThreeClips  clips;
    auto        view = selectingView(clips.song);
    REQUIRE(view->selectedClipIds() == std::vector<int> { clips.a });

    gestureOn(*view, 1, 4.0, 4.0, kCtrl);
    REQUIRE(view->selectedClipIds().size() == 2);
    REQUIRE(holds(view->selectedClipIds(), clips.a));
    REQUIRE(holds(view->selectedClipIds(), clips.c));

    gestureOn(*view, 0, 10.0, 10.0, kCtrl);
    REQUIRE(view->selectedClipIds().size() == 3);

    gestureOn(*view, 1, 4.0, 4.0, kCtrl); // out again
    REQUIRE(view->selectedClipIds().size() == 2);
    REQUIRE_FALSE(holds(view->selectedClipIds(), clips.c));

    // The last one stays: there's always a clip being worked on.
    gestureOn(*view, 0, 10.0, 10.0, kCtrl);
    gestureOn(*view, 0, 2.0, 2.0, kCtrl);
    REQUIRE(view->selectedClipIds() == std::vector<int> { clips.a });

    // The app choosing a clip that isn't among them makes it the only one.
    gestureOn(*view, 1, 4.0, 4.0, kCtrl);
    view->setSelectedClip(0, 1);
    REQUIRE(view->selectedClipIds() == std::vector<int> { clips.b });
}

TEST_CASE("A drag on one of several selected clips moves them all, along and across", "[gui][arrangement]")
{
    JuceFixture fixture;
    ThreeClips  clips;
    auto        view = selectingView(clips.song);

    std::vector<int> movedIds;
    double           movedBeats  = 0.0;
    int              movedTracks = 99;
    bool             movedOne    = false;
    view->onClipsMoved = [&](const std::vector<int>& ids, double beats, int tracks)
    {
        movedIds    = ids;
        movedBeats  = beats;
        movedTracks = tracks;
    };
    view->onClipMoved        = [&](int, int, double) { movedOne = true; };
    view->onClipMovedToTrack = [&](int, int, int, double) { movedOne = true; };

    gestureOn(*view, 1, 4.0, 4.0, kCtrl); // a and c

    SECTION("Along: both ghosts go together, then one callback with both")
    {
        gestureOn(*view, 0, 2.0, 5.0, {}, false);
        const auto ghosts = view->draggedClipGhostsForTesting();
        REQUIRE(ghosts.size() == 2);
        for (const auto& [lane, clip] : ghosts)
        {
            INFO("clip " << clip.id);
            CHECK(lane == (clip.id == clips.a ? 0 : 1));
            CHECK(std::abs(clip.startBeats - (clip.id == clips.a ? 3.0 : 5.0)) < 1.0e-3);
        }
        // Let go there.
        const juce::Point<float> grab { xForBeat(*view, 2.0), view->rulerHeightForTesting() + view->laneHeightForTesting() * 0.5f };
        const juce::Point<float> there { xForBeat(*view, 5.0), grab.y };
        const auto now = juce::Time::getCurrentTime();
        sendMouseUp(*view, juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), there, juce::ModifierKeys(),
                                            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, view.get(), view.get(), now, grab, now, 1, false));

        REQUIRE_FALSE(movedOne);
        REQUIRE(movedIds.size() == 2);
        REQUIRE(std::abs(movedBeats - 3.0) < 1.0e-3);
        REQUIRE(movedTracks == 0);
    }

    SECTION("Across: down a lane, as far as every one has an audio track to land on")
    {
        gestureOn(*view, 0, 2.0, 2.0, {}, true, 1);
        REQUIRE_FALSE(movedOne);
        REQUIRE(movedTracks == 1);

        // Two lanes down would put c past the last track: along only.
        movedTracks = 99;
        gestureOn(*view, 0, 2.0, 3.0, {}, true, 2);
        REQUIRE(movedTracks == 0);
    }

    SECTION("Back past the start, they stop where the earliest reaches it")
    {
        // a is at the start already, so a drag back moves nothing at all.
        gestureOn(*view, 1, 4.0, 1.0);
        REQUIRE(movedIds.empty());

        // b and c instead: c, at 2, reaches it after two beats of b's five.
        view->setSelectedClip(0, 1);
        gestureOn(*view, 1, 4.0, 4.0, kCtrl);
        REQUIRE(view->selectedClipIds().size() == 2);
        gestureOn(*view, 0, 10.0, 5.0);
        REQUIRE(movedIds.size() == 2);
        REQUIRE(holds(movedIds, clips.b));
        REQUIRE(holds(movedIds, clips.c));
        REQUIRE(std::abs(movedBeats + 2.0) < 1.0e-6);
        REQUIRE(movedTracks == 0);
    }

    SECTION("A click on one of them, without a drag, selects just that one")
    {
        gestureOn(*view, 1, 4.0, 4.0);
        REQUIRE(view->selectedClipIds() == std::vector<int> { clips.c });
        REQUIRE(movedTracks == 99);
    }

    SECTION("Starting a time selection leaves just the one worked on")
    {
        gestureOn(*view, 2, 1.0, 3.0); // an empty lane
        REQUIRE(view->selectedClipIds().size() == 1);
    }
}

TEST_CASE("Take lanes: a click on a row chooses that take, a drag along one swipes it", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = std::make_unique<ArrangementView>();
    view->setVisible(true);
    view->setSize(900, 500);
    view->setZoom(1.0f);

    // One audio clip over beats 0-16 with three takes.
    model::Song song;
    const int   trackId = model::addTrack(song, model::TrackType::Audio, "Vox").id;
    model::Clip clip;
    clip.lengthBeats = 16.0;
    clip.audioFile   = "c.wav";
    clip.takes       = { { "a.wav", 0.0, "One" }, { "b.wav", 0.0, "Two" }, { "c.wav", 0.0, "Three" } };
    clip.activeTake  = 2;
    model::addClip(song, trackId, clip);
    view->setSong(song);
    view->setLaneHeight(app::laneHeightForTakes(3));
    view->setShowTakeLanes(true);

    int    chosenTake = -1, swipedTake = -1, moves = 0;
    double from = -1.0, to = -1.0;
    view->onTakeChosen = [&](int, int, int take) { chosenTake = take; };
    view->onTakeSwiped = [&](int, int take, double f, double t) { swipedTake = take; from = f; to = t; };
    view->onClipMoved  = [&](int, int, double) { ++moves; };

    // Row 1 (the second take) of the clip's box, which starts 3px into the lane.
    const float top  = view->rulerHeightForTesting() + 3.0f;
    const float row1 = top + app::kTakeLaneHeaderHeight + 18.0f * 1.5f;
    const float x    = view->gutterWidthForTesting() + 40.0f;

    const juce::Point<float> press { x, row1 };
    sendMouseDown(*view, dragEventAt(*view, press, press));
    sendMouseUp(*view, dragEventAt(*view, press, press));
    REQUIRE(chosenTake == 1);
    REQUIRE(swipedTake == -1);

    sendMouseDown(*view, dragEventAt(*view, press, press));
    sendMouseDrag(*view, dragEventAt(*view, { x + 150.0f, row1 }, press));
    sendMouseUp(*view, dragEventAt(*view, { x + 150.0f, row1 }, press));
    REQUIRE(swipedTake == 1);
    REQUIRE(from < to);
    REQUIRE(moves == 0);

    // The header still moves the clip.
    const juce::Point<float> header { x, top + 4.0f };
    sendMouseDown(*view, dragEventAt(*view, header, header));
    sendMouseDrag(*view, dragEventAt(*view, { x + 150.0f, header.y }, header));
    sendMouseUp(*view, dragEventAt(*view, { x + 150.0f, header.y }, header));
    REQUIRE(moves == 1);
}

TEST_CASE("Razor areas: Ctrl+Shift-drags add them, a drag inside moves them, a click lets them go",
          "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(3); // each track's one clip covers beats 0-4
    view->setZoom(1.0f);

    model::RazorAreas latest;
    int               changes = 0, moves = 0;
    double            movedBeats  = 0.0;
    int               movedTracks = 0;
    view->onRazorAreasChanged  = [&](const model::RazorAreas& a) { latest = a; ++changes; };
    view->onRazorMoveRequested = [&](double beats, int tracks) { movedBeats = beats; movedTracks = tracks; ++moves; };

    const float lane = view->laneHeightForTesting();
    const float top  = view->rulerHeightForTesting();
    const auto  razor = juce::ModifierKeys(juce::ModifierKeys::shiftModifier | juce::ModifierKeys::commandModifier);

    // Lanes 0 and 1, then a different stretch on lane 2.
    const juce::Point<float> a { 300.0f, top + lane * 0.5f };
    sendMouseDown(*view, dragEventAt(*view, a, a, razor));
    sendMouseDrag(*view, dragEventAt(*view, { 400.0f, top + lane * 1.5f }, a, razor));
    sendMouseUp(*view, dragEventAt(*view, { 400.0f, top + lane * 1.5f }, a, razor));
    REQUIRE(latest.size() == 2);

    const juce::Point<float> b { 500.0f, top + lane * 2.5f };
    sendMouseDown(*view, dragEventAt(*view, b, b, razor));
    sendMouseDrag(*view, dragEventAt(*view, { 650.0f, b.y }, b, razor));
    sendMouseUp(*view, dragEventAt(*view, { 650.0f, b.y }, b, razor));
    REQUIRE(latest.size() == 3);
    REQUIRE(latest[2].startBeats > latest[0].endBeats); // its own stretch
    REQUIRE(view->timeSelection().trackIds.empty());   // not a time selection

    // A drag from inside one moves them all, a lane down.
    const juce::Point<float> grab { 350.0f, top + lane * 0.5f };
    sendMouseDown(*view, dragEventAt(*view, grab, grab));
    sendMouseDrag(*view, dragEventAt(*view, { 450.0f, top + lane * 1.5f }, grab));
    sendMouseUp(*view, dragEventAt(*view, { 450.0f, top + lane * 1.5f }, grab));
    REQUIRE(moves == 1);
    REQUIRE(movedBeats > 0.0);
    REQUIRE(movedTracks == 1);
    REQUIRE(latest.size() == 3); // moving leaves them for the owner to update

    // A click elsewhere lets them go.
    const juce::Point<float> away { 800.0f, top + lane * 0.5f };
    sendMouseDown(*view, dragEventAt(*view, away, away));
    sendMouseUp(*view, dragEventAt(*view, away, away));
    REQUIRE(latest.empty());
}

TEST_CASE("A collapsed folder hides its tracks' lanes, and its triangle toggles it", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = std::make_unique<ArrangementView>();
    view->setVisible(true);
    view->setSize(900, 500);

    auto song = songWithTracks(4);
    model::folderedit::indent(song, 1);
    model::folderedit::indent(song, 2);
    song.tracks[0].folderCollapsed = true;
    view->setSong(song);

    const float top  = view->rulerHeightForTesting();
    const float lane = view->laneHeightForTesting();

    // Lanes: the folder, then track 3; its two tracks are out of sight.
    REQUIRE(view->trackAtYForTesting(top + lane * 0.5f) == 0);
    REQUIRE(view->trackAtYForTesting(top + lane * 1.5f) == 3);
    REQUIRE(view->trackAtYForTesting(top + lane * 2.5f) == -1);
    // Two lanes, and the empty one below them that files are dropped on to
    // make a new track.
    REQUIRE(view->getHeight() == (int) std::ceil(top + lane * 3.0f));

    int toggled = -1;
    view->onFolderToggled = [&](int track) { toggled = track; };
    const juce::Point<float> triangle { 12.0f, top + lane * 0.5f };
    sendMouseDown(*view, dragEventAt(*view, triangle, triangle));
    sendMouseUp(*view, dragEventAt(*view, triangle, triangle));
    REQUIRE(toggled == 0);

    // Open, every lane is back.
    song.tracks[0].folderCollapsed = false;
    view->setSong(song);
    REQUIRE(view->trackAtYForTesting(top + lane * 2.5f) == 2);
}

TEST_CASE("A file dragged over the timeline shows which track it will land on", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(2);
    auto& target = static_cast<juce::FileDragAndDropTarget&>(*view); // the overrides are private

    const float top  = view->rulerHeightForTesting();
    const float lane = view->laneHeightForTesting();
    const int   x    = (int) view->gutterWidthForTesting() + 200;
    // A drop only takes files that are there; what's in one doesn't matter here.
    const juce::TemporaryFile take(".wav");
    REQUIRE(take.getFile().replaceWithText("RIFF"));
    const juce::StringArray files { take.getFile().getFullPathName() };

    int landed = -2;
    view->onFileDropped = [&](const juce::File&, double, int trackIndex) { landed = trackIndex; };

    SECTION("over a track's lane: that track")
    {
        target.fileDragEnter(files, x, (int) (top + lane * 1.5f));
        REQUIRE(view->dropTrackForTesting() == 1);
        target.filesDropped(files, x, (int) (top + lane * 1.5f));
        REQUIRE(landed == 1);
    }

    SECTION("in the empty lane below the tracks: a new track")
    {
        // There's always that lane to drop onto, however many tracks there are.
        REQUIRE((float) view->getHeight() >= top + lane * 3.0f);

        target.fileDragEnter(files, x, (int) (top + lane * 1.5f));
        target.fileDragMove(files, x, (int) (top + lane * 2.5f));
        REQUIRE(view->dropTrackForTesting() == -1);
        target.filesDropped(files, x, (int) (top + lane * 2.5f));
        REQUIRE(landed == -1);
    }
}

TEST_CASE("The wheel zooms over the timeline and scrolls through the tracks over their headers", "[gui][arrangement]")
{
    JuceFixture fixture;
    auto view = viewWith(3);

    int   zooms = 0, trackScrolls = 0;
    float anchor = -1.0f;
    view->onZoomWheel         = [&](float, float x) { ++zooms; anchor = x; };
    view->onScrollTracksWheel = [&](float) { ++trackScrolls; };

    juce::MouseWheelDetails wheel;
    wheel.deltaX = 0.0f;
    wheel.deltaY = 0.25f;
    wheel.isReversed = wheel.isSmooth = wheel.isInertial = false;

    const auto event = [&](float x, juce::ModifierKeys mods)
    {
        const juce::Point<float> at { x, view->rulerHeightForTesting() + 10.0f };
        const auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now    = juce::Time::getCurrentTime();
        return juce::MouseEvent(source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, view.get(), view.get(), now, at, now, 1, false);
    };
    const float timeline = view->gutterWidthForTesting() + 200.0f;
    const float headers  = view->gutterWidthForTesting() * 0.5f;
    auto& component = static_cast<juce::Component&>(*view);

    component.mouseWheelMove(event(timeline, {}), wheel);
    REQUIRE(zooms == 1);
    REQUIRE(anchor == timeline);

    component.mouseWheelMove(event(headers, {}), wheel); // the viewport's: through the tracks
    component.mouseWheelMove(event(timeline, juce::ModifierKeys::shiftModifier), wheel); // along the timeline
    REQUIRE(zooms == 1);

    component.mouseWheelMove(event(timeline, juce::ModifierKeys::commandModifier), wheel);
    REQUIRE(trackScrolls == 1);
    REQUIRE(zooms == 1);

    wheel.deltaY = 0.0f;
    wheel.deltaX = 0.25f; // a sideways swipe
    component.mouseWheelMove(event(timeline, {}), wheel);
    REQUIRE(zooms == 1);
}
