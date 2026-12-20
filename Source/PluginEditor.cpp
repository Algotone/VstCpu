#include "PluginEditor.h"
#include <cstring>

namespace
{
    void drawSparkline (juce::Graphics& g, juce::Rectangle<float> r, const MeterDisplay& m, juce::Colour colour)
    {
        g.setColour (Palette::trough);
        g.fillRoundedRectangle (r, 3.0f);

        const auto n = (int) m.history.size();
        float maxValue = 0.0f;
        for (auto v : m.history)
            maxValue = juce::jmax (maxValue, v);
        const float scale = juce::jmax (0.05f, maxValue * 1.15f);

        auto inner = r.reduced (2.0f, 3.0f);
        juce::Path line, fill;
        for (int i = 0; i < n; ++i)
        {
            const auto v = m.history[(size_t) ((m.writePos + i) % n)];
            const auto x = inner.getX() + inner.getWidth() * (float) i / (float) (n - 1);
            const auto y = inner.getBottom() - inner.getHeight() * juce::jlimit (0.0f, 1.0f, v / scale);
            if (i == 0) { line.startNewSubPath (x, y); fill.startNewSubPath (x, inner.getBottom()); }
            else          line.lineTo (x, y);
            fill.lineTo (x, y);
        }
        fill.lineTo (inner.getRight(), inner.getBottom());
        fill.closeSubPath();

        g.setColour (colour.withAlpha (0.18f));
        g.fillPath (fill);
        g.setColour (colour);
        g.strokePath (line, juce::PathStrokeType (1.3f));

        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (10.0f));
        g.drawText ("max " + loadText (scale), r.reduced (4.0f, 1.0f), juce::Justification::topRight);
    }

    void drawLoadBar (juce::Graphics& g, juce::Rectangle<float> r, float value, float peak)
    {
        g.setColour (Palette::trough);
        g.fillRoundedRectangle (r, 3.0f);

        g.setColour (loadColour (value));
        g.fillRoundedRectangle (r.withWidth (juce::jmax (value > 0.0f ? 2.0f : 0.0f,
                                                         r.getWidth() * juce::jlimit (0.0f, 1.0f, value))), 3.0f);

        const auto px = r.getX() + r.getWidth() * juce::jlimit (0.0f, 1.0f, peak);
        g.setColour (Palette::text.withAlpha (0.8f));
        g.drawLine (px, r.getY(), px, r.getBottom(), 1.5f);
    }

    //==============================================================================
    class PluginManagerWindow final : public juce::DocumentWindow
    {
    public:
        explicit PluginManagerWindow (HostContext& host)
            : DocumentWindow ("VstCpu - Plug-in manager", Palette::header, DocumentWindow::closeButton)
        {
            setUsingNativeTitleBar (true);
            auto* list = new juce::PluginListComponent (host.formatManager, host.knownPlugins,
                                                        host.deadMansPedalFile, host.properties.get(), false);
            list->setSize (760, 520);
            setContentOwned (list, true);
            setResizable (true, false);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }

        void closeButtonPressed() override { setVisible (false); }
    };

    constexpr int managerMenuId = 0x7fff0000;
    constexpr int rowHeight = 72;
}

//==============================================================================
void MeterDisplay::push (const LoadReader::Reading& r)
{
    hasAudio = r.hasAudio;
    const float value = r.hasAudio ? r.average : 0.0f;
    smoothed += (value - smoothed) * 0.25f;
    if (smoothed < 1.0e-6f) smoothed = 0.0f;
    peakHold = juce::jmax (r.hasAudio ? r.peak : 0.0f, peakHold * 0.985f);
    blockMicros = r.hasAudio ? r.blockMicros : 0.0f;
    history[(size_t) writePos] = value;
    writePos = (writePos + 1) % historySize;
}

//==============================================================================
LayerRow::LayerRow (RackProcessor& p, LayerPtr l)
    : layer (std::move (l)), processor (p)
{
    upButton.setButtonText (utf8 ("\xe2\x96\xb2"));
    downButton.setButtonText (utf8 ("\xe2\x96\xbc"));
    removeButton.setButtonText (utf8 ("\xe2\x9c\x95"));

    powerButton.setClickingTogglesState (true);
    powerButton.setColour (juce::TextButton::buttonOnColourId, Palette::green.darker (0.3f));
    powerButton.setColour (juce::TextButton::buttonColourId, Palette::red.darker (0.9f));
    powerButton.setTooltip ("Active / bypassed");

    soloButton.setClickingTogglesState (true);
    soloButton.setColour (juce::TextButton::buttonOnColourId, Palette::amber.darker (0.3f));
    soloButton.setTooltip ("Solo: only soloed layers process");

    editButton.setTooltip ("Open the plug-in's editor");
    removeButton.setTooltip ("Remove this layer");

    for (auto* b : { &powerButton, &soloButton, &editButton, &upButton, &downButton, &removeButton })
        addAndMakeVisible (b);

    const auto uid = layer->uid;
    powerButton.onClick  = [this, uid] { processor.setLayerActive (uid, powerButton.getToggleState()); };
    soloButton.onClick   = [this, uid] { processor.setLayerSolo (uid, soloButton.getToggleState()); };
    editButton.onClick   = [this, uid] { processor.showLayerEditor (uid); };
    upButton.onClick     = [this, uid] { processor.moveLayer (uid, -1); };
    downButton.onClick   = [this, uid] { processor.moveLayer (uid, +1); };
    removeButton.onClick = [this, uid] { processor.removeLayer (uid); };
}

void LayerRow::refreshFromLayer (int newIndex, bool soloing, bool isSelected)
{
    index = newIndex;
    anySolo = soloing;
    selected = isSelected;
    powerButton.setToggleState (layer->active.load(), juce::dontSendNotification);
    powerButton.setButtonText (layer->active.load() ? "ON" : "OFF");
    soloButton.setToggleState (layer->solo.load(), juce::dontSendNotification);
    repaint();
}

void LayerRow::updateMeter (float rackShare)
{
    share = rackShare;
    repaint (meterArea.getUnion (graphArea).expanded (2));
}

void LayerRow::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    g.setColour (selected ? Palette::rowSelected : Palette::row);
    g.fillRoundedRectangle (bounds, 5.0f);
    if (selected)
    {
        g.setColour (Palette::accent);
        g.drawRoundedRectangle (bounds.reduced (0.5f), 5.0f, 1.2f);
    }

    g.setColour (Palette::dim);
    g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    g.drawText (juce::String (index + 1), juce::Rectangle<int> (0, 0, 30, getHeight()), juce::Justification::centred);

    // Name, details, status
    const auto& d = layer->description;
    const bool active = layer->active.load();
    const bool muted  = active && anySolo && ! layer->solo.load();

    auto info = infoArea;
    g.setColour (active && ! muted ? Palette::text : Palette::dim);
    g.setFont (juce::FontOptions (15.5f, juce::Font::bold));
    g.drawText (d.name, info.removeFromTop (22), juce::Justification::centredLeft, true);

    juce::StringArray details;
    if (d.manufacturerName.isNotEmpty()) details.add (d.manufacturerName);
    details.add (d.pluginFormatName + (d.isInstrument ? " instrument" : ""));
    if (d.category.isNotEmpty()) details.add (d.category);
    g.setColour (Palette::dim);
    g.setFont (juce::FontOptions (12.5f));
    g.drawText (details.joinIntoString (utf8 ("  \xc2\xb7  ")), info.removeFromTop (18), juce::Justification::centredLeft, true);

    juce::String status;
    juce::Colour statusColour;
    if (! active)    { status = "Bypassed";       statusColour = Palette::red; }
    else if (muted)  { status = "Muted by solo";  statusColour = Palette::amber; }
    else             { status = "Active";         statusColour = Palette::green; }
    g.setColour (statusColour);
    g.setFont (juce::FontOptions (12.5f, juce::Font::bold));
    auto statusLine = info.removeFromTop (18);
    g.drawText (status, statusLine, juce::Justification::centredLeft);
    g.setColour (Palette::dim);
    g.setFont (juce::FontOptions (12.5f));
    g.drawText (utf8 ("\xc2\xb7  latency ") + juce::String (layer->latencySamples) + " smp",
                statusLine.withTrimmedLeft (juce::GlyphArrangement::getStringWidthInt (juce::Font (juce::FontOptions (12.5f, juce::Font::bold)), status) + 8),
                juce::Justification::centredLeft);

    // DSP load
    auto m = meterArea.toFloat();
    g.setColour (Palette::dim);
    g.setFont (juce::FontOptions (11.5f));
    g.drawText ("DSP load (of buffer time)", m.removeFromTop (16.0f), juce::Justification::centredLeft);

    const bool running = active && ! muted;
    drawLoadBar (g, m.removeFromTop (14.0f), running ? meter.smoothed : 0.0f, running ? meter.peakHold : 0.0f);
    m.removeFromTop (4.0f);

    g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
    g.setColour (running ? loadColour (meter.smoothed) : Palette::dim);
    auto numbers = m.removeFromTop (18.0f);
    g.drawText (running ? loadText (meter.smoothed) : juce::String ("--"), numbers, juce::Justification::centredLeft);

    g.setFont (juce::FontOptions (12.0f));
    g.setColour (Palette::dim);
    if (running)
        g.drawText ("peak " + loadText (meter.peakHold) + "   " + juce::String (meter.blockMicros / 1000.0f, 3)
                        + " ms   " + juce::String (juce::roundToInt (share * 100.0f)) + " % of rack",
                    numbers.withTrimmedLeft (70.0f), juce::Justification::centredLeft);

    drawSparkline (g, graphArea.toFloat(), meter, running ? Palette::accent : Palette::dim);
}

void LayerRow::resized()
{
    auto r = getLocalBounds().reduced (6, 6);
    r.removeFromLeft (26);

    auto centred = [] (juce::Rectangle<int> slot, int h) { return slot.withSizeKeepingCentre (slot.getWidth(), h); };

    powerButton.setBounds (centred (r.removeFromLeft (48), 30));
    r.removeFromLeft (4);
    soloButton.setBounds (centred (r.removeFromLeft (30), 30));
    r.removeFromLeft (12);

    removeButton.setBounds (centred (r.removeFromRight (28), 28));
    r.removeFromRight (2);
    downButton.setBounds (centred (r.removeFromRight (28), 28));
    r.removeFromRight (2);
    upButton.setBounds (centred (r.removeFromRight (28), 28));
    r.removeFromRight (6);
    editButton.setBounds (centred (r.removeFromRight (52), 28));
    r.removeFromRight (12);

    graphArea = r.removeFromRight (juce::jlimit (90, 220, r.getWidth() / 4));
    r.removeFromRight (12);
    meterArea = r.removeFromRight (juce::jlimit (180, 280, r.getWidth() / 2));
    r.removeFromRight (12);
    infoArea = r;
}

void LayerRow::mouseDown (const juce::MouseEvent&)
{
    if (onSelect != nullptr)
        onSelect (layer->uid);
}

void LayerRow::mouseDoubleClick (const juce::MouseEvent&)
{
    processor.showLayerEditor (layer->uid);
}

//==============================================================================
LayersPanel::LayersPanel (RackProcessor& p) : processor (p)
{
    addAndMakeVisible (addButton);
    addAndMakeVisible (managerButton);
    addAndMakeVisible (clearButton);
    addAndMakeVisible (hintLabel);

    addButton.setColour (juce::TextButton::buttonColourId, Palette::accent.darker (0.6f));
    addButton.onClick     = [this] { showAddMenu(); };
    managerButton.onClick = [this] { showPluginManager(); };
    clearButton.onClick   = [this] { processor.removeAllLayers(); };

    hintLabel.setText ("Signal flows top to bottom. Click a row for details, double-click to open its editor.",
                       juce::dontSendNotification);
    hintLabel.setColour (juce::Label::textColourId, Palette::dim);
    hintLabel.setFont (juce::FontOptions (12.5f));
    hintLabel.setJustificationType (juce::Justification::centredRight);

    viewport.setViewedComponent (&rowHolder, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    addChildComponent (details);
    details.onClose = [this] { selectLayer (0); };

    processor.addChangeListener (this);
    rebuildRows();
}

LayersPanel::~LayersPanel()
{
    processor.removeChangeListener (this);
}

void LayersPanel::changeListenerCallback (juce::ChangeBroadcaster*)
{
    rebuildRows();
}

void LayersPanel::rebuildRows()
{
    const auto layers = processor.getLayers();

    // Reuse existing rows (keeps their meter history), create rows for new layers, and drop
    // rows whose layer is gone.
    std::vector<std::unique_ptr<LayerRow>> newRows;
    for (auto& l : layers)
    {
        auto it = std::find_if (rows.begin(), rows.end(), [&] (auto& r) { return r != nullptr && r->layer == l; });
        if (it != rows.end())
        {
            newRows.push_back (std::move (*it));
        }
        else
        {
            auto row = std::make_unique<LayerRow> (processor, l);
            row->onSelect = [this] (int uid) { selectLayer (uid); };
            rowHolder.addAndMakeVisible (*row);
            newRows.push_back (std::move (row));
        }
    }
    rows = std::move (newRows);

    bool anySolo = false;
    for (auto& l : layers)
        anySolo = anySolo || l->solo.load();

    LayerRow* selectedRow = nullptr;
    for (size_t i = 0; i < rows.size(); ++i)
    {
        const bool isSelected = rows[i]->layer->uid == selectedUid;
        rows[i]->refreshFromLayer ((int) i, anySolo, isSelected);
        if (isSelected)
            selectedRow = rows[i].get();
    }

    if (selectedRow == nullptr)
    {
        selectedUid = 0;
        details.setLayer (nullptr, nullptr);
    }
    else
    {
        if (details.getLayer() != selectedRow->layer)
            details.setLayer (selectedRow->layer, &selectedRow->meter);
        details.refreshInfo();
    }
    details.setVisible (selectedRow != nullptr);

    clearButton.setEnabled (! rows.empty());
    resized();
    repaint();
}

void LayersPanel::selectLayer (int uid)
{
    selectedUid = uid;
    rebuildRows();
}

void LayersPanel::updateMeters()
{
    float total = 0.0f;
    for (auto& r : rows)
    {
        r->meter.push (r->reader.read (r->layer->meter));
        total += r->meter.smoothed;
    }

    for (auto& r : rows)
        r->updateMeter (total > 0.0f ? r->meter.smoothed / total : 0.0f);

    if (details.isVisible())
        details.repaint();
}

void LayersPanel::showAddMenu()
{
    auto types = processor.getHostContext().knownPlugins.getTypes();
    types.removeIf ([] (const juce::PluginDescription& d) { return d.name == JucePlugin_Name; });

    juce::PopupMenu menu;
    if (types.isEmpty())
    {
        menu.addItem (managerMenuId, "No plug-ins scanned yet - open the plug-in manager...");
    }
    else
    {
        juce::KnownPluginList::addToMenu (menu, types, juce::KnownPluginList::sortByManufacturer);
        menu.addSeparator();
        menu.addItem (managerMenuId, "Plug-in manager / scan...");
    }

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addButton),
                        [safe = juce::Component::SafePointer<LayersPanel> (this), types] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        if (result == managerMenuId)
        {
            safe->showPluginManager();
            return;
        }

        const auto index = juce::KnownPluginList::getIndexChosenByMenu (types, result);
        if (index < 0)
            return;

        juce::String error;
        if (! safe->processor.addPlugin (types.getReference (index), error))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                    "Could not load plug-in", error);
    });
}

void LayersPanel::showPluginManager()
{
    if (managerWindow == nullptr)
        managerWindow = std::make_unique<PluginManagerWindow> (processor.getHostContext());

    managerWindow->setVisible (true);
    managerWindow->toFront (true);
}

void LayersPanel::layoutRows()
{
    const int width = juce::jmax (100, viewport.getMaximumVisibleWidth());
    rowHolder.setSize (width, juce::jmax (1, (int) rows.size() * rowHeight));

    for (size_t i = 0; i < rows.size(); ++i)
        rows[i]->setBounds (0, (int) i * rowHeight, width, rowHeight - 6);
}

void LayersPanel::paint (juce::Graphics& g)
{
    g.fillAll (Palette::background);

    if (rows.empty())
    {
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (16.0f));
        g.drawFittedText ("No plug-ins loaded.\n\nOpen \"Plug-in manager / scan...\" to find your VST3 plug-ins,\n"
                          "then use \"+ Add plug-in\" to load them as layers in this rack.\n"
                          "Each layer's CPU load is measured live while audio runs.",
                          viewport.getBounds().reduced (20), juce::Justification::centred, 6);
    }
}

void LayersPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 8);
    auto bar = r.removeFromTop (30);
    addButton.setBounds (bar.removeFromLeft (130));
    bar.removeFromLeft (8);
    managerButton.setBounds (bar.removeFromLeft (190));
    bar.removeFromLeft (8);
    clearButton.setBounds (bar.removeFromLeft (100));
    bar.removeFromLeft (12);
    hintLabel.setBounds (bar);

    r.removeFromTop (8);
    if (details.isVisible())
    {
        details.setBounds (r.removeFromBottom (juce::jmin (260, r.getHeight() / 2 + 60)));
        r.removeFromBottom (8);
    }
    viewport.setBounds (r);
    layoutRows();
}

//==============================================================================
LayerDetails::LayerDetails (RackProcessor& p) : processor (p)
{
    for (auto* b : { &editButton, &resetButton, &closeButton })
        addAndMakeVisible (b);

    editButton.onClick  = [this] { if (layer != nullptr) processor.showLayerEditor (layer->uid); };
    resetButton.onClick = [this] { resetStats(); };
    closeButton.onClick = [this] { if (onClose != nullptr) onClose(); };
}

void LayerDetails::setLayer (LayerPtr newLayer, const MeterDisplay* meter)
{
    layer = std::move (newLayer);
    live = meter;
    resetStats();
    refreshInfo();
}

void LayerDetails::resetStats()
{
    if (layer == nullptr)
        return;

    auto& m = layer->meter;
    blocksBase    = m.blocks.load();
    overloadsBase = m.overloads.load();
    busyBase      = m.totalBusySeconds.load();
    audioBase     = m.totalAudioSeconds.load();
    m.worstBlockMicros.store (0.0f);
    m.worstLoad.store (0.0f);
}

void LayerDetails::refreshInfo()
{
    info.clear();
    if (layer == nullptr)
        return;

    const auto& d = layer->description;
    auto& p = *layer->instance;
    const auto sr = processor.getSampleRate() > 0.0 ? processor.getSampleRate() : p.getSampleRate();

    auto busDescription = [&p] (bool isInput)
    {
        const int numBuses = p.getBusCount (isInput);
        if (numBuses == 0)
            return juce::String ("none");

        juce::StringArray parts;
        for (int i = 0; i < numBuses; ++i)
            if (auto* bus = p.getBus (isInput, i))
                parts.add (bus->getName() + ": " + (bus->isEnabled() ? bus->getCurrentLayout().getDescription()
                                                                       : juce::String ("off")));
        return parts.joinIntoString (",  ");
    };

    info.emplace_back ("Vendor",     d.manufacturerName.isNotEmpty() ? d.manufacturerName : juce::String ("-"));
    info.emplace_back ("Version",    d.version.isNotEmpty() ? d.version : juce::String ("-"));
    info.emplace_back ("Format",     d.pluginFormatName + (d.isInstrument ? "  (instrument)" : "  (effect)")
                                         + (d.category.isNotEmpty() ? "  " + d.category : juce::String()));
    info.emplace_back ("File",       d.fileOrIdentifier);
    info.emplace_back ("Inputs",     busDescription (true));
    info.emplace_back ("Outputs",    busDescription (false));
    info.emplace_back ("Latency",    juce::String (layer->latencySamples) + " samples"
                                         + (sr > 0.0 ? "  (" + juce::String (1000.0 * layer->latencySamples / sr, 2) + " ms)" : juce::String()));
    info.emplace_back ("Tail",       juce::String (p.getTailLengthSeconds(), 2) + " s");
    info.emplace_back ("Parameters", juce::String (p.getParameters().size()));
    info.emplace_back ("MIDI",       juce::String ("in: ") + (p.acceptsMidi() ? "yes" : "no")
                                         + "   out: " + (p.producesMidi() ? "yes" : "no"));
    info.emplace_back ("Editor",     p.hasEditor() ? "plug-in's own UI" : "generic (no custom UI)");
    repaint();
}

void LayerDetails::paint (juce::Graphics& g)
{
    g.setColour (Palette::row);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);

    if (layer == nullptr)
        return;

    // Title
    auto top = getLocalBounds().reduced (14, 10).removeFromTop (26);
    g.setColour (Palette::text);
    g.setFont (juce::FontOptions (18.0f, juce::Font::bold));
    g.drawText (layer->description.name, top, juce::Justification::centredLeft);

    // Identity / I/O
    auto r = infoArea;
    for (auto& [key, value] : info)
    {
        auto line = r.removeFromTop (17);
        if (line.getBottom() > infoArea.getBottom())
            break;
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (12.0f));
        g.drawText (key, line.removeFromLeft (78), juce::Justification::centredLeft);
        g.setColour (Palette::text);
        g.drawText (value, line, juce::Justification::centredLeft, true);
    }

    // Statistics
    auto& m = layer->meter;
    const auto sr = processor.getSampleRate();
    const auto bufferMs = sr > 0.0 ? 1000.0 * processor.getBlockSize() / sr : 0.0;
    const auto audio = m.totalAudioSeconds.load() - audioBase;
    const auto sessionAverage = audio > 0.0 ? (float) ((m.totalBusySeconds.load() - busyBase) / audio) : 0.0f;
    const auto running = live != nullptr && live->hasAudio;

    std::vector<std::pair<juce::String, juce::String>> stats {
        { "Load now",       running ? loadText (live->smoothed) : juce::String ("not processing") },
        { "Peak (hold)",    live != nullptr ? loadText (live->peakHold) : juce::String ("-") },
        { "Session avg",    loadText (sessionAverage) },
        { "Session worst",  loadText (m.worstLoad.load()) + "   (" + juce::String (m.worstBlockMicros.load() / 1000.0f, 3) + " ms)" },
        { "Last block",     juce::String (m.lastBlockMicros.load() / 1000.0f, 3) + " ms  of " + juce::String (bufferMs, 2) + " ms budget" },
        { "Blocks",         juce::String ((juce::int64) (m.blocks.load() - blocksBase)) },
        { "Overloads",      juce::String ((juce::int64) (m.overloads.load() - overloadsBase)) + "  (blocks over 100 %)" },
    };

    r = statsArea;
    for (auto& [key, value] : stats)
    {
        auto line = r.removeFromTop (19);
        if (line.getBottom() > statsArea.getBottom())
            break;
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (12.0f));
        g.drawText (key, line.removeFromLeft (96), juce::Justification::centredLeft);
        g.setColour (key == "Overloads" && m.overloads.load() > overloadsBase ? Palette::red : Palette::text);
        g.setFont (juce::FontOptions (13.0f, key == "Load now" ? juce::Font::bold : juce::Font::plain));
        g.drawText (value, line, juce::Justification::centredLeft, true);
    }

    if (live != nullptr)
    {
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (11.5f));
        g.drawText ("DSP load, last 6 s", graphArea.withHeight (16), juce::Justification::centredLeft);
        drawSparkline (g, graphArea.withTrimmedTop (18).toFloat(), *live, Palette::accent);
    }
}

void LayerDetails::resized()
{
    auto r = getLocalBounds().reduced (14, 10);
    auto top = r.removeFromTop (26);
    closeButton.setBounds (top.removeFromRight (110));
    top.removeFromRight (6);
    resetButton.setBounds (top.removeFromRight (100));
    top.removeFromRight (6);
    editButton.setBounds (top.removeFromRight (100));
    r.removeFromTop (8);

    infoArea  = r.removeFromLeft (juce::roundToInt (r.getWidth() * 0.42f));
    r.removeFromLeft (16);
    statsArea = r.removeFromLeft (juce::jmin (330, r.getWidth() / 2));
    r.removeFromLeft (16);
    graphArea = r;
}

//==============================================================================
ProcessesPanel::ProcessesPanel()
{
    addAndMakeVisible (filterLabel);
    addAndMakeVisible (filterBox);
    addAndMakeVisible (onlyBusy);
    addAndMakeVisible (summary);
    addAndMakeVisible (table);

    filterLabel.setColour (juce::Label::textColourId, Palette::dim);
    filterBox.setTextToShowWhenEmpty ("process name or PID", Palette::dim);
    filterBox.onTextChange = [this] { applyFilterAndSort(); };
    onlyBusy.onClick = [this] { applyFilterAndSort(); };
    summary.setColour (juce::Label::textColourId, Palette::text);
    summary.setFont (juce::FontOptions (13.0f));

    table.setModel (this);
    table.setRowHeight (22);
    table.setColour (juce::ListBox::backgroundColourId, Palette::background);
    table.setColour (juce::ListBox::outlineColourId, Palette::row);
    table.setOutlineThickness (1);
    table.getHeader().setColour (juce::TableHeaderComponent::backgroundColourId, Palette::header);
    table.getHeader().setColour (juce::TableHeaderComponent::textColourId, Palette::text);
    table.getHeader().setColour (juce::TableHeaderComponent::outlineColourId, Palette::row);
    table.getHeader().setColour (juce::TableHeaderComponent::highlightColourId, Palette::rowSelected);

    auto& header = table.getHeader();
    const auto columnFlags = juce::TableHeaderComponent::defaultFlags;
    header.addColumn ("Process",     colName,    280, 120, 1000, columnFlags);
    header.addColumn ("PID",         colPid,      80,  50,  200, columnFlags);
    header.addColumn ("CPU",         colCpu,     200, 100,  600, columnFlags);
    header.addColumn ("Memory",      colMemory,  110,  70,  300, columnFlags);
    header.addColumn ("Threads",     colThreads,  80,  50,  200, columnFlags);
    header.setStretchToFitActive (true);
    header.setSortColumnId (colCpu, false);   // busiest first
}

void ProcessesPanel::update (const ProcessMonitor::Snapshot& s)
{
    snapshot = s;

    if (! s.supported)
    {
        summary.setText ("The process list is only implemented on Windows.", juce::dontSendNotification);
    }
    else
    {
        summary.setText (juce::String ((int) s.processes.size()) + " processes   |   System CPU " + percent (s.systemCpuPercent)
                             + "   |   " + juce::String (s.numCores) + " logical cores   |   Host: " + s.hostName
                             + " (PID " + juce::String (s.hostPid) + ")  " + percent (s.hostCpuPercent) + " CPU, "
                             + juce::String (juce::roundToInt (s.hostMemoryMB)) + " MB",
                         juce::dontSendNotification);
    }

    applyFilterAndSort();
}

void ProcessesPanel::applyFilterAndSort()
{
    const auto filter = filterBox.getText().trim().toLowerCase();
    const bool busyOnly = onlyBusy.getToggleState();

    shown.clear();
    for (auto& p : snapshot.processes)
    {
        if (filter.isNotEmpty() && ! p.name.toLowerCase().contains (filter) && juce::String (p.pid) != filter)
            continue;
        if (busyOnly && ! p.isHost && (p.pid == 0 || p.cpuPercent < 0.05))
            continue;
        shown.push_back (p);
    }

    const auto& header = table.getHeader();
    const int column = header.getSortColumnId();
    const bool forwards = header.isSortedForwards();

    std::stable_sort (shown.begin(), shown.end(), [column, forwards] (const auto& a, const auto& b)
    {
        int c = 0;
        switch (column)
        {
            case colName:    c = a.name.compareIgnoreCase (b.name); break;
            case colPid:     c = a.pid < b.pid ? -1 : (a.pid > b.pid ? 1 : 0); break;
            case colCpu:     c = a.cpuPercent < b.cpuPercent ? -1 : (a.cpuPercent > b.cpuPercent ? 1 : 0); break;
            case colMemory:  c = a.memoryMB < b.memoryMB ? -1 : (a.memoryMB > b.memoryMB ? 1 : 0); break;
            case colThreads: c = a.threads < b.threads ? -1 : (a.threads > b.threads ? 1 : 0); break;
            default: break;
        }
        return forwards ? c < 0 : c > 0;
    });

    table.updateContent();

    restoringSelection = true;
    int rowToSelect = -1;
    for (size_t i = 0; i < shown.size(); ++i)
        if (shown[i].pid == selectedPid)
            rowToSelect = (int) i;

    if (rowToSelect >= 0) table.selectRow (rowToSelect, true, true);
    else                  table.deselectAllRows();
    restoringSelection = false;

    table.repaint();
}

int ProcessesPanel::getNumRows()
{
    return (int) shown.size();
}

void ProcessesPanel::paintRowBackground (juce::Graphics& g, int row, int, int, bool isSelected)
{
    if (! juce::isPositiveAndBelow (row, (int) shown.size()))
        return;

    if (isSelected)                 g.fillAll (Palette::rowSelected);
    else if (shown[(size_t) row].isHost) g.fillAll (Palette::accent.withAlpha (0.16f));
    else if (row % 2 == 1)          g.fillAll (Palette::row.withAlpha (0.5f));
}

void ProcessesPanel::paintCell (juce::Graphics& g, int row, int col, int w, int h, bool)
{
    if (! juce::isPositiveAndBelow (row, (int) shown.size()))
        return;

    const auto& p = shown[(size_t) row];
    auto r = juce::Rectangle<int> (0, 0, w, h).reduced (6, 0);
    g.setFont (juce::FontOptions (13.0f, p.isHost ? juce::Font::bold : juce::Font::plain));
    g.setColour (p.isHost ? Palette::accent : Palette::text);

    switch (col)
    {
        case colName:
            g.drawText (p.isHost ? p.name + "   (host of this plug-in)" : p.name, r, juce::Justification::centredLeft, true);
            break;
        case colPid:
            g.drawText (juce::String (p.pid), r, juce::Justification::centredRight);
            break;
        case colCpu:
        {
            auto bar = r.removeFromLeft (juce::jmax (20, r.getWidth() - 70)).reduced (0, 6).toFloat();
            g.setColour (Palette::trough);
            g.fillRoundedRectangle (bar, 2.0f);
            const auto fraction = (float) juce::jlimit (0.0, 1.0, p.cpuPercent / 100.0);
            g.setColour (p.pid == 0 ? Palette::dim.withAlpha (0.5f)   // idle time, not load
                                    : loadColour (fraction).withAlpha (0.9f));
            g.fillRoundedRectangle (bar.withWidth (juce::jmax (p.cpuPercent > 0.0 ? 1.5f : 0.0f, bar.getWidth() * fraction)), 2.0f);
            g.setColour (p.isHost ? Palette::accent : Palette::text);
            g.drawText (percent (p.cpuPercent), r, juce::Justification::centredRight);
            break;
        }
        case colMemory:
            g.drawText (p.memoryMB > 0.0 ? juce::String (p.memoryMB, 1) + " MB" : juce::String ("-"), r, juce::Justification::centredRight);
            break;
        case colThreads:
            g.drawText (juce::String (p.threads), r, juce::Justification::centredRight);
            break;
        default:
            break;
    }
}

void ProcessesPanel::sortOrderChanged (int, bool)
{
    applyFilterAndSort();
}

void ProcessesPanel::selectedRowsChanged (int lastRowSelected)
{
    if (! restoringSelection)
        selectedPid = juce::isPositiveAndBelow (lastRowSelected, (int) shown.size()) ? shown[(size_t) lastRowSelected].pid : 0;
}

void ProcessesPanel::paint (juce::Graphics& g)
{
    g.fillAll (Palette::background);
}

void ProcessesPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 8);
    auto bar = r.removeFromTop (28);
    filterLabel.setBounds (bar.removeFromLeft (50));
    filterBox.setBounds (bar.removeFromLeft (240));
    bar.removeFromLeft (16);
    onlyBusy.setBounds (bar.removeFromLeft (230));

    r.removeFromTop (6);
    summary.setBounds (r.removeFromTop (22));
    r.removeFromTop (6);
    table.setBounds (r);
}

//==============================================================================
RackEditor::RackEditor (RackProcessor& p)
    : AudioProcessorEditor (p), rack (p)
{
    layersPanel    = new LayersPanel (rack);
    hostPanel      = new HostPanel();
    processesPanel = new ProcessesPanel();

    tabs.setTabBarDepth (32);
    tabs.addTab ("Running in DAW", Palette::background, hostPanel, true);
    tabs.addTab ("Rack  (load & measure plug-ins)", Palette::background, layersPanel, true);
    tabs.addTab ("System processes", Palette::background, processesPanel, true);
    tabs.setCurrentTabIndex (0);
    tabs.setOutline (0);
    addAndMakeVisible (tabs);

    profiler.setSamplingEnabled (false);

    setResizable (true, true);
    setResizeLimits (860, 520, 2400, 1600);
    setSize (1100, 720);

    startTimerHz (30);
}

RackEditor::~RackEditor()
{
    stopTimer();
}

void RackEditor::timerCallback()
{
    totalMeter.push (totalReader.read (rack.totalMeter));
    layersPanel->updateMeters();

    const auto generation = monitor.getGeneration();
    if (generation != lastGeneration)
    {
        lastGeneration = generation;
        lastSnapshot = monitor.getSnapshot();
        processesPanel->update (lastSnapshot);
    }

    // Only interrupt DAW threads while someone is looking at the results.
    profiler.setSamplingEnabled (tabs.getCurrentContentComponent() == hostPanel && hostPanel->wantsSampling());

    const auto profilerGeneration = profiler.getGeneration();
    if (profilerGeneration != lastProfilerGeneration)
    {
        lastProfilerGeneration = profilerGeneration;
        hostPanel->update (profiler.getSnapshot());
    }

    repaint (0, 0, getWidth(), 70);
}

//==============================================================================
namespace
{
    juce::String priorityName (int p)
    {
        switch (p)
        {
            case 15:  return "Time critical";
            case 2:   return "Highest";
            case 1:   return "Above normal";
            case 0:   return "Normal";
            case -1:  return "Below normal";
            case -2:  return "Lowest";
            case -15: return "Idle";
            default:  return juce::String (p);
        }
    }

    bool looksLikeAudioThread (const HostProfiler::ThreadStat& t)
    {
        const auto n = t.name.toLowerCase();
        return t.priority >= 2 || n.contains ("audio") || n.contains ("asio") || n.contains ("dsp")
            || n.contains ("engine") || n.contains ("render") || n.contains ("mmcss");
    }

    juce::String cpuText (double v) { return v > 0.0 ? percent (v, v < 10.0 ? 2 : 1) : juce::String ("-"); }

    bool isOtherPlugin (const HostProfiler::ModuleStat& m)
    {
        return m.isPlugin && m.kind != "VstCpu (this plug-in)";
    }

    juce::String displayName (const HostProfiler::ModuleStat& m)
    {
        if (! m.isPlugin)
            return m.name;
        for (auto* ext : { ".vst3", ".dll", ".clap", ".aaxplugin" })
            if (m.name.endsWithIgnoreCase (ext))
                return m.name.dropLastCharacters ((int) std::strlen (ext));
        return m.name;
    }
}

HostPanel::HostPanel()
{
    for (auto* c : std::initializer_list<juce::Component*> { &samplingToggle, &advancedToggle, &busyThreadsOnly, &summary,
                                                             &modulesTitle, &threadsTitle, &modules, &threads })
        addAndMakeVisible (c);

    samplingToggle.setToggleState (true, juce::dontSendNotification);
    samplingToggle.setTooltip ("Briefly pauses busy DAW threads ~" + juce::String (HostProfiler::sampleRateHz)
                               + " times a second to see which plug-in is running. Only active while this tab is open.");
    busyThreadsOnly.setToggleState (true, juce::dontSendNotification);
    advancedToggle.onClick  = [this] { modules.refresh(); resized(); repaint(); };
    busyThreadsOnly.onClick = [this] { threads.refresh(); };

    for (auto* l : { &modulesTitle, &threadsTitle })
    {
        l->setFont (juce::FontOptions (15.0f, juce::Font::bold));
        l->setColour (juce::Label::textColourId, Palette::text);
    }
    modulesTitle.setText ("Plug-ins running in the DAW", juce::dontSendNotification);
    threadsTitle.setText ("DAW threads", juce::dontSendNotification);
    summary.setColour (juce::Label::textColourId, Palette::dim);
    summary.setFont (juce::FontOptions (13.0f));

    using M = HostProfiler::ModuleStat;
    modules.setColumns ({
        { "Plug-in",                240, [] (const M& m) { return displayName (m); }, nullptr, false },
        { "Status",                 110, [this] (const M& m)
                                         {
                                             if (! m.isPlugin) return juce::String();
                                             if (! sampling)   return juce::String ("Loaded");
                                             return m.cpuPercent >= 0.05 ? juce::String ("Processing") : juce::String ("Idle");
                                         }, nullptr, false },
        { "Est. CPU (% of 1 core)", 200, [] (const M& m) { return cpuText (m.cpuPercent); },
                                         [] (const M& m) { return m.cpuPercent; }, true },
        { "Vendor",                 160, [] (const M& m) { return m.vendor; }, nullptr, false },
        { "Format",                 120, [] (const M& m) { return m.kind; }, nullptr, false },
        { "Version",                 90, [] (const M& m) { return m.version; }, nullptr, false },
        { "Threads",                 70, [] (const M& m) { return juce::String (m.threadsStarted); },
                                         [] (const M& m) { return (double) m.threadsStarted; }, false },
    }, 2, false);
    modules.filter = [this] (const M& m)
    {
        return advancedToggle.getToggleState() || isOtherPlugin (m);
    };
    modules.highlight = [] (const M& m) { return m.isPlugin; };
    modules.dimmed    = [] (const M& m) { return m.kind == "Windows"; };
    modules.tooltip   = [] (const M& m) { return m.path; };
    modules.key       = [] (const M& m) { return m.base; };

    using T = HostProfiler::ThreadStat;
    threads.setColumns ({
        { "TID",                    70, [] (const T& t) { return juce::String (t.tid); }, [] (const T& t) { return (double) t.tid; }, false },
        { "Thread name",           220, [] (const T& t) { return t.name.isNotEmpty() ? t.name : juce::String ("(unnamed)"); }, nullptr, false },
        { "Priority",              100, [] (const T& t) { return priorityName (t.priority); }, nullptr, false },
        { "CPU (% of 1 core)",     180, [] (const T& t) { return cpuText (t.cpuPercent); }, [] (const T& t) { return t.cpuPercent; }, true },
        { "Started in",            170, [] (const T& t) { return t.startModule; }, nullptr, false },
        { "Mostly running in",     240, [] (const T& t) { return t.sampled ? t.topModule + "  (" + juce::String (juce::roundToInt (t.topShare)) + " %)"
                                                                           : juce::String ("-"); }, nullptr, false },
    }, 3, false);
    threads.filter    = [this] (const T& t) { return ! busyThreadsOnly.getToggleState() || t.cpuPercent >= 0.1; };
    threads.highlight = [] (const T& t) { return looksLikeAudioThread (t); };
    threads.key       = [] (const T& t) { return (juce::uint64) t.tid; };
}

void HostPanel::update (const HostProfiler::Snapshot& s)
{
    supported = s.supported;
    if (! s.supported)
    {
        summary.setText ("Seeing the DAW's plug-ins is only implemented on Windows.", juce::dontSendNotification);
        repaint();
        return;
    }

    sampling = s.sampling;
    juce::String host = "the DAW";
    int processing = 0;
    pluginCount = 0;
    for (auto& m : s.modules)
    {
        if (m.kind == "Host application")
            host = m.name;
        if (isOtherPlugin (m))
        {
            ++pluginCount;
            processing += m.cpuPercent >= 0.05 ? 1 : 0;
        }
    }

    modulesTitle.setText ("Plug-ins running in " + host, juce::dontSendNotification);
    summary.setText (juce::String (pluginCount) + " plug-in" + (pluginCount == 1 ? "" : "s") + " loaded"
                         + (s.sampling ? ",  " + juce::String (processing) + " processing audio right now" : juce::String())
                         + "     |     " + host + " CPU " + percent (s.processCpuPercent) + " of one core"
                         + (advancedToggle.getToggleState() ? "     |     " + juce::String ((int) s.modules.size()) + " modules, "
                                                                  + juce::String ((int) s.threads.size()) + " threads, "
                                                                  + juce::String ((juce::int64) s.samplesLastWindow) + " samples/s"
                                                            : juce::String()),
                     juce::dontSendNotification);

    modules.setRows (s.modules);
    threads.setRows (s.threads);
    repaint();
}

void HostPanel::paint (juce::Graphics& g)
{
    g.fillAll (Palette::background);

    if (supported && pluginCount == 0 && ! advancedToggle.getToggleState())
    {
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (15.0f));
        g.drawFittedText ("No other plug-ins are loaded in this DAW process yet.\n\n"
                          "If your DAW runs plug-ins in a separate process (plug-in sandboxing / bridging), they won't\n"
                          "appear here - look for that process in the \"System processes\" tab.",
                          modules.getBounds().reduced (20).withTrimmedTop (24), juce::Justification::centred, 5);
    }

    g.setColour (Palette::dim);
    g.setFont (juce::FontOptions (11.5f));
    g.drawFittedText ("Found by looking inside the DAW's process: nothing is loaded or changed. CPU is an estimate from "
                      "sampling the DAW's threads; several instances of the same plug-in are shown as one row.",
                      getLocalBounds().reduced (10, 4).removeFromBottom (30), juce::Justification::centredLeft, 2);
}

void HostPanel::resized()
{
    const bool advanced = advancedToggle.getToggleState();
    auto r = getLocalBounds().reduced (10, 8);
    r.removeFromBottom (30);

    auto bar = r.removeFromTop (26);
    samplingToggle.setBounds (bar.removeFromLeft (320));
    advancedToggle.setBounds (bar.removeFromLeft (290));
    busyThreadsOnly.setBounds (bar.removeFromLeft (170));
    busyThreadsOnly.setVisible (advanced);
    r.removeFromTop (6);

    auto top = advanced ? r.removeFromTop (r.getHeight() / 2) : r;
    modulesTitle.setBounds (top.removeFromTop (24));
    summary.setBounds (top.removeFromTop (20));
    top.removeFromTop (4);
    modules.setBounds (top);

    threadsTitle.setVisible (advanced);
    threads.setVisible (advanced);
    if (advanced)
    {
        r.removeFromTop (8);
        threadsTitle.setBounds (r.removeFromTop (22));
        threads.setBounds (r);
    }
}

void RackEditor::paint (juce::Graphics& g)
{
    g.fillAll (Palette::background);

    auto headerArea = getLocalBounds().removeFromTop (70);
    g.setColour (Palette::header);
    g.fillRect (headerArea);

    auto r = headerArea.reduced (14, 10);

    auto titleArea = r.removeFromLeft (220);
    g.setColour (Palette::text);
    g.setFont (juce::FontOptions (24.0f, juce::Font::bold));
    g.drawText ("VstCpu", titleArea.removeFromTop (30), juce::Justification::centredLeft);
    g.setColour (Palette::dim);
    g.setFont (juce::FontOptions (12.5f));
    g.drawText ("plug-in rack CPU monitor", titleArea, juce::Justification::centredLeft);

    // Stat cells, right to left.
    auto cell = [&] (int width, const juce::String& label, const juce::String& value, juce::Colour valueColour,
                     const juce::String& sub)
    {
        auto c = r.removeFromRight (width).reduced (6, 0);
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (11.5f));
        g.drawText (label, c.removeFromTop (14), juce::Justification::centredLeft);
        g.setColour (valueColour);
        g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
        g.drawText (value, c.removeFromTop (24), juce::Justification::centredLeft, true);
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (11.5f));
        g.drawText (sub, c, juce::Justification::centredLeft, true);
        r.removeFromRight (4);
    };

    const auto& s = lastSnapshot;
    cell (130, "SYSTEM CPU", percent (s.systemCpuPercent), loadColour ((float) s.systemCpuPercent / 100.0f),
          juce::String (s.numCores) + " logical cores");

    cell (200, "HOST PROCESS", percent (s.hostCpuPercent), loadColour ((float) s.hostCpuPercent / 100.0f),
          s.hostName.isEmpty() ? juce::String ("-") : s.hostName + "  " + juce::String (juce::roundToInt (s.hostMemoryMB)) + " MB");

    const auto layers = rack.getLayers();
    int running = 0;
    bool anySolo = false;
    for (auto& l : layers) anySolo = anySolo || l->solo.load();
    for (auto& l : layers) running += (l->active.load() && (! anySolo || l->solo.load())) ? 1 : 0;
    cell (120, "LAYERS", juce::String (running) + " / " + juce::String ((int) layers.size()), Palette::text, "active / loaded");

    const auto sr = rack.getSampleRate();
    cell (160, "AUDIO", sr > 0 ? juce::String (sr / 1000.0, 1) + " kHz" : juce::String ("idle"), Palette::text,
          juce::String (rack.getBlockSize()) + " smp blocks, lat " + juce::String (rack.getLatencySamples()));

    {
        auto c = r.removeFromRight (260).reduced (6, 0);
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (11.5f));
        g.drawText ("RACK DSP LOAD", c.removeFromTop (14), juce::Justification::centredLeft);
        g.setColour (loadColour (totalMeter.smoothed));
        g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
        auto valueRow = c.removeFromTop (24);
        g.drawText (totalMeter.hasAudio ? loadText (totalMeter.smoothed) : juce::String ("no audio"),
                    valueRow, juce::Justification::centredLeft);
        g.setColour (Palette::dim);
        g.setFont (juce::FontOptions (11.5f));
        g.drawText ("peak " + loadText (totalMeter.peakHold), valueRow.withTrimmedLeft (105), juce::Justification::centredLeft);
        drawLoadBar (g, c.removeFromTop (8).toFloat(), totalMeter.smoothed, totalMeter.peakHold);
    }
}

void RackEditor::resized()
{
    tabs.setBounds (getLocalBounds().withTrimmedTop (70));
}
