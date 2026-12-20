#pragma once

#include <juce_audio_utils/juce_audio_utils.h>

// Plug-in format manager + list of scanned plug-ins, shared by every VstCpu instance in the
// host process (via juce::SharedResourcePointer) and persisted in the user's app-data folder.
class HostContext : private juce::ChangeListener
{
public:
    HostContext()
    {
        juce::addDefaultFormatsToManager (formatManager);

        juce::PropertiesFile::Options options;
        options.applicationName     = "VstCpu";
        options.folderName          = "VstCpu";
        options.filenameSuffix      = ".settings";
        options.osxLibrarySubFolder = "Application Support";
        properties = std::make_unique<juce::PropertiesFile> (options);

        deadMansPedalFile = properties->getFile().getSiblingFile ("RecentlyCrashedPluginsList");

        if (auto xml = properties->getXmlValue ("knownPlugins"))
            knownPlugins.recreateFromXml (*xml);

        knownPlugins.addChangeListener (this);
    }

    ~HostContext() override
    {
        knownPlugins.removeChangeListener (this);
        save();
    }

    void save()
    {
        if (auto xml = knownPlugins.createXml())
        {
            properties->setValue ("knownPlugins", xml.get());
            properties->saveIfNeeded();
        }
    }

    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;
    std::unique_ptr<juce::PropertiesFile> properties;
    juce::File deadMansPedalFile;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { save(); }

    JUCE_DECLARE_NON_COPYABLE (HostContext)
};
