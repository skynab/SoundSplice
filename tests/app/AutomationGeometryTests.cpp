#include <catch2/catch_test_macros.hpp>

#include <app/AutomationGeometry.h>

using namespace soundsplice;

namespace
{
    constexpr float kLaneTop    = 40.0f;
    constexpr float kLaneHeight = 100.0f;

    bool near(float a, float b, float tolerance = 1.0e-4f)
    {
        return std::abs(a - b) < tolerance;
    }
}

TEST_CASE("Higher values sit higher on screen", "[app][automationgeometry]")
{
    // The one property nobody reads the lane without assuming.
    AutomationGeometry geometry;
    const auto range = automationRangeFor(model::TrackParam::Gain);

    const float loud  = geometry.yForValue(1.0f, range, kLaneTop, kLaneHeight);
    const float quiet = geometry.yForValue(0.0f, range, kLaneTop, kLaneHeight);

    REQUIRE(loud < quiet);
}

TEST_CASE("A value round-trips through y and back", "[app][automationgeometry]")
{
    AutomationGeometry geometry;

    for (auto param : { model::TrackParam::Gain, model::TrackParam::Pan })
    {
        const auto range = automationRangeFor(param);

        for (float t : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
        {
            const float value = range.minValue + t * (range.maxValue - range.minValue);
            const float y     = geometry.yForValue(value, range, kLaneTop, kLaneHeight);

            REQUIRE(near(geometry.valueForY(y, range, kLaneTop, kLaneHeight), value, 1.0e-3f));
        }
    }
}

TEST_CASE("The extremes sit inside the lane, not on its edges", "[app][automationgeometry]")
{
    // The margin's whole purpose: a point at full scale must still be drawn
    // and still be grabbable rather than half off the edge.
    AutomationGeometry geometry;
    const auto range = automationRangeFor(model::TrackParam::Pan);

    const float top    = geometry.yForValue(range.maxValue, range, kLaneTop, kLaneHeight);
    const float bottom = geometry.yForValue(range.minValue, range, kLaneTop, kLaneHeight);

    REQUIRE(top > kLaneTop);
    REQUIRE(bottom < kLaneTop + kLaneHeight);
    REQUIRE(near(top, kLaneTop + geometry.verticalMargin));
}

TEST_CASE("Dragging past the lane pins the value at its limit", "[app][automationgeometry]")
{
    // Rather than running off the range, which would write a gain of +40dB
    // from a drag that merely overshot.
    AutomationGeometry geometry;
    const auto range = automationRangeFor(model::TrackParam::Gain);

    REQUIRE(near(geometry.valueForY(kLaneTop - 200.0f, range, kLaneTop, kLaneHeight),
                 range.maxValue));
    REQUIRE(near(geometry.valueForY(kLaneTop + 500.0f, range, kLaneTop, kLaneHeight),
                 range.minValue));
}

TEST_CASE("A value outside the range is clamped on the way in too",
          "[app][automationgeometry]")
{
    AutomationGeometry geometry;
    const auto range = automationRangeFor(model::TrackParam::Gain);

    const float above = geometry.yForValue(100.0f, range, kLaneTop, kLaneHeight);
    REQUIRE(near(above, geometry.yForValue(range.maxValue, range, kLaneTop, kLaneHeight)));
}

TEST_CASE("Gain's centre is unity, not the middle of its range",
          "[app][automationgeometry]")
{
    // 0 dB is what an unautomated track already plays at, so a fresh lane has
    // to start there — and it is deliberately *not* the midpoint of -60..+6.
    const auto range = automationRangeFor(model::TrackParam::Gain);
    REQUIRE(range.defaultValue == 0.0f);
    REQUIRE(range.defaultValue != (range.minValue + range.maxValue) * 0.5f);
}

TEST_CASE("Pan defaults to where the control already sits",
          "[app][automationgeometry]")
{
    REQUIRE(automationRangeFor(model::TrackParam::Pan).defaultValue == 0.0f);  // centre
}

TEST_CASE("Hit-testing is a radius, not a rectangle", "[app][automationgeometry]")
{
    AutomationGeometry geometry;
    geometry.grabRadius = 10.0f;

    REQUIRE(geometry.hitsPoint(100.0f, 100.0f, 100.0f, 100.0f));
    REQUIRE(geometry.hitsPoint(106.0f, 106.0f, 100.0f, 100.0f));  // ~8.5 away
    REQUIRE_FALSE(geometry.hitsPoint(108.0f, 108.0f, 100.0f, 100.0f)); // ~11.3 away
}

TEST_CASE("The grab radius in beats follows the zoom", "[app][automationgeometry]")
{
    // Zoomed in, the same pixel tolerance covers less musical time — otherwise
    // a click at high zoom would grab a point several bars away.
    AutomationGeometry geometry;
    geometry.grabRadius = 8.0f;

    REQUIRE(near((float) geometry.grabRadiusInBeats(16.0f), 0.5f));
    REQUIRE(near((float) geometry.grabRadiusInBeats(64.0f), 0.125f));
    REQUIRE(geometry.grabRadiusInBeats(0.0f) == 0.0);
}

TEST_CASE("A zero-height lane doesn't divide by zero", "[app][automationgeometry]")
{
    AutomationGeometry geometry;
    const auto range = automationRangeFor(model::TrackParam::Pan);

    const float y = geometry.yForValue(0.0f, range, kLaneTop, 0.0f);
    REQUIRE(std::isfinite(y));
    REQUIRE(std::isfinite(geometry.valueForY(y, range, kLaneTop, 0.0f)));
}

TEST_CASE("An effect parameter's range and labels come from its descriptor", "[app][automation]")
{
    const auto* filter = model::descriptorFor(model::EffectKind::Filter);
    const auto& cutoff = *model::paramFor(*filter, "cutoff");
    const auto  range  = automationRangeFor(cutoff, 440.0);
    REQUIRE(range.minValue == 20.0f);
    REQUIRE(range.maxValue == 18000.0f);
    REQUIRE(range.defaultValue == 440.0f); // a new lane starts where the knob is
    REQUIRE(range.topLabel == "18000 Hz");
    REQUIRE(range.bottomLabel == "20 Hz");

    const auto* delay = model::descriptorFor(model::EffectKind::Delay);
    REQUIRE(automationRangeFor(*model::paramFor(*delay, "mix"), 0.3).topLabel == "100 %");

    const auto mode = automationRangeFor(*model::paramFor(*filter, "mode"), 0.0);
    REQUIRE(mode.topLabel == "Band-pass");
    REQUIRE(mode.bottomLabel == "Low-pass");
}

TEST_CASE("An indented parameter is named with its heading", "[app][automation]")
{
    const auto* eq = model::descriptorFor(model::EffectKind::ParametricEq);
    REQUIRE(automationParamName(*eq, 0) == "Band 1");
    REQUIRE(automationParamName(*eq, 1) == "Band 1 Frequency");
    REQUIRE(automationParamName(*eq, 6) == "Band 2 Gain");

    const auto* filter = model::descriptorFor(model::EffectKind::Filter);
    REQUIRE(automationParamName(*filter, 1) == "Cutoff");
}

TEST_CASE("Only a surround angle's lane wraps round", "[app][automationgeometry]")
{
    CHECK(automationWraps(AutomationTarget::track(model::TrackParam::SurroundAngle)));
    CHECK_FALSE(automationWraps(AutomationTarget::track(model::TrackParam::Gain)));
    CHECK_FALSE(automationWraps(AutomationTarget::track(model::TrackParam::Pan)));
    CHECK_FALSE(automationWraps(AutomationTarget::effect(0, model::EffectKind::Filter, "cutoff")));
}

TEST_CASE("A turn across the back runs off one edge of the lane and on at the other", "[app][automationgeometry]")
{
    AutomationGeometry geometry;
    const auto range  = automationRangeFor(model::TrackParam::SurroundAngle);
    const auto y      = [&](float value) { return geometry.yForValue(value, range, kLaneTop, kLaneHeight); };
    const auto lines  = [&](float from, float to) { return geometry.wrappedLines(0.0f, from, 90.0f, to, range, kLaneTop, kLaneHeight); };
    const float top    = y(180.0f);
    const float bottom = y(-180.0f);
    REQUIRE(top < bottom);

    // 150 on to 210, which is -150: off the top halfway, back on at the bottom.
    const auto up = lines(150.0f, 210.0f);
    REQUIRE(up.size() == 2);
    CHECK((near(up[0].x0, 0.0f) && near(up[0].y0, y(150.0f)) && near(up[0].x1, 45.0f) && near(up[0].y1, top)));
    CHECK((near(up[1].x0, 45.0f) && near(up[1].y0, bottom) && near(up[1].x1, 90.0f) && near(up[1].y1, y(-150.0f))));

    // -170 down to -200, which is 160: off the bottom a third of the way, on at the top.
    const auto down = lines(-170.0f, -200.0f);
    REQUIRE(down.size() == 2);
    CHECK((near(down[0].y0, y(-170.0f)) && near(down[0].x1, 30.0f) && near(down[0].y1, bottom)));
    CHECK((near(down[1].x0, 30.0f) && near(down[1].y0, top) && near(down[1].y1, y(160.0f))));

    // Inside the range it's the one straight line a plain lane draws.
    const auto ahead = lines(-30.0f, 30.0f);
    REQUIRE(ahead.size() == 1);
    CHECK((near(ahead[0].y0, y(-30.0f)) && near(ahead[0].x1, 90.0f) && near(ahead[0].y1, y(30.0f))));

    // On the edge: a line to it ends at the top, one along it stays there,
    // and one turning on from it starts at the bottom.
    const auto to = lines(170.0f, 180.0f);
    REQUIRE(to.size() == 1);
    CHECK(near(to[0].y1, top));
    const auto along = lines(180.0f, 180.0f);
    REQUIRE(along.size() == 1);
    CHECK((near(along[0].y0, top) && near(along[0].y1, top) && near(along[0].x1, 90.0f)));
    const auto on = lines(180.0f, 190.0f);
    REQUIRE(on.size() == 1);
    CHECK((near(on[0].y0, bottom) && near(on[0].y1, y(-170.0f))));
}
