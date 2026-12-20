#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    // Window that shows a hosted plug-in's own editor. Closing just hides it; it is destroyed
    // with its layer (before the plug-in instance, as JUCE requires).
    class PluginWindow final : public juce::DocumentWindow
    {
    public:
        PluginWindow (juce::AudioPluginInstance& plugin, const juce::String& title)
            : DocumentWindow (title, juce::Colour (0xff1e2228), DocumentWindow::closeButton)
        {
            setUsingNativeTitleBar (true);

            juce::AudioProcessorEditor* editor = nullptr;
            if (plugin.hasEditor())
                editor = plugin.createEditorAndMakeActive();
            if (editor == nullptr)
                editor = new juce::GenericAudioProcessorEditor (plugin);

            setContentOwned (editor, true);
            setResizable (editor->isResizable(), false);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }

        void closeButtonPressed() override { setVisible (false); }
    };
}

//==============================================================================
RackProcessor::RackProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

RackProcessor::~RackProcessor()
{
    for (auto& l : layers)
        l->editorWindow.reset();   // editors must go before their plug-ins

    const juce::ScopedLock sl (layerLock);
    layers.clear();
}

//==============================================================================
bool RackProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;

    const auto in = layouts.getMainInputChannelSet();
    return in.isDisabled() || in == out;
}

void RackProcessor::prepareLayer (Layer& l, double sampleRate, int samplesPerBlock)
{
    auto& p = *l.instance;

    // Ask for a stereo main bus; keep the plug-in's own layout if it refuses.
    p.enableAllBuses();
    auto layout = p.getBusesLayout();
    if (! layout.inputBuses.isEmpty())  layout.inputBuses.getReference (0)  = juce::AudioChannelSet::stereo();
    if (! layout.outputBuses.isEmpty()) layout.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
    if (p.checkBusesLayoutSupported (layout))
        p.setBusesLayout (layout);

    p.setRateAndBufferSizeDetails (sampleRate, samplesPerBlock);
    p.prepareToPlay (sampleRate, samplesPerBlock);

    const int channels = juce::jmax (2, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels());
    l.buffer.setSize (channels, juce::jmax (1, samplesPerBlock), false, true, false);
    l.latencySamples = p.getLatencySamples();
}

void RackProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    const juce::ScopedLock sl (layerLock);

    for (auto& l : layers)
    {
        if (isPrepared)
            l->instance->releaseResources();
        prepareLayer (*l, sampleRate, samplesPerBlock);
    }

    isPrepared = true;
    juce::MessageManager::callAsync ([w = juce::WeakReference<RackProcessor> (this)]
    {
        if (w != nullptr)
            w->updateLatency();
    });
}

void RackProcessor::releaseResources()
{
    const juce::ScopedLock sl (layerLock);
    for (auto& l : layers)
        l->instance->releaseResources();
    isPrepared = false;
}

double RackProcessor::getTailLengthSeconds() const
{
    double tail = 0.0;
    const juce::ScopedLock sl (layerLock);
    for (auto& l : layers)
        if (l->active)
            tail = juce::jmax (tail, l->instance->getTailLengthSeconds());
    return tail;
}

//==============================================================================
void RackProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;

    const auto blockStart  = juce::Time::getHighResolutionTicks();
    const int numSamples   = buffer.getNumSamples();
    const int numChannels  = getTotalNumOutputChannels();
    const double audioSecs = getSampleRate() > 0.0 ? numSamples / getSampleRate() : 0.0;

    for (int ch = getTotalNumInputChannels(); ch < numChannels; ++ch)
        buffer.clear (ch, 0, numSamples);

    if (numSamples == 0)
        return;

    const juce::ScopedTryLock sl (layerLock);

    if (! sl.isLocked())
    {
        // The chain is being edited on the message thread: pass audio through dry rather than
        // block the audio thread.
        skippedBlocks.fetch_add (1, std::memory_order_relaxed);
    }
    else
    {
        bool anySolo = false;
        for (auto& l : layers)
            anySolo = anySolo || l->solo.load (std::memory_order_relaxed);

        for (auto& l : layers)
        {
            const bool on = l->active.load (std::memory_order_relaxed)
                         && (! anySolo || l->solo.load (std::memory_order_relaxed));
            l->processedLastBlock.store (on, std::memory_order_relaxed);

            if (! on)
                continue;

            auto& scratch = l->buffer;
            const int pluginChannels = scratch.getNumChannels();

            if (scratch.getNumSamples() < numSamples)   // host exceeded its announced block size
                scratch.setSize (pluginChannels, numSamples, false, true, true);

            for (int ch = 0; ch < pluginChannels; ++ch)
            {
                if (ch < numChannels)
                    scratch.copyFrom (ch, 0, buffer, ch, 0, numSamples);
                else
                    scratch.clear (ch, 0, numSamples);
            }

            juce::AudioBuffer<float> view (scratch.getArrayOfWritePointers(), pluginChannels, numSamples);

            const auto t0 = juce::Time::getHighResolutionTicks();
            l->instance->processBlock (view, midi);
            const auto t1 = juce::Time::getHighResolutionTicks();

            const int pluginOutputs = l->instance->getTotalNumOutputChannels();
            for (int ch = 0; ch < numChannels; ++ch)
            {
                if (ch < pluginOutputs)
                    buffer.copyFrom (ch, 0, view, ch, 0, numSamples);
                else if (pluginOutputs == 1)
                    buffer.copyFrom (ch, 0, view, 0, 0, numSamples);   // mono plug-in -> both sides
            }

            l->meter.add (juce::Time::highResolutionTicksToSeconds (t1 - t0), audioSecs);
        }
    }

    totalMeter.add (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - blockStart),
                    audioSecs);
}

//==============================================================================
std::vector<LayerPtr> RackProcessor::getLayers() const
{
    const juce::ScopedLock sl (layerLock);
    return layers;
}

LayerPtr RackProcessor::findLayer (int uid) const
{
    const juce::ScopedLock sl (layerLock);
    for (auto& l : layers)
        if (l->uid == uid)
            return l;
    return {};
}

bool RackProcessor::addPlugin (const juce::PluginDescription& desc, juce::String& error)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (desc.name == JucePlugin_Name)
    {
        error = "VstCpu can't host itself.";
        return false;
    }

    const double sr = getSampleRate() > 0.0 ? getSampleRate() : 44100.0;
    const int bs    = getBlockSize()  > 0   ? getBlockSize()  : 512;

    auto instance = host->formatManager.createPluginInstance (desc, sr, bs, error);
    if (instance == nullptr)
    {
        if (error.isEmpty())
            error = "Could not load " + desc.name;
        return false;
    }

    auto layer = std::make_shared<Layer>();
    layer->uid = nextUid++;
    layer->description = desc;
    layer->instance = std::move (instance);
    prepareLayer (*layer, sr, bs);   // done before it is visible to the audio thread

    {
        const juce::ScopedLock sl (layerLock);
        layers.push_back (layer);
    }

    updateLatency();
    sendChangeMessage();
    return true;
}

void RackProcessor::removeLayer (int uid)
{
    JUCE_ASSERT_MESSAGE_THREAD

    auto layer = findLayer (uid);
    if (layer == nullptr)
        return;

    layer->editorWindow.reset();

    {
        const juce::ScopedLock sl (layerLock);
        layers.erase (std::remove (layers.begin(), layers.end(), layer), layers.end());
    }

    layer->instance->releaseResources();
    updateLatency();
    sendChangeMessage();
    // The instance is destroyed here or when the editor drops its last reference: always on
    // the message thread, never inside the audio callback.
}

void RackProcessor::removeAllLayers()
{
    JUCE_ASSERT_MESSAGE_THREAD

    std::vector<LayerPtr> old;
    for (auto& l : getLayers())
        l->editorWindow.reset();

    {
        const juce::ScopedLock sl (layerLock);
        old.swap (layers);
    }

    for (auto& l : old)
        l->instance->releaseResources();

    updateLatency();
    sendChangeMessage();
}

void RackProcessor::moveLayer (int uid, int delta)
{
    {
        const juce::ScopedLock sl (layerLock);
        for (size_t i = 0; i < layers.size(); ++i)
        {
            if (layers[i]->uid != uid)
                continue;

            const auto target = (int) i + delta;
            if (target >= 0 && target < (int) layers.size())
                std::swap (layers[i], layers[(size_t) target]);
            break;
        }
    }
    sendChangeMessage();
}

void RackProcessor::setLayerActive (int uid, bool shouldBeActive)
{
    if (auto l = findLayer (uid))
    {
        l->active = shouldBeActive;
        updateLatency();
        sendChangeMessage();
    }
}

void RackProcessor::setLayerSolo (int uid, bool shouldSolo)
{
    if (auto l = findLayer (uid))
    {
        l->solo = shouldSolo;
        updateLatency();
        sendChangeMessage();
    }
}

void RackProcessor::showLayerEditor (int uid)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (auto l = findLayer (uid))
    {
        if (l->editorWindow == nullptr)
            l->editorWindow = std::make_unique<PluginWindow> (*l->instance,
                                                              l->description.name + "  -  VstCpu layer");
        l->editorWindow->setVisible (true);
        l->editorWindow->toFront (true);
    }
}

void RackProcessor::updateLatency()
{
    int total = 0;
    {
        const juce::ScopedLock sl (layerLock);
        bool anySolo = false;
        for (auto& l : layers)
            anySolo = anySolo || l->solo;

        for (auto& l : layers)
        {
            l->latencySamples = l->instance->getLatencySamples();
            if (l->active && (! anySolo || l->solo))
                total += l->latencySamples;
        }
    }

    if (total != getLatencySamples())
        setLatencySamples (total);
}

//==============================================================================
void RackProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::XmlElement root ("VSTCPU_RACK");
    root.setAttribute ("version", 1);

    for (auto& l : getLayers())
    {
        auto* e = root.createNewChildElement ("LAYER");
        e->setAttribute ("active", l->active.load());
        e->setAttribute ("solo", l->solo.load());
        e->addChildElement (l->description.createXml().release());

        juce::MemoryBlock state;
        l->instance->getStateInformation (state);
        e->createNewChildElement ("STATE")->addTextElement (state.toBase64Encoding());
    }

    copyXmlToBinary (root, destData);
}

void RackProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::shared_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml == nullptr || ! xml->hasTagName ("VSTCPU_RACK"))
        return;

    // Plug-ins must be created on the message thread.
    if (juce::MessageManager::getInstance()->isThisTheMessageThread())
        restoreFromXml (*xml);
    else
        juce::MessageManager::callAsync ([w = juce::WeakReference<RackProcessor> (this), xml]
        {
            if (w != nullptr)
                w->restoreFromXml (*xml);
        });
}

void RackProcessor::restoreFromXml (const juce::XmlElement& root)
{
    removeAllLayers();

    for (auto* e : root.getChildWithTagNameIterator ("LAYER"))
    {
        juce::PluginDescription desc;
        auto* descXml = e->getChildByName ("PLUGIN");
        if (descXml == nullptr || ! desc.loadFromXml (*descXml))
            continue;

        juce::String error;
        if (! addPlugin (desc, error))
        {
            DBG ("VstCpu: could not restore " << desc.name << ": " << error);
            continue;
        }

        auto layer = getLayers().back();
        layer->active = e->getBoolAttribute ("active", true);
        layer->solo   = e->getBoolAttribute ("solo", false);

        if (auto* stateXml = e->getChildByName ("STATE"))
        {
            juce::MemoryBlock state;
            if (state.fromBase64Encoding (stateXml->getAllSubText()) && state.getSize() > 0)
                layer->instance->setStateInformation (state.getData(), (int) state.getSize());
        }
    }

    updateLatency();
    sendChangeMessage();
}

//==============================================================================
juce::AudioProcessorEditor* RackProcessor::createEditor()
{
    return new RackEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new RackProcessor();
}
