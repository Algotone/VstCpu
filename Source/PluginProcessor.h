#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include <atomic>
#include <memory>
#include <vector>

#include "HostContext.h"

//==============================================================================
// Lock-free DSP load accumulator. The audio thread is the only writer of the running totals;
// readers keep their previous totals and take deltas (see LoadReader), so nothing is ever reset
// across threads.
struct LoadMeter
{
    std::atomic<double> totalBusySeconds  { 0.0 };   // time spent inside processBlock
    std::atomic<double> totalAudioSeconds { 0.0 };   // audio time those blocks represented
    std::atomic<float>  peakLoad          { 0.0f };  // max per-block load since last read
    std::atomic<float>  lastBlockMicros   { 0.0f };

    // Session statistics (the UI resets them by remembering baselines / exchanging the max).
    std::atomic<juce::uint64> blocks       { 0 };
    std::atomic<juce::uint64> overloads    { 0 };      // blocks that took longer than the buffer lasts
    std::atomic<float>  worstBlockMicros   { 0.0f };
    std::atomic<float>  worstLoad          { 0.0f };

    void add (double busySeconds, double audioSeconds) noexcept
    {
        totalBusySeconds.store  (totalBusySeconds.load  (std::memory_order_relaxed) + busySeconds,  std::memory_order_relaxed);
        totalAudioSeconds.store (totalAudioSeconds.load (std::memory_order_relaxed) + audioSeconds, std::memory_order_relaxed);
        const auto micros = (float) (busySeconds * 1.0e6);
        lastBlockMicros.store (micros, std::memory_order_relaxed);
        blocks.store (blocks.load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        if (micros > worstBlockMicros.load (std::memory_order_relaxed))
            worstBlockMicros.store (micros, std::memory_order_relaxed);

        if (audioSeconds > 0.0)
        {
            const auto load = (float) (busySeconds / audioSeconds);
            if (load > peakLoad.load (std::memory_order_relaxed))
                peakLoad.store (load, std::memory_order_relaxed);
            if (load > worstLoad.load (std::memory_order_relaxed))
                worstLoad.store (load, std::memory_order_relaxed);
            if (load > 1.0f)
                overloads.store (overloads.load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        }
    }
};

// Reader side (message thread). Returns load as a fraction of real time (1.0 = 100 % of the
// buffer period spent processing).
struct LoadReader
{
    struct Reading { float average = 0.0f, peak = 0.0f, blockMicros = 0.0f; bool hasAudio = false; };

    Reading read (LoadMeter& m) noexcept
    {
        const auto busy  = m.totalBusySeconds.load();
        const auto audio = m.totalAudioSeconds.load();
        Reading r;
        const auto dAudio = audio - lastAudio;
        if (dAudio > 0.0)
        {
            r.average  = (float) ((busy - lastBusy) / dAudio);
            r.hasAudio = true;
        }
        r.peak        = m.peakLoad.exchange (0.0f);
        r.blockMicros = m.lastBlockMicros.load();
        lastBusy  = busy;
        lastAudio = audio;
        return r;
    }

    double lastBusy = 0.0, lastAudio = 0.0;
};

//==============================================================================
// One hosted plug-in in the serial chain.
struct Layer
{
    int uid = 0;
    juce::PluginDescription description;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    juce::AudioBuffer<float> buffer;          // sized in prepare, used only on the audio thread
    int latencySamples = 0;

    std::atomic<bool> active { true };
    std::atomic<bool> solo   { false };
    std::atomic<bool> processedLastBlock { false };
    LoadMeter meter;

    std::unique_ptr<juce::DocumentWindow> editorWindow;   // message thread only
};

using LayerPtr = std::shared_ptr<Layer>;

//==============================================================================
class RackProcessor : public juce::AudioProcessor,
                      public juce::ChangeBroadcaster
{
public:
    RackProcessor();
    ~RackProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //============================================================================== message thread
    bool addPlugin (const juce::PluginDescription&, juce::String& error);
    void removeLayer (int uid);
    void removeAllLayers();
    void moveLayer (int uid, int delta);
    void setLayerActive (int uid, bool);
    void setLayerSolo (int uid, bool);
    void showLayerEditor (int uid);

    std::vector<LayerPtr> getLayers() const;   // snapshot of the chain, in order
    HostContext& getHostContext() noexcept { return *host; }

    LoadMeter totalMeter;                        // whole rack (all layers + copying)
    std::atomic<int> skippedBlocks { 0 };        // blocks passed dry while the chain was being edited

private:
    void prepareLayer (Layer&, double sampleRate, int blockSize);
    void restoreFromXml (const juce::XmlElement&);
    void updateLatency();
    LayerPtr findLayer (int uid) const;

    juce::SharedResourcePointer<HostContext> host;

    mutable juce::CriticalSection layerLock;   // audio thread only ever try-locks this
    std::vector<LayerPtr> layers;
    int nextUid = 1;
    bool isPrepared = false;

    JUCE_DECLARE_WEAK_REFERENCEABLE (RackProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RackProcessor)
};
