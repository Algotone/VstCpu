#pragma once

#include <juce_core/juce_core.h>
#include <unordered_map>
#include <vector>

// Samples every process on the machine once a second on its own thread: CPU % (Task-Manager
// style: share of all logical cores), working-set memory and thread count.
class ProcessMonitor : private juce::Thread
{
public:
    struct ProcessInfo
    {
        juce::String name;
        juce::uint32 pid = 0;
        juce::uint32 parentPid = 0;
        double cpuPercent = 0.0;
        double memoryMB = 0.0;
        int threads = 0;
        bool isHost = false;   // the process this plug-in runs in (the DAW)
    };

    struct Snapshot
    {
        std::vector<ProcessInfo> processes;
        double systemCpuPercent = 0.0;
        double hostCpuPercent = 0.0;
        double hostMemoryMB = 0.0;
        juce::String hostName;
        juce::uint32 hostPid = 0;
        int numCores = 1;
        int generation = 0;   // increments with every sample
        bool supported = true;
    };

    explicit ProcessMonitor (int intervalMs = 1000);
    ~ProcessMonitor() override;

    Snapshot getSnapshot() const;
    int getGeneration() const;

private:
    void run() override;
    void sample();

    struct PrevTimes { juce::uint64 creation = 0, cpu = 0; };

    const int intervalMs;
    std::unordered_map<juce::uint32, PrevTimes> previous;
    juce::uint64 previousWall = 0, previousSysIdle = 0, previousSysTotal = 0;

    mutable juce::CriticalSection lock;
    Snapshot current;

    JUCE_DECLARE_NON_COPYABLE (ProcessMonitor)
};
