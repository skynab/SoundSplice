#pragma once

#include <cmath>
#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Theme.h"
#include "engine/SpeakerLayout.h"

namespace soundsplice
{
/**
    A surround panner: the mix's speakers round a circle, seen from above
    with the front at the top, and a puck for where the track is. Dragging
    the puck round moves the track; Width spreads a stereo source's two
    channels apart either side of it, and LFE sends some of it to the
    subwoofer as well; in an ambisonic mix, which has no speakers to show
    and no LFE, Elevation lifts it above the listener or drops it below.
    Double-clicking the circle puts the track back in front. A drag of the puck or of either slider is framed by onDragStart
    and onDragEnd, so its owner can make it one undo step.
*/
class SurroundPanner final : public juce::Component
{
public:
    /** Where the track is: its angle (degrees, 0 ahead, negative to the
        left, 180 behind), its width (degrees, 0-180), its LFE (0-1) and its
        elevation (degrees up, -90 to 90). */
    struct Position
    {
        float angle     = 0.0f;
        float width     = 60.0f;
        float lfe       = 0.0f;
        float elevation = 0.0f;

        bool operator==(const Position&) const = default;
    };

    std::function<void(Position)> onChange;
    std::function<void()>         onDragStart;
    std::function<void()>         onDragEnd;

    SurroundPanner(const juce::AudioChannelSet& mix, Position position)
        : mix_(mix), angles_(engine::speakers::ringAngles(mix)), names_(engine::speakers::channelNames(mix)),
          position_(position)
    {
        const auto setUp = [this](juce::Slider& slider, juce::Label& label, const juce::String& name, double low,
                                  double high, const juce::String& suffix)
        {
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setRange(low, high, 1.0);
            slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 52, 18);
            slider.setTextValueSuffix(suffix);
            slider.onDragStart = [this] { if (onDragStart) onDragStart(); };
            slider.onDragEnd   = [this] { if (onDragEnd) onDragEnd(); };
            addAndMakeVisible(slider);

            label.setText(name, juce::dontSendNotification);
            label.setFont(juce::Font(juce::FontOptions(12.0f)));
            addAndMakeVisible(label);
        };
        setUp(width_, widthLabel_, "Width", 0.0, 180.0, juce::String::fromUTF8("\xc2\xb0"));
        setUp(lfe_, lfeLabel_, "LFE", 0.0, 100.0, "%");
        setUp(elevation_, elevationLabel_, "Height", -90.0, 90.0, juce::String::fromUTF8("\xc2\xb0"));

        width_.setValue(position.width, juce::dontSendNotification);
        lfe_.setValue(position.lfe * 100.0, juce::dontSendNotification);
        elevation_.setValue(position.elevation, juce::dontSendNotification);
        width_.onValueChange     = [this] { position_.width = (float) width_.getValue(); changed(); };
        lfe_.onValueChange       = [this] { position_.lfe = (float) (lfe_.getValue() / 100.0); changed(); };
        elevation_.onValueChange = [this] { position_.elevation = (float) elevation_.getValue(); changed(); };
        elevation_.setDoubleClickReturnValue(true, 0.0);
        lfe_.setEnabled(mix.getChannelIndexForType(juce::AudioChannelSet::LFE) >= 0);

        // Height only where there's height: ambisonics. Speakers here are
        // all on the one ring.
        ambisonic_ = mix.getAmbisonicOrder() > 0;
        elevation_.setVisible(ambisonic_);
        elevationLabel_.setVisible(ambisonic_);

        setSize(260, ambisonic_ ? 344 : 316);
    }

    Position position() const { return position_; }

    void paint(juce::Graphics& g) override
    {
        const auto ring   = ringBounds();
        const auto centre = ring.getCentre();

        g.setColour(theme::surface(*this, theme::insetId));
        g.fillEllipse(ring);
        g.setColour(theme::colour(*this, theme::dividerId));
        g.drawEllipse(ring, 1.0f);
        g.setColour(theme::colour(*this, theme::dividerSoftId));
        g.drawLine(centre.x, ring.getY(), centre.x, ring.getBottom(), 1.0f);
        g.drawLine(ring.getX(), centre.y, ring.getRight(), centre.y, 1.0f);

        // Front, at the top.
        g.setColour(theme::colour(*this, theme::textFaintId));
        g.setFont(juce::Font(juce::FontOptions(10.0f)));
        g.drawText("front", juce::Rectangle<float>(centre.x - 30.0f, ring.getY() + 4.0f, 60.0f, 12.0f),
                   juce::Justification::centred);
        if (ambisonic_)
            g.drawText("ambisonics", juce::Rectangle<float>(centre.x - 40.0f, ring.getBottom() - 16.0f, 80.0f, 12.0f),
                       juce::Justification::centred);

        // The speakers, where they are.
        for (int ch = 0; ch < mix_.size() && ch < engine::speakers::kMaxMixChannels; ++ch)
        {
            if (angles_[(size_t) ch] >= engine::speakers::kOffRing)
                continue;
            const auto at = pointAt(angles_[(size_t) ch], 1.0f);
            g.setColour(theme::colour(*this, theme::textMutedId));
            g.fillRoundedRectangle(juce::Rectangle<float>(16.0f, 16.0f).withCentre(at), 3.0f);
            g.setColour(theme::surface(*this, theme::paneId));
            g.drawText(names_[ch], juce::Rectangle<float>(28.0f, 16.0f).withCentre(at), juce::Justification::centred);
        }

        // A stereo source's two channels, either side of the puck.
        const auto signal = theme::colour(*this, theme::signalId);
        if (position_.width > 0.5f)
        {
            juce::Path arc;
            const float radius = ring.getWidth() * 0.5f * kPuckRadius;
            arc.addCentredArc(centre.x, centre.y, radius, radius, 0.0f,
                              juce::degreesToRadians(position_.angle - 0.5f * position_.width),
                              juce::degreesToRadians(position_.angle + 0.5f * position_.width), true);
            g.setColour(signal.withAlpha(0.45f));
            g.strokePath(arc, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            for (const float side : { -0.5f, 0.5f })
            {
                const auto at = pointAt(position_.angle + side * position_.width, kPuckRadius);
                g.fillEllipse(juce::Rectangle<float>(8.0f, 8.0f).withCentre(at));
            }
        }

        g.setColour(signal);
        g.fillEllipse(juce::Rectangle<float>(18.0f, 18.0f).withCentre(pointAt(position_.angle, kPuckRadius)));
        g.setColour(theme::colour(*this, theme::textId));
        g.setFont(juce::Font(juce::FontOptions(12.0f)));
        g.drawText(juce::String(juce::roundToInt(position_.angle)) + juce::String::fromUTF8("\xc2\xb0"),
                   juce::Rectangle<float>(60.0f, 16.0f).withCentre(centre), juce::Justification::centred);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10);
        area.removeFromTop(area.getWidth()); // the ring
        area.removeFromTop(8);
        for (auto [slider, label] : { std::pair { &width_, &widthLabel_ }, std::pair { &lfe_, &lfeLabel_ },
                                      std::pair { &elevation_, &elevationLabel_ } })
        {
            if (! slider->isVisible())
                continue;
            auto row = area.removeFromTop(22);
            label->setBounds(row.removeFromLeft(48));
            slider->setBounds(row);
            area.removeFromTop(6);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (! ringBounds().expanded(12.0f).contains(e.position))
            return;
        dragging_ = true;
        if (onDragStart)
            onDragStart();
        moveTo(e.position);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (dragging_)
            moveTo(e.position);
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (! dragging_)
            return;
        dragging_ = false;
        if (onDragEnd)
            onDragEnd();
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (! ringBounds().contains(e.position))
            return;
        if (onDragStart)
            onDragStart();
        position_.angle = 0.0f;
        changed();
        if (onDragEnd)
            onDragEnd();
    }

    /** The angle a point in this component is at, round the ring's centre. */
    float angleAt(juce::Point<float> point) const
    {
        const auto from = point - ringBounds().getCentre();
        if (from.x == 0.0f && from.y == 0.0f)
            return position_.angle;
        return juce::radiansToDegrees(std::atan2(from.x, -from.y));
    }

private:
    static constexpr float kPuckRadius = 0.72f; // of the ring's, inside the speakers

    juce::Rectangle<float> ringBounds() const
    {
        const auto area = getLocalBounds().reduced(10).toFloat();
        return area.withHeight(area.getWidth()).reduced(14.0f);
    }

    juce::Point<float> pointAt(float angle, float radius) const
    {
        const auto  ring = ringBounds();
        const float r    = ring.getWidth() * 0.5f * radius;
        const float a    = juce::degreesToRadians(angle);
        return ring.getCentre() + juce::Point<float>(r * std::sin(a), -r * std::cos(a));
    }

    void moveTo(juce::Point<float> point)
    {
        position_.angle = (float) juce::roundToInt(angleAt(point));
        changed();
    }

    void changed()
    {
        repaint();
        if (onChange)
            onChange(position_);
    }

    juce::AudioChannelSet                                mix_;
    std::array<float, engine::speakers::kMaxMixChannels> angles_;
    juce::StringArray                                    names_;
    Position                                             position_;
    bool                                                 dragging_  = false;
    bool                                                 ambisonic_ = false;

    juce::Slider width_, lfe_, elevation_;
    juce::Label  widthLabel_, lfeLabel_, elevationLabel_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SurroundPanner)
};

} // namespace soundsplice
