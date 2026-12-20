// Hosting self-test: loads real VST3 plug-ins into the rack, runs audio, and checks the
// per-layer CPU meters, bypass/solo, reordering and state save/restore.
//   RackTest.exe "C:\Program Files\Common Files\VST3\Some.vst3" [more.vst3 ...]

#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/HostProfiler.h"
#include <cstdio>

static int failures = 0;
static void check (bool ok, const char* what)
{
    std::printf ("  [%s] %s\n", ok ? " OK " : "FAIL", what);
    if (! ok) ++failures;
}

static void runBlocks (RackProcessor& rack, int numBlocks, int blockSize)
{
    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midi;
    juce::Random rng (1);
    for (int b = 0; b < numBlocks; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < blockSize; ++i)
                buffer.setSample (ch, i, rng.nextFloat() * 0.2f - 0.1f);
        rack.processBlock (buffer, midi);
        midi.clear();
    }
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    auto rack = std::make_unique<RackProcessor>();
    auto& host = rack->getHostContext();

    juce::OwnedArray<juce::PluginDescription> found;
    for (int i = 1; i < argc; ++i)
        for (auto* format : host.formatManager.getFormats())
            format->findAllTypesForFile (found, juce::String (argv[i]));

    std::printf ("Found %d plug-in type(s)\n", found.size());
    if (found.isEmpty())
        return 1;

    const double sr = 48000.0;
    const int bs = 256;
    rack->setRateAndBufferSizeDetails (sr, bs);
    rack->prepareToPlay (sr, bs);

    for (auto* d : found)
    {
        juce::String error;
        const bool ok = rack->addPlugin (*d, error);
        std::printf ("  load %-30s %s %s\n", d->name.toRawUTF8(), ok ? "ok" : "FAILED", error.toRawUTF8());
    }

    auto layers = rack->getLayers();
    check (! layers.empty(), "at least one layer loaded");
    if (layers.empty())
        return 1;

    std::vector<LoadReader> readers (layers.size());
    for (size_t i = 0; i < layers.size(); ++i) readers[i].read (layers[i]->meter);

    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    runBlocks (*rack, 2000, bs);
    const auto wallMs = juce::Time::getMillisecondCounterHiRes() - t0;
    std::printf ("Processed %.1f s of audio in %.0f ms\n", 2000.0 * bs / sr, wallMs);

    float sum = 0.0f;
    for (size_t i = 0; i < layers.size(); ++i)
    {
        const auto r = readers[i].read (layers[i]->meter);
        sum += r.average;
        std::printf ("  layer %d %-28s avg %.3f %%  peak %.3f %%  last block %.1f us\n", (int) i + 1,
                     layers[i]->description.name.toRawUTF8(), r.average * 100.0, r.peak * 100.0, r.blockMicros);
        check (r.hasAudio && r.average > 0.0f, "layer meter registered processing time");
    }

    LoadReader totalReader;
    totalReader.read (rack->totalMeter);   // baseline is zero; this read covers everything so far
    check (rack->totalMeter.totalBusySeconds.load() > 0.0, "rack total meter accumulated");

    // Bypass the first layer: its meter must stop accumulating.
    rack->setLayerActive (layers[0]->uid, false);
    readers[0].read (layers[0]->meter);
    runBlocks (*rack, 200, bs);
    check (! readers[0].read (layers[0]->meter).hasAudio, "bypassed layer does no processing");
    rack->setLayerActive (layers[0]->uid, true);

    if (layers.size() > 1)
    {
        // Solo the last layer: all others stop.
        rack->setLayerSolo (layers.back()->uid, true);
        for (size_t i = 0; i < layers.size(); ++i) readers[i].read (layers[i]->meter);
        runBlocks (*rack, 200, bs);
        bool othersSilent = true;
        for (size_t i = 0; i + 1 < layers.size(); ++i)
            othersSilent = othersSilent && ! readers[i].read (layers[i]->meter).hasAudio;
        check (othersSilent && readers.back().read (layers.back()->meter).hasAudio, "solo processes only the soloed layer");
        rack->setLayerSolo (layers.back()->uid, false);

        const auto firstUid = layers[0]->uid;
        rack->moveLayer (firstUid, +1);
        check (rack->getLayers()[1]->uid == firstUid, "move layer down");
        rack->moveLayer (firstUid, -1);
    }

    // Optional: render the editor with live meters to a PNG (env VSTCPU_SNAPSHOT=path.png).
    if (const auto snapshotPath = juce::SystemStats::getEnvironmentVariable ("VSTCPU_SNAPSHOT", {}); snapshotPath.isNotEmpty())
    {
        if (layers.size() > 1)
            rack->setLayerActive (layers[1]->uid, false);   // show a bypassed row too

        std::unique_ptr<juce::AudioProcessorEditor> editor (rack->createEditor());
        editor->setSize (1100, 720);

        auto save = [&] (const juce::String& suffix)
        {
            const auto file = juce::File (snapshotPath).getSiblingFile (juce::File (snapshotPath).getFileNameWithoutExtension()
                                                                        + suffix + ".png");
            file.deleteFile();
            juce::FileOutputStream out { file };
            juce::PNGImageFormat().writeImageToStream (editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f), out);
        };

        std::function<void (juce::Component&)> visit;
        juce::TabbedComponent* tabs = nullptr;
        LayerRow* firstRow = nullptr;
        visit = [&] (juce::Component& c)
        {
            if (auto* t = dynamic_cast<juce::TabbedComponent*> (&c)) tabs = t;
            if (auto* r = dynamic_cast<LayerRow*> (&c); r != nullptr && firstRow == nullptr) firstRow = r;
            for (auto* child : c.getChildren()) visit (*child);
        };
        visit (*editor);

        std::atomic<bool> stop { false };
        std::thread audio ([&]
        {
            // Paced by spinning on the high-resolution clock, not Sleep(): a real audio thread is
            // woken by the sound card's clock, which is unrelated to the system timer tick that
            // the profiler's own timer also runs on.
            juce::Thread::setCurrentThreadName ("Test audio thread");
            const auto period = juce::Time::secondsToHighResolutionTicks (bs / sr);
            auto next = juce::Time::getHighResolutionTicks();
            while (! stop)
            {
                runBlocks (*rack, 1, bs);
                next += period;
                while (juce::Time::getHighResolutionTicks() < next && ! stop) {}
            }
        });

        if (tabs != nullptr)
            tabs->setCurrentTabIndex (1);   // rack
        if (firstRow != nullptr && firstRow->onSelect != nullptr)
            firstRow->onSelect (firstRow->layer->uid);   // open the details panel
        juce::MessageManager::getInstance()->runDispatchLoopUntil (4000);
        save ("_layers");

        // Independent profiler run, printed for comparison with the rack's own per-layer meters.
        if (layers.size() > 1)
            rack->setLayerActive (layers[1]->uid, true);
        HostProfiler profiler;
        if (tabs != nullptr)
            tabs->setCurrentTabIndex (0);   // running in DAW
        juce::MessageManager::getInstance()->runDispatchLoopUntil (6000);
        save ("_daw");

        std::printf ("Profiler estimate vs. rack meters (audio thread running in real time):\n");
        for (auto& m : profiler.getSnapshot().modules)
            if (m.cpuPercent >= 0.2 || m.isPlugin)
                std::printf ("  %-28s %-22s est %6.2f %% of a core   samples %5.1f %%\n", m.name.toRawUTF8(),
                             m.kind.toRawUTF8(), m.cpuPercent, m.sampleShare);
        for (auto& l : rack->getLayers())
        {
            const auto busy = l->meter.totalBusySeconds.load();
            std::printf ("  rack meter %-20s session avg %.2f %% of buffer time\n", l->description.name.toRawUTF8(),
                         100.0 * busy / juce::jmax (1.0e-9, l->meter.totalAudioSeconds.load()));
        }

        stop = true;
        audio.join();
        editor.reset();

        if (layers.size() > 1)
            rack->setLayerActive (layers[1]->uid, true);
    }

    // State round trip into a fresh instance.
    rack->setLayerActive (layers[0]->uid, false);
    juce::MemoryBlock state;
    rack->getStateInformation (state);

    auto restored = std::make_unique<RackProcessor>();
    restored->setRateAndBufferSizeDetails (sr, bs);
    restored->prepareToPlay (sr, bs);
    restored->setStateInformation (state.getData(), (int) state.getSize());
    const auto restoredLayers = restored->getLayers();
    check (restoredLayers.size() == layers.size(), "state restore recreates all layers");
    if (! restoredLayers.empty())
    {
        check (! restoredLayers[0]->active.load(), "state restore keeps bypass flag");
        check (restoredLayers[0]->description.name == layers[0]->description.name, "state restore keeps order");
    }
    runBlocks (*restored, 50, bs);

    rack->removeLayer (layers[0]->uid);
    check (rack->getLayers().size() == layers.size() - 1, "remove layer");
    layers.clear();
    rack->removeAllLayers();
    check (rack->getLayers().empty(), "remove all layers");

    restored.reset();
    rack.reset();

    std::printf ("\n%s (%d failure(s))\n", failures == 0 ? "ALL PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
