#pragma once

#include "PluginProcessor.h"
#include "ProcessMonitor.h"
#include "HostProfiler.h"
#include "DataTable.h"
#include <map>

//==============================================================================
// Rolling meter state for one load source, owned by the UI.
struct MeterDisplay
{
    static constexpr int historySize = 180;   // 6 s at 30 Hz

    void push (const LoadReader::Reading& r);

    float smoothed = 0.0f;     // fraction of real time
    float peakHold = 0.0f;
    float blockMicros = 0.0f;
    bool hasAudio = false;
    std::vector<float> history = std::vector<float> (historySize, 0.0f);
    int writePos = 0;
};

//==============================================================================
class LayerRow : public juce::Component
{
public:
    LayerRow (RackProcessor&, LayerPtr);

    void refreshFromLayer (int index, bool anySolo, bool isSelected);
    void updateMeter (float rackShare);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    std::function<void (int uid)> onSelect;

    LayerPtr layer;
    LoadReader reader;
    MeterDisplay meter;

private:
    RackProcessor& processor;
    juce::TextButton powerButton { "ON" }, soloButton { "S" }, editButton { "Edit" },
                     upButton, downButton, removeButton;
    int index = 0;
    bool anySolo = false, selected = false;
    float share = 0.0f;
    juce::Rectangle<int> infoArea, meterArea, graphArea;
};

//==============================================================================
// Everything about the selected layer: identity, I/O, latency, parameters, plus live and
// session statistics and a large load graph.
class LayerDetails : public juce::Component
{
public:
    explicit LayerDetails (RackProcessor&);

    void setLayer (LayerPtr, const MeterDisplay*);
    const LayerPtr& getLayer() const noexcept { return layer; }
    void refreshInfo();
    void paint (juce::Graphics&) override;
    void resized() override;

    std::function<void()> onClose;

private:
    void resetStats();

    RackProcessor& processor;
    LayerPtr layer;
    const MeterDisplay* live = nullptr;
    std::vector<std::pair<juce::String, juce::String>> info;
    juce::TextButton editButton { "Open editor" }, resetButton { "Reset stats" }, closeButton { "Hide details" };
    juce::uint64 blocksBase = 0, overloadsBase = 0;
    double busyBase = 0.0, audioBase = 0.0;
    juce::Rectangle<int> infoArea, statsArea, graphArea;
};

//==============================================================================
class LayersPanel : public juce::Component,
                    private juce::ChangeListener
{
public:
    explicit LayersPanel (RackProcessor&);
    ~LayersPanel() override;

    void updateMeters();
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void rebuildRows();
    void showAddMenu();
    void showPluginManager();
    void layoutRows();
    void selectLayer (int uid);

    RackProcessor& processor;
    LayerDetails details { processor };
    juce::TextButton addButton { "+ Add plug-in" }, managerButton { "Plug-in manager / scan..." },
                     clearButton { "Remove all" };
    juce::Label hintLabel;
    juce::Viewport viewport;
    juce::Component rowHolder;
    std::vector<std::unique_ptr<LayerRow>> rows;
    int selectedUid = 0;
    std::unique_ptr<juce::DocumentWindow> managerWindow;
};

//==============================================================================
class ProcessesPanel : public juce::Component,
                       private juce::TableListBoxModel
{
public:
    ProcessesPanel();

    void update (const ProcessMonitor::Snapshot&);
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    enum ColumnIds { colName = 1, colPid, colCpu, colMemory, colThreads };

    int getNumRows() override;
    void paintRowBackground (juce::Graphics&, int row, int w, int h, bool selected) override;
    void paintCell (juce::Graphics&, int row, int col, int w, int h, bool selected) override;
    void sortOrderChanged (int newSortColumnId, bool isForwards) override;
    void selectedRowsChanged (int lastRowSelected) override;

    void applyFilterAndSort();

    juce::Label filterLabel { {}, "Filter:" };
    juce::TextEditor filterBox;
    juce::ToggleButton onlyBusy { "Only processes using CPU" };
    juce::Label summary;
    juce::TableListBox table;

    ProcessMonitor::Snapshot snapshot;
    std::vector<ProcessMonitor::ProcessInfo> shown;
    juce::uint32 selectedPid = 0;
    bool restoringSelection = false;
};

//==============================================================================
// What the DAW itself is running: loaded plug-in binaries with estimated CPU (sampling
// profiler), and every DAW thread.
class HostPanel : public juce::Component
{
public:
    HostPanel();

    void update (const HostProfiler::Snapshot&);
    bool wantsSampling() const { return samplingToggle.getToggleState(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::ToggleButton samplingToggle { "Measure CPU per plug-in (live sampling)" };
    juce::ToggleButton advancedToggle { "Advanced: all modules + DAW threads" };
    juce::ToggleButton busyThreadsOnly { "Busy threads only" };
    juce::Label summary, modulesTitle, threadsTitle;
    DataTable<HostProfiler::ModuleStat> modules;
    DataTable<HostProfiler::ThreadStat> threads;
    bool sampling = false, supported = true;
    int pluginCount = 0;
};

//==============================================================================
class RackEditor : public juce::AudioProcessorEditor,
                   private juce::Timer
{
public:
    explicit RackEditor (RackProcessor&);
    ~RackEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    RackProcessor& rack;
    ProcessMonitor monitor;
    ProcessMonitor::Snapshot lastSnapshot;
    int lastGeneration = -1;

    HostProfiler profiler;
    int lastProfilerGeneration = -1;

    LoadReader totalReader;
    MeterDisplay totalMeter;

    juce::TooltipWindow tooltipWindow { this, 400 };
    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    LayersPanel* layersPanel = nullptr;
    HostPanel* hostPanel = nullptr;
    ProcessesPanel* processesPanel = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RackEditor)
};
