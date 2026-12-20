#include "ProcessMonitor.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <tlhelp32.h>
 #include <psapi.h>
#endif

ProcessMonitor::ProcessMonitor (int interval)
    : Thread ("VstCpu process monitor"), intervalMs (interval)
{
    startThread (juce::Thread::Priority::low);
}

ProcessMonitor::~ProcessMonitor()
{
    stopThread (3000);
}

ProcessMonitor::Snapshot ProcessMonitor::getSnapshot() const
{
    const juce::ScopedLock sl (lock);
    return current;
}

int ProcessMonitor::getGeneration() const
{
    const juce::ScopedLock sl (lock);
    return current.generation;
}

void ProcessMonitor::run()
{
    while (! threadShouldExit())
    {
        sample();
        wait (intervalMs);
    }
}

#if JUCE_WINDOWS

static juce::uint64 toU64 (const FILETIME& ft) noexcept
{
    return ((juce::uint64) ft.dwHighDateTime << 32) | (juce::uint64) ft.dwLowDateTime;
}

void ProcessMonitor::sample()
{
    Snapshot snap;
    snap.numCores = juce::jmax (1, juce::SystemStats::getNumCpus());
    snap.hostPid  = (juce::uint32) GetCurrentProcessId();

    FILETIME nowFt;
    GetSystemTimeAsFileTime (&nowFt);
    const auto now = toU64 (nowFt);
    const auto wallDelta = previousWall != 0 && now > previousWall ? (double) (now - previousWall) : 0.0;

    // Whole-system CPU
    FILETIME idleFt, kernelFt, userFt;
    double idleFraction = 0.0;
    if (GetSystemTimes (&idleFt, &kernelFt, &userFt))
    {
        const auto idle  = toU64 (idleFt);
        const auto total = toU64 (kernelFt) + toU64 (userFt);   // kernel time includes idle
        if (previousSysTotal != 0 && total > previousSysTotal)
        {
            idleFraction = (double) (idle - previousSysIdle) / (double) (total - previousSysTotal);
            snap.systemCpuPercent = juce::jlimit (0.0, 100.0, (1.0 - idleFraction) * 100.0);
        }
        previousSysIdle  = idle;
        previousSysTotal = total;
    }

    std::unordered_map<juce::uint32, PrevTimes> next;

    const HANDLE snapshot = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE)
    {
        PROCESSENTRY32W entry {};
        entry.dwSize = sizeof (entry);

        for (BOOL ok = Process32FirstW (snapshot, &entry); ok; ok = Process32NextW (snapshot, &entry))
        {
            ProcessInfo info;
            info.pid       = (juce::uint32) entry.th32ProcessID;
            info.parentPid = (juce::uint32) entry.th32ParentProcessID;
            info.threads   = (int) entry.cntThreads;
            info.name      = juce::String (entry.szExeFile);
            info.isHost    = info.pid == snap.hostPid;

            if (info.pid == 0)
            {
                info.name = "System Idle Process";
                info.cpuPercent = idleFraction * 100.0;
            }
            else if (const HANDLE h = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID))
            {
                FILETIME creation, exitT, kernel, user;
                if (GetProcessTimes (h, &creation, &exitT, &kernel, &user))
                {
                    const PrevTimes t { toU64 (creation), toU64 (kernel) + toU64 (user) };
                    const auto it = previous.find (info.pid);
                    if (wallDelta > 0.0 && it != previous.end() && it->second.creation == t.creation && t.cpu >= it->second.cpu)
                        info.cpuPercent = juce::jlimit (0.0, 100.0,
                                                        (double) (t.cpu - it->second.cpu) / wallDelta / snap.numCores * 100.0);
                    next[info.pid] = t;
                }

                PROCESS_MEMORY_COUNTERS pmc {};
                if (GetProcessMemoryInfo (h, &pmc, sizeof (pmc)))
                    info.memoryMB = (double) pmc.WorkingSetSize / (1024.0 * 1024.0);

                CloseHandle (h);
            }

            if (info.isHost)
            {
                snap.hostCpuPercent = info.cpuPercent;
                snap.hostMemoryMB   = info.memoryMB;
                snap.hostName       = info.name;
            }

            snap.processes.push_back (std::move (info));
        }

        CloseHandle (snapshot);
    }

    previous.swap (next);
    previousWall = now;

    const juce::ScopedLock sl (lock);
    snap.generation = current.generation + 1;
    current = std::move (snap);
}

#else

void ProcessMonitor::sample()
{
    // Process enumeration is implemented for Windows only.
    const juce::ScopedLock sl (lock);
    current.supported = false;
    current.numCores = juce::jmax (1, juce::SystemStats::getNumCpus());
    ++current.generation;
}

#endif
