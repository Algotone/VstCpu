#pragma once

#include <juce_core/juce_core.h>
#include <map>
#include <vector>

// Looks inside the host (DAW) process that this plug-in is loaded into:
//  - every loaded module (DAW exe, plug-in binaries, drivers, system DLLs) with vendor/version
//  - every thread: name, priority, CPU, which module started it
//  - optional sampling profiler: briefly suspends busy threads (~250 Hz) and records which module
//    the instruction pointer is in, then splits each thread's measured CPU time between modules.
//    That gives an estimated CPU per plug-in binary even for plug-ins VstCpu does not host.
// Windows only; elsewhere the snapshot reports supported = false.
class HostProfiler : private juce::Thread
{
public:
    struct ModuleStat
    {
        juce::String name, path, kind, vendor, version;
        juce::uint64 base = 0, size = 0;
        bool isPlugin = false;
        bool isWait = false;   // ntdll / win32u: samples parked on a syscall there count as waits
        double cpuPercent = 0.0;     // estimated, % of one core
        double sampleShare = 0.0;    // share of all running samples, %
        int threadsStarted = 0;
    };

    struct ThreadStat
    {
        juce::uint32 tid = 0;
        juce::String name;
        int priority = 0;
        double cpuPercent = 0.0;     // % of one core
        juce::String startModule;
        juce::String topModule;      // module seen running most often in this thread
        double topShare = 0.0;
        bool sampled = false;
    };

    struct Snapshot
    {
        std::vector<ModuleStat> modules;
        std::vector<ThreadStat> threads;
        double processCpuPercent = 0.0;   // % of one core
        int numCores = 1;
        juce::uint64 samplesLastWindow = 0;
        bool sampling = false;
        bool supported = true;
        int generation = 0;
    };

    HostProfiler();
    ~HostProfiler() override;

    void setSamplingEnabled (bool shouldSample) noexcept { samplingEnabled = shouldSample; }
    bool isSamplingEnabled() const noexcept { return samplingEnabled; }

    Snapshot getSnapshot() const;
    int getGeneration() const;

    static constexpr int sampleRateHz = 500;   // mean; actual intervals are randomised

private:
    void run() override;

    struct Impl;
    std::unique_ptr<Impl> impl;
    std::atomic<bool> samplingEnabled { true };

    mutable juce::CriticalSection lock;
    Snapshot current;

    JUCE_DECLARE_NON_COPYABLE (HostProfiler)
};
