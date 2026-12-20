cmake_minimum_required(VERSION 3.22)
project(VstCpu VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# -DJUCE_DIR=/path/to/JUCE, else the local copy, else downloaded.
set(VSTCPU_JUCE_TAG "8.0.18-security")
if(NOT DEFINED JUCE_DIR AND EXISTS "C:/Projects/JUCE_dl/JUCE-${VSTCPU_JUCE_TAG}/CMakeLists.txt")
    set(JUCE_DIR "C:/Projects/JUCE_dl/JUCE-${VSTCPU_JUCE_TAG}")
endif()
if(DEFINED JUCE_DIR)
    add_subdirectory(${JUCE_DIR} JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        URL https://github.com/juce-framework/JUCE/archive/refs/tags/${VSTCPU_JUCE_TAG}.zip)
    FetchContent_MakeAvailable(JUCE)
endif()

juce_add_plugin(VstCpu
    COMPANY_NAME "Algotone"
    PLUGIN_MANUFACTURER_CODE Flvb
    PLUGIN_CODE Vcpu
    FORMATS VST3 Standalone
    PRODUCT_NAME "VstCpu"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    VST3_CATEGORIES Fx Analyzer
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(VstCpu PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/ProcessMonitor.cpp
    Source/HostProfiler.cpp)

target_compile_definitions(VstCpu PUBLIC
    JUCE_PLUGINHOST_VST3=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(VstCpu
    PRIVATE
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if(WIN32)
    target_link_libraries(VstCpu PRIVATE psapi version)
endif()

# Hosting self-test: loads real VST3s into the rack and checks meters, bypass/solo and state.
#   cmake --build build --config Release --target RackTest
#   build\RackTest_artefacts\Release\RackTest.exe "C:\Program Files\Common Files\VST3\X.vst3"
juce_add_console_app(RackTest PRODUCT_NAME "RackTest")
target_sources(RackTest PRIVATE
    Tests/RackTest.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/ProcessMonitor.cpp
    Source/HostProfiler.cpp)
target_compile_definitions(RackTest PRIVATE
    JucePlugin_Name="VstCpu"
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)
target_link_libraries(RackTest PRIVATE juce::juce_audio_utils juce::juce_recommended_config_flags)
if(WIN32)
    target_link_libraries(RackTest PRIVATE psapi version)
endif()
