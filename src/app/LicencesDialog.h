#pragma once

#include <cmath>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Theme.h"
#include "ThirdPartyNotices.h"

namespace soundsplice
{
/**
    Help > Third-Party Licences: every component SoundSplice is built with, by
    name, version, licence and what it's for, and below, the chosen one's
    licence in full. What it lists is the build's own THIRD-PARTY-NOTICES.txt
    (cmake/notices.cmake), the file the packages carry beside the programs.
*/
class LicencesDialog final : public juce::Component,
                             private juce::TableListBoxModel
{
public:
    enum Column
    {
        kName = 1,
        kVersion,
        kLicence,
        kUsedFor,
    };

    explicit LicencesDialog(notices::Notices notices)
        : notices_(std::move(notices)),
          // Its first line is the file's title, which the window's title says.
          preamble_(notices_.preamble.fromFirstOccurrenceOf("\n", false, false).trim())
    {
        table_.setModel(this);
        auto& header = table_.getHeader();
        header.addColumn("Component", kName, 170, 60);
        header.addColumn("Version", kVersion, 110, 40);
        header.addColumn("Licence", kLicence, 170, 60);
        header.addColumn("Used for", kUsedFor, 330, 80);
        header.setStretchToFitActive(true);
        table_.setMultipleSelectionEnabled(false);
        table_.setRowHeight(22);
        addAndMakeVisible(table_);

        heading_.setFont(theme::font(13.0f, true));
        heading_.setColour(juce::Label::textColourId, theme::colour(*this, theme::textId));
        addAndMakeVisible(heading_);

        homePage_.setFont(theme::font(12.5f), false, juce::Justification::centredRight);
        addAndMakeVisible(homePage_);

        text_.setMultiLine(true, true);
        text_.setReadOnly(true);
        text_.setCaretVisible(false);
        text_.setScrollbarsShown(true);
        text_.setFont(theme::monoFont(12.0f));
        addAndMakeVisible(text_);

        setSize(840, 640);
        if (! notices_.entries.empty())
            table_.selectRow(0);
    }

    void paint(juce::Graphics& g) override { preambleLayout(preambleArea_.getWidth()).draw(g, preambleArea_.toFloat()); }

    void resized() override
    {
        auto area     = getLocalBounds().reduced(12);
        preambleArea_ = area.removeFromTop((int) std::ceil(preambleLayout(area.getWidth()).getHeight()));
        area.removeFromTop(10);
        table_.setBounds(area.removeFromTop(juce::jmax(160, area.getHeight() * 2 / 5)));
        area.removeFromTop(8);
        auto line = area.removeFromTop(24);
        homePage_.setBounds(line.removeFromRight(juce::jmin(line.getWidth() / 2, 380)));
        heading_.setBounds(line);
        area.removeFromTop(4);
        text_.setBounds(area);
    }

    /** What a cell says: the table's, and the tests'. */
    juce::String cellText(int row, int column) const
    {
        if (row < 0 || row >= (int) notices_.entries.size())
            return {};
        const auto& entry = notices_.entries[(size_t) row];
        switch (column)
        {
            case kName:    return entry.name;
            case kVersion: return entry.version;
            case kLicence: return entry.licence;
            case kUsedFor: return entry.usedFor;
            default:       return {};
        }
    }

    // For the tests.
    int          rows() const { return (int) notices_.entries.size(); }
    void         choose(int row) { table_.selectRow(row); }
    int          chosen() const { return table_.getSelectedRow(); }
    juce::String shownHeading() const { return heading_.getText(); }
    juce::String shownText() const { return text_.getText(); }
    juce::URL    shownHomePage() const { return homePage_.getURL(); }

private:
    juce::TextLayout preambleLayout(int width) const
    {
        juce::AttributedString text;
        text.append(preamble_, theme::font(13.0f), theme::colour(*this, theme::textId));
        text.setWordWrap(juce::AttributedString::byWord);
        juce::TextLayout layout;
        layout.createLayout(text, (float) juce::jmax(1, width));
        return layout;
    }

    void show(int row)
    {
        if (row < 0 || row >= (int) notices_.entries.size())
        {
            heading_.setText({}, juce::dontSendNotification);
            homePage_.setVisible(false);
            text_.clear();
            return;
        }
        const auto& entry = notices_.entries[(size_t) row];
        heading_.setText(entry.name + (entry.version.isEmpty() ? juce::String() : " " + entry.version) + ": " + entry.licence,
                         juce::dontSendNotification);
        homePage_.setButtonText(entry.homePage);
        homePage_.setURL(juce::URL(entry.homePage));
        homePage_.setTooltip("Open " + entry.name + "'s home page in your browser");
        homePage_.setVisible(entry.homePage.isNotEmpty());
        text_.setText(entry.text, false);
        text_.moveCaretToTop(false);
    }

    int getNumRows() override { return rows(); }

    void paintRowBackground(juce::Graphics& g, int row, int, int, bool selected) override
    {
        if (selected)
            g.fillAll(theme::colour(*this, theme::accentId).withAlpha(0.3f));
        else if (row % 2 == 0)
            g.fillAll(theme::colour(*this, theme::textId).withAlpha(0.03f));
    }

    void paintCell(juce::Graphics& g, int row, int column, int width, int height, bool) override
    {
        const bool main = column == kName || column == kLicence;
        g.setColour(theme::colour(*this, main ? theme::textId : theme::textMutedId));
        g.setFont(juce::FontOptions(13.0f));
        g.drawText(cellText(row, column), 4, 0, width - 8, height, juce::Justification::centredLeft, true);
    }

    juce::String getCellTooltip(int row, int column) override { return cellText(row, column); }

    void selectedRowsChanged(int row) override { show(row); }

    notices::Notices     notices_;
    juce::String         preamble_;
    juce::Rectangle<int> preambleArea_;
    juce::TableListBox   table_;
    juce::Label          heading_;
    juce::HyperlinkButton homePage_;
    juce::TextEditor     text_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LicencesDialog)
};
} // namespace soundsplice
