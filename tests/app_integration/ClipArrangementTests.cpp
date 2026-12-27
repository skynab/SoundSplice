#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <vector>

#include "AppFixture.h"
#include "CommandTable.h"

using namespace soundsplice;
using T = MainComponentTestAccess;
using Catch::Matchers::WithinAbs;

// Clips arranged in the Multitrack (issue #4's requests): Close Gaps packing a
// track's clips end to end, and several clips selected with Ctrl-click (Cmd on
// a Mac) to move and delete together.

namespace
{
    /** The starts of the clips on @p trackIndex, in timeline order. */
    std::vector<double> startsOn(AppFixture& app, int trackIndex)
    {
        std::vector<double> starts;
        for (const auto& clip : T::history(*app).current().tracks[(size_t) trackIndex].clips)
            starts.push_back(clip.startBeats);
        std::sort(starts.begin(), starts.end());
        return starts;
    }

    void requireStarts(AppFixture& app, int trackIndex, const std::vector<double>& expected)
    {
        const auto starts = startsOn(app, trackIndex);
        REQUIRE(starts.size() == expected.size());
        for (size_t i = 0; i < starts.size(); ++i)
        {
            INFO("clip " << i);
            REQUIRE_THAT(starts[i], WithinAbs(expected[i], 1.0e-3)); // a drag lands where a pixel does
        }
    }

    /** The track the last import made or used: the one selected after it. */
    int importedTrack(AppFixture& app) { return T::selectedTrack(*app); }

    /** A press and release on the arrangement at @p beat on @p trackIndex's
        lane, dragged to @p toBeat, with @p mods held: what the mouse does. */
    void gesture(AppFixture& app, int trackIndex, double beat, double toBeat, juce::ModifierKeys mods = {})
    {
        auto& view = T::arrangement(*app);

        float y = -1.0f;
        for (float at = view.rulerHeightForTesting() + view.laneHeightForTesting() * 0.5f; at < 4000.0f;
             at += view.laneHeightForTesting())
            if (view.trackAtYForTesting(at) == trackIndex)
            {
                y = at;
                break;
            }
        REQUIRE(y > 0.0f);

        const float  left      = view.gutterWidthForTesting();
        const double atLeft    = view.beatForXForTesting(left);
        const double perPixels = view.beatForXForTesting(left + 100.0f) - atLeft;
        const auto   xFor      = [&](double b) { return left + (float) ((b - atLeft) / perPixels * 100.0); };

        const juce::Point<float> from { xFor(beat), y }, to { xFor(toBeat), y };
        const auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now    = juce::Time::getCurrentTime();
        const auto event  = [&](juce::Point<float> position)
        {
            return juce::MouseEvent(source, position, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view, now, from, now, 1, false);
        };

        auto& component = static_cast<juce::Component&>(view);
        component.mouseDown(event(from));
        if (to != from)
            component.mouseDrag(event(to));
        component.mouseUp(event(to));
    }

    void click(AppFixture& app, int trackIndex, double beat) { gesture(app, trackIndex, beat, beat); }

    void ctrlClick(AppFixture& app, int trackIndex, double beat)
    {
        gesture(app, trackIndex, beat, beat, juce::ModifierKeys(juce::ModifierKeys::commandModifier));
    }
}

TEST_CASE("Close Gaps packs the selected track's clips end to end, as one undo step", "[app][multitrack][arrange]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    const auto tone = app.writeTone("tone", 1.0); // two beats at 120 bpm

    T::importAt(*app, tone, 0.0, -1);
    const int track = importedTrack(app);
    T::importAt(*app, app.writeTone("second", 1.0), 6.0, track);
    T::importAt(*app, app.writeTone("third", 1.0), 12.0, track);
    requireStarts(app, track, { 0.0, 6.0, 12.0 });

    T::selectTrack(*app, track);
    REQUIRE(T::run(*app, commands::closeGaps));
    requireStarts(app, track, { 0.0, 2.0, 4.0 });

    // Nothing left to close: no step is added for it.
    REQUIRE(T::run(*app, commands::closeGaps));
    REQUIRE(T::run(*app, commands::undo));
    requireStarts(app, track, { 0.0, 6.0, 12.0 });
}

TEST_CASE("Ctrl-click selects several clips; a drag on one moves them all, and Delete takes them all",
          "[app][multitrack][arrange]")
{
    AppFixture app;
    T::workspace(*app, layouts::Workspace::MusicCreation);
    // A beat wide enough to grab a clip's middle, and no grid to round a drag
    // to whatever the time format's is.
    T::arrangement(*app).setZoom(1.0f);
    T::arrangement(*app).setSnapToGrid(false);

    T::importAt(*app, app.writeTone("a", 1.0), 0.0, -1);
    const int first = importedTrack(app);
    T::importAt(*app, app.writeTone("left", 1.0), 10.0, first); // stays out of the selection
    T::importAt(*app, app.writeTone("b", 1.0), 4.0, -1);
    const int second = importedTrack(app);
    REQUIRE(first != second);

    // A click selects one clip; Ctrl-click adds another, on another track.
    click(app, first, 1.0);
    ctrlClick(app, second, 5.0);
    REQUIRE(T::arrangement(*app).selectedClipIds().size() == 2);

    // Dragged two beats along by the first: both go, the one left out doesn't.
    gesture(app, first, 1.0, 3.0);
    requireStarts(app, first, { 2.0, 10.0 });
    requireStarts(app, second, { 6.0 });
    REQUIRE(T::arrangement(*app).selectedClipIds().size() == 2);

    // One step: undone together.
    REQUIRE(T::run(*app, commands::undo));
    requireStarts(app, first, { 0.0, 10.0 });
    requireStarts(app, second, { 4.0 });

    // Nudged together, by the keyboard.
    REQUIRE(T::arrangement(*app).selectedClipIds().size() == 2);
    REQUIRE(T::run(*app, commands::nudgeClipLater));
    requireStarts(app, first, { 1.0, 10.0 });
    requireStarts(app, second, { 5.0 });

    // Delete Clip takes every selected clip, and only them.
    REQUIRE(T::run(*app, commands::deleteClip));
    requireStarts(app, first, { 10.0 });
    requireStarts(app, second, {});

    // A plain click on one of several selected selects just that one.
    T::importAt(*app, app.writeTone("c", 1.0), 0.0, first);
    click(app, first, 1.0);
    ctrlClick(app, first, 11.0);
    REQUIRE(T::arrangement(*app).selectedClipIds().size() == 2);
    click(app, first, 11.0);
    REQUIRE(T::arrangement(*app).selectedClipIds().size() == 1);
}
