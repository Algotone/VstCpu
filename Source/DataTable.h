#pragma once

#include "Theme.h"
#include <functional>
#include <vector>

// Sortable, filterable table of value rows that keeps its selection across refreshes.
template <typename Row>
class DataTable : public juce::Component,
                  private juce::TableListBoxModel
{
public:
    struct Column
    {
        juce::String name;
        int width = 100;
        std::function<juce::String (const Row&)> text;
        std::function<double (const Row&)> number;   // if set: numeric sort, right-aligned
        bool bar = false;                             // draw number as a 0..100 % bar
    };

    DataTable()
    {
        addAndMakeVisible (table);
        table.setModel (this);
        table.setRowHeight (21);
        table.setColour (juce::ListBox::backgroundColourId, Palette::background);
        table.setColour (juce::ListBox::outlineColourId, Palette::row);
        table.setOutlineThickness (1);
        auto& h = table.getHeader();
        h.setColour (juce::TableHeaderComponent::backgroundColourId, Palette::header);
        h.setColour (juce::TableHeaderComponent::textColourId, Palette::text);
        h.setColour (juce::TableHeaderComponent::outlineColourId, Palette::row);
        h.setColour (juce::TableHeaderComponent::highlightColourId, Palette::rowSelected);
        h.setStretchToFitActive (true);
    }

    void setColumns (std::vector<Column> newColumns, int sortColumnIndex, bool sortForwards)
    {
        columns = std::move (newColumns);
        auto& h = table.getHeader();
        h.removeAllColumns();
        for (size_t i = 0; i < columns.size(); ++i)
            h.addColumn (columns[i].name, (int) i + 1, columns[i].width, 40, 1200,
                         juce::TableHeaderComponent::defaultFlags);
        h.setSortColumnId (sortColumnIndex + 1, sortForwards);
    }

    void setRows (std::vector<Row> rows)
    {
        allRows = std::move (rows);
        refresh();
    }

    void refresh()
    {
        shown.clear();
        for (auto& r : allRows)
            if (filter == nullptr || filter (r))
                shown.push_back (r);

        const auto& h = table.getHeader();
        const auto col = (size_t) (h.getSortColumnId() - 1);
        const bool forwards = h.isSortedForwards();
        if (col < columns.size())
        {
            const auto& c = columns[col];
            std::stable_sort (shown.begin(), shown.end(), [&] (const Row& a, const Row& b)
            {
                int cmp;
                if (c.number != nullptr)
                {
                    const auto x = c.number (a), y = c.number (b);
                    cmp = x < y ? -1 : (x > y ? 1 : 0);
                }
                else
                {
                    cmp = c.text (a).compareIgnoreCase (c.text (b));
                }
                return forwards ? cmp < 0 : cmp > 0;
            });
        }

        table.updateContent();

        restoring = true;
        int toSelect = -1;
        if (key != nullptr && hasSelection)
            for (size_t i = 0; i < shown.size(); ++i)
                if (key (shown[i]) == selectedKey)
                    toSelect = (int) i;
        if (toSelect >= 0) table.selectRow (toSelect, true, true);
        else               table.deselectAllRows();
        restoring = false;

        table.repaint();
    }

    void resized() override { table.setBounds (getLocalBounds()); }

    std::function<bool (const Row&)> filter, highlight, dimmed;
    std::function<juce::String (const Row&)> tooltip;
    std::function<juce::uint64 (const Row&)> key;

private:
    int getNumRows() override { return (int) shown.size(); }

    void paintRowBackground (juce::Graphics& g, int row, int, int, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, (int) shown.size()))
            return;
        if (selected)                                              g.fillAll (Palette::rowSelected);
        else if (highlight != nullptr && highlight (shown[(size_t) row])) g.fillAll (Palette::accent.withAlpha (0.13f));
        else if (row % 2 == 1)                                     g.fillAll (Palette::row.withAlpha (0.5f));
    }

    void paintCell (juce::Graphics& g, int row, int columnId, int w, int h, bool) override
    {
        const auto col = (size_t) (columnId - 1);
        if (! juce::isPositiveAndBelow (row, (int) shown.size()) || col >= columns.size())
            return;

        const auto& r = shown[(size_t) row];
        const auto& c = columns[col];
        const bool hi = highlight != nullptr && highlight (r);
        const bool lo = dimmed != nullptr && dimmed (r);
        auto area = juce::Rectangle<int> (0, 0, w, h).reduced (6, 0);

        if (c.bar && c.number != nullptr)
        {
            const auto value = c.number (r);
            auto bar = area.withTrimmedRight (juce::jmin (72, area.getWidth() / 2)).reduced (0, 6).toFloat();
            g.setColour (Palette::trough);
            g.fillRoundedRectangle (bar, 2.0f);
            const auto fraction = (float) juce::jlimit (0.0, 1.0, value / 100.0);
            if (value > 0.0)
            {
                g.setColour (loadColour (fraction).withAlpha (lo ? 0.4f : 0.9f));
                g.fillRoundedRectangle (bar.withWidth (juce::jmax (1.5f, bar.getWidth() * fraction)), 2.0f);
            }
        }

        g.setFont (juce::FontOptions (12.5f, hi ? juce::Font::bold : juce::Font::plain));
        g.setColour (lo ? Palette::dim : (hi ? Palette::accent : Palette::text));
        g.drawText (c.text (r), area, c.number != nullptr ? juce::Justification::centredRight
                                                          : juce::Justification::centredLeft, true);
    }

    juce::String getCellTooltip (int row, int) override
    {
        if (tooltip != nullptr && juce::isPositiveAndBelow (row, (int) shown.size()))
            return tooltip (shown[(size_t) row]);
        return {};
    }

    void sortOrderChanged (int, bool) override { refresh(); }

    void selectedRowsChanged (int last) override
    {
        if (restoring || key == nullptr)
            return;
        hasSelection = juce::isPositiveAndBelow (last, (int) shown.size());
        if (hasSelection)
            selectedKey = key (shown[(size_t) last]);
    }

    juce::TableListBox table;
    std::vector<Column> columns;
    std::vector<Row> allRows, shown;
    juce::uint64 selectedKey = 0;
    bool hasSelection = false, restoring = false;
};
