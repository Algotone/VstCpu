#include "HostProfiler.h"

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
 #include <algorithm>
 #include <cstring>

namespace
{
    juce::uint64 toU64 (const FILETIME& ft) noexcept
    {
        return ((juce::uint64) ft.dwHighDateTime << 32) | (juce::uint64) ft.dwLowDateTime;
    }

    juce::uint64 wallNow() noexcept
    {
        FILETIME ft;
        GetSystemTimeAsFileTime (&ft);
        return toU64 (ft);
    }

    void moduleAnchor() {}   // its address identifies VstCpu's own module

    using GetThreadDescriptionFn     = HRESULT (WINAPI*) (HANDLE, PWSTR*);
    using NtQueryInformationThreadFn = LONG (NTAPI*) (HANDLE, ULONG, PVOID, ULONG, PULONG);
    constexpr ULONG threadQuerySetWin32StartAddress = 9;

    struct ModuleInfo
    {
        juce::uint64 base = 0, size = 0;
        juce::String name, path, kind, vendor, version;
        bool isPlugin = false, isWait = false;
    };

    void readVersionInfo (const juce::String& path, juce::String& vendor, juce::String& version)
    {
        DWORD handle = 0;
        const auto size = GetFileVersionInfoSizeW (path.toWideCharPointer(), &handle);
        if (size == 0)
            return;

        juce::HeapBlock<char> data (size);
        if (! GetFileVersionInfoW (path.toWideCharPointer(), 0, size, data.get()))
            return;

        juce::String prefix ("\\StringFileInfo\\040904b0\\");
        struct LangCodePage { WORD language, codePage; };
        LangCodePage* translation = nullptr;
        UINT length = 0;
        if (VerQueryValueW (data.get(), L"\\VarFileInfo\\Translation", (LPVOID*) &translation, &length)
            && length >= sizeof (LangCodePage))
            prefix = "\\StringFileInfo\\" + juce::String::toHexString ((int) translation->language).paddedLeft ('0', 4)
                                          + juce::String::toHexString ((int) translation->codePage).paddedLeft ('0', 4) + "\\";

        auto query = [&] (const char* key) -> juce::String
        {
            const auto fullKey = prefix + key;
            wchar_t* value = nullptr;
            UINT len = 0;
            if (VerQueryValueW (data.get(), fullKey.toWideCharPointer(), (LPVOID*) &value, &len) && len > 0 && value != nullptr)
                return juce::String (value).trim();
            return {};
        };

        vendor  = query ("CompanyName");
        version = query ("ProductVersion");
        if (version.isEmpty())
            version = query ("FileVersion");
    }
}

//==============================================================================
struct HostProfiler::Impl
{
    struct ThreadState
    {
        HANDLE handle = nullptr;
        juce::uint32 tid = 0;
        juce::uint64 lastCpu = 0, lastCycles = 0, startAddress = 0;
        bool hasLastCpu = false, seen = false;
        double cpuPercent = 0.0;
        juce::String name;
        int priority = 0;
        std::vector<juce::uint32> counts;   // this window's samples per module index (+1 slot: unknown)
        std::map<juce::uint64, double> weights;   // decaying sample counts by module base (0 = unknown)
        double smoothedCpu = 0.0;
    };

    static constexpr double decay = 0.75;   // per 1 s window: ~4 s of samples contribute

    Impl()
    {
        HMODULE kernel = GetModuleHandleW (L"kernelbase.dll");
        if (kernel == nullptr) kernel = GetModuleHandleW (L"kernel32.dll");
        getThreadDescription = (GetThreadDescriptionFn) (void*) GetProcAddress (kernel, "GetThreadDescription");
        ntQueryInformationThread = (NtQueryInformationThreadFn) (void*) GetProcAddress (GetModuleHandleW (L"ntdll.dll"),
                                                                                        "NtQueryInformationThread");
        HMODULE self = nullptr;
        GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR> (&moduleAnchor), &self);
        selfModuleBase = (juce::uint64) self;
        exeBase = (juce::uint64) GetModuleHandleW (nullptr);

        wchar_t windir[MAX_PATH] {};
        GetWindowsDirectoryW (windir, MAX_PATH);
        windowsDir = juce::String (windir).toLowerCase();

        timer = CreateWaitableTimerExW (nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        if (timer == nullptr)
            timer = CreateWaitableTimerExW (nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }

    ~Impl()
    {
        for (auto& [tid, ts] : threads)
            if (ts.handle != nullptr)
                CloseHandle (ts.handle);
        if (timer != nullptr)
            CloseHandle (timer);
    }

    int findModule (juce::uint64 address) const noexcept
    {
        const auto unknown = (int) modules.size();
        auto it = std::upper_bound (modules.begin(), modules.end(), address,
                                    [] (juce::uint64 a, const ModuleInfo& m) { return a < m.base; });
        if (it == modules.begin())
            return unknown;
        --it;
        return address < it->base + it->size ? (int) (it - modules.begin()) : unknown;
    }

    std::vector<ModuleInfo> enumerateModules()
    {
        std::vector<ModuleInfo> result;
        std::vector<HMODULE> handles (1024);
        DWORD needed = 0;
        if (! EnumProcessModulesEx (GetCurrentProcess(), handles.data(), (DWORD) (handles.size() * sizeof (HMODULE)),
                                    &needed, LIST_MODULES_ALL))
            return modules;

        if (needed > handles.size() * sizeof (HMODULE))
        {
            handles.resize (needed / sizeof (HMODULE) + 16);
            if (! EnumProcessModulesEx (GetCurrentProcess(), handles.data(), (DWORD) (handles.size() * sizeof (HMODULE)),
                                        &needed, LIST_MODULES_ALL))
                return modules;
        }

        const auto count = juce::jmin ((size_t) (needed / sizeof (HMODULE)), handles.size());
        for (size_t i = 0; i < count; ++i)
        {
            MODULEINFO mi {};
            if (! GetModuleInformation (GetCurrentProcess(), handles[i], &mi, sizeof (mi)))
                continue;

            wchar_t pathBuffer[1024] {};
            GetModuleFileNameW (handles[i], pathBuffer, 1024);

            ModuleInfo m;
            m.base = (juce::uint64) mi.lpBaseOfDll;
            m.size = (juce::uint64) mi.SizeOfImage;
            m.path = juce::String (pathBuffer);
            m.name = juce::File (m.path).getFileName();

            const auto lower = m.path.toLowerCase();
            const auto lowerName = m.name.toLowerCase();
            if (m.base == selfModuleBase)                { m.kind = "VstCpu (this plug-in)"; m.isPlugin = true; }
            else if (m.base == exeBase)                  { m.kind = "Host application"; }
            else if (lower.contains (".vst3"))           { m.kind = "VST3 plug-in"; m.isPlugin = true; }
            else if (lower.endsWith (".clap"))           { m.kind = "CLAP plug-in"; m.isPlugin = true; }
            else if (lower.contains (".aaxplugin"))      { m.kind = "AAX plug-in";  m.isPlugin = true; }
            else if (lower.startsWith (windowsDir))
            {
                m.kind = "Windows";
                m.isWait = lowerName == "ntdll.dll" || lowerName == "win32u.dll";
            }
            else if (lower.contains ("\\vst"))           { m.kind = "VST2 plug-in"; m.isPlugin = true; }
            else                                         { m.kind = "Library / driver"; }

            auto cached = versionCache.find (m.path);
            if (cached == versionCache.end())
            {
                juce::String vendor, version;
                readVersionInfo (m.path, vendor, version);
                cached = versionCache.emplace (m.path, std::make_pair (vendor, version)).first;
            }
            m.vendor  = cached->second.first;
            m.version = cached->second.second;

            result.push_back (std::move (m));
        }

        std::sort (result.begin(), result.end(), [] (const ModuleInfo& a, const ModuleInfo& b) { return a.base < b.base; });
        return result;
    }

    // Once a second: thread list + CPU, turn the window's samples into stats, then reset.
    Snapshot refresh (bool sampling)
    {
        const auto now = wallNow();
        const auto wallDelta = lastWall != 0 && now > lastWall ? (double) (now - lastWall) : 0.0;
        lastWall = now;

        for (auto& [tid, ts] : threads)
            ts.seen = false;

        const auto pid = GetCurrentProcessId();
        const HANDLE snap = CreateToolhelp32Snapshot (TH32CS_SNAPTHREAD, 0);
        if (snap != INVALID_HANDLE_VALUE)
        {
            THREADENTRY32 te {};
            te.dwSize = sizeof (te);
            for (BOOL ok = Thread32First (snap, &te); ok; ok = Thread32Next (snap, &te))
            {
                if (te.th32OwnerProcessID != pid)
                    continue;

                auto [it, isNew] = threads.try_emplace ((juce::uint32) te.th32ThreadID);
                auto& ts = it->second;
                ts.seen = true;

                if (isNew)
                {
                    ts.tid = (juce::uint32) te.th32ThreadID;
                    ts.handle = OpenThread (THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                                            FALSE, te.th32ThreadID);
                    if (ts.handle != nullptr && ntQueryInformationThread != nullptr)
                    {
                        PVOID start = nullptr;
                        if (ntQueryInformationThread (ts.handle, threadQuerySetWin32StartAddress, &start, sizeof (start), nullptr) >= 0)
                            ts.startAddress = (juce::uint64) start;
                    }
                }

                if (ts.handle == nullptr)
                    continue;

                FILETIME c, e, k, u;
                if (GetThreadTimes (ts.handle, &c, &e, &k, &u))
                {
                    const auto cpu = toU64 (k) + toU64 (u);
                    if (ts.hasLastCpu && wallDelta > 0.0 && cpu >= ts.lastCpu)
                        ts.cpuPercent = (double) (cpu - ts.lastCpu) / wallDelta * 100.0;
                    ts.lastCpu = cpu;
                    ts.hasLastCpu = true;
                }

                ts.priority = GetThreadPriority (ts.handle);

                if (getThreadDescription != nullptr)
                {
                    PWSTR description = nullptr;
                    if (SUCCEEDED (getThreadDescription (ts.handle, &description)) && description != nullptr)
                    {
                        ts.name = juce::String (description);
                        LocalFree (description);
                    }
                }
            }
            CloseHandle (snap);
        }

        hot.clear();   // holds pointers into `threads`; rebuilt below
        for (auto it = threads.begin(); it != threads.end();)
        {
            if (! it->second.seen)
            {
                if (it->second.handle != nullptr)
                    CloseHandle (it->second.handle);
                it = threads.erase (it);
            }
            else
            {
                ++it;
            }
        }

        Snapshot s;
        s.numCores = juce::jmax (1, juce::SystemStats::getNumCpus());
        s.sampling = sampling;
        s.samplesLastWindow = samplesThisWindow;
        samplesThisWindow = 0;

        FILETIME pc, pe, pk, pu;
        if (GetProcessTimes (GetCurrentProcess(), &pc, &pe, &pk, &pu))
        {
            const auto cpu = toU64 (pk) + toU64 (pu);
            if (lastProcessCpu != 0 && wallDelta > 0.0 && cpu >= lastProcessCpu)
                s.processCpuPercent = (double) (cpu - lastProcessCpu) / wallDelta * 100.0;
            lastProcessCpu = cpu;
        }

        // Attribute each thread's CPU to modules in proportion to where it was caught running.
        // Samples decay over ~4 s so the estimate rests on hundreds of samples, not a handful.
        const auto numModules = modules.size();
        std::vector<double> moduleCpu (numModules + 1, 0.0), moduleSamples (numModules + 1, 0.0);
        std::vector<int> started (numModules + 1, 0);
        double totalSamples = 0.0;

        auto indexOfBase = [&] (juce::uint64 base) -> size_t
        {
            if (base == 0)
                return numModules;
            const auto idx = (size_t) findModule (base);
            return idx < numModules && modules[idx].base == base ? idx : numModules + 1;   // +1: unloaded since
        };

        for (auto& [tid, ts] : threads)
        {
            ThreadStat t;
            t.tid = ts.tid;
            t.name = ts.tid == selfTid ? juce::String ("VstCpu profiler (this plug-in)") : ts.name;
            t.priority = ts.priority;
            t.cpuPercent = ts.cpuPercent;
            ts.smoothedCpu = ts.weights.empty() ? ts.cpuPercent : ts.smoothedCpu * 0.5 + ts.cpuPercent * 0.5;

            if (ts.startAddress != 0)
            {
                const auto idx = (size_t) findModule (ts.startAddress);
                if (idx < numModules) { t.startModule = modules[idx].name; ++started[idx]; }
                else                    t.startModule = "?";
            }

            // Fold this window's counts into the decaying per-module weights.
            for (auto& [base, w] : ts.weights)
                w *= decay;

            if (sampling && ts.counts.size() == numModules + 1)
            {
                for (size_t m = 0; m <= numModules; ++m)
                {
                    moduleSamples[m] += ts.counts[m];
                    totalSamples += ts.counts[m];
                    if (ts.counts[m] > 0)   // syscall waits were already left out while sampling
                        ts.weights[m < numModules ? modules[m].base : 0] += ts.counts[m];
                }
            }

            if (! sampling)
                ts.weights.clear();

            double countable = 0.0;
            for (auto it = ts.weights.begin(); it != ts.weights.end();)
            {
                if (it->second < 0.05) { it = ts.weights.erase (it); continue; }
                countable += it->second;
                ++it;
            }

            if (countable > 0.0)
            {
                t.sampled = true;
                juce::uint64 bestBase = 0;
                double bestWeight = -1.0;
                for (auto& [base, w] : ts.weights)
                {
                    const auto idx = indexOfBase (base);
                    if (idx <= numModules)
                        moduleCpu[idx] += ts.smoothedCpu * w / countable;
                    if (w > bestWeight) { bestWeight = w; bestBase = base; }
                }
                const auto bestIdx = indexOfBase (bestBase);
                t.topModule = bestIdx < numModules ? modules[bestIdx].name : juce::String ("(unknown / JIT code)");
                t.topShare  = 100.0 * bestWeight / countable;
            }

            s.threads.push_back (std::move (t));
        }

        for (size_t m = 0; m <= numModules; ++m)
        {
            const bool unknown = m == numModules;
            if (unknown && moduleCpu[m] <= 0.0 && moduleSamples[m] <= 0.0)
                continue;

            const auto value = sampling ? moduleCpu[m] : 0.0;

            ModuleStat ms;
            if (unknown)
            {
                ms.name = "(unknown / JIT code)";
                ms.kind = "Unmapped code";
            }
            else
            {
                const auto& info = modules[m];
                ms.name = info.name; ms.path = info.path; ms.kind = info.kind;
                ms.vendor = info.vendor; ms.version = info.version;
                ms.base = info.base; ms.size = info.size;
                ms.isPlugin = info.isPlugin; ms.isWait = info.isWait;
            }
            ms.cpuPercent = value;
            ms.sampleShare = totalSamples > 0.0 ? 100.0 * moduleSamples[m] / totalSamples : 0.0;
            ms.threadsStarted = started[m];
            s.modules.push_back (std::move (ms));
        }

        // New window: fresh module map, zeroed counters, new set of busy threads to sample.
        modules = enumerateModules();
        for (auto& [tid, ts] : threads)
            ts.counts.assign (modules.size() + 1, 0);

        for (auto& [tid, ts] : threads)
            if (ts.handle != nullptr && ts.tid != selfTid && ts.cpuPercent >= 0.3)
                hot.push_back (&ts);

        std::sort (hot.begin(), hot.end(), [] (auto* a, auto* b) { return a->cpuPercent > b->cpuPercent; });
        if (hot.size() > 32)
            hot.resize (32);

        return s;
    }

    // Runs ~500 times a second while sampling. Between Suspend and Resume only GetThreadContext is
    // called: no allocation and no locks, so a suspended thread can't deadlock us.
    void sampleOnce() noexcept
    {
        for (auto* ts : hot)
        {
            ULONG64 cycles = 0;
            if (! QueryThreadCycleTime (ts->handle, &cycles) || cycles == ts->lastCycles)
                continue;   // hasn't run since the last sample: it's waiting, nothing to learn
            ts->lastCycles = cycles;

            if (SuspendThread (ts->handle) == (DWORD) -1)
                continue;

            CONTEXT context {};
            context.ContextFlags = CONTEXT_CONTROL;
            const BOOL ok = GetThreadContext (ts->handle, &context);
            ResumeThread (ts->handle);

            if (! ok)
                continue;

           #if defined (_M_ARM64)
            const auto ip = (juce::uint64) context.Pc;
           #else
            const auto ip = (juce::uint64) context.Rip;
           #endif

            const auto idx = (size_t) findModule (ip);

            // A thread blocked in the kernel (waiting for audio, an event, sleep...) sits just after
            // a `syscall` instruction (0F 05) in ntdll / win32u. Those samples are not CPU work.
            // Any other ntdll code (heap, clocks, ...) is real work and is attributed normally.
            if (idx < modules.size() && modules[idx].isWait && ip >= modules[idx].base + 2)
            {
                unsigned char before[2];
                std::memcpy (before, reinterpret_cast<const void*> (ip - 2), 2);   // own mapped code page
                if (before[0] == 0x0f && before[1] == 0x05)
                {
                    ++samplesThisWindow;
                    continue;
                }
            }

            if (idx < ts->counts.size())
                ++ts->counts[idx];
            ++samplesThisWindow;
        }
    }

    void waitTick (double seconds) noexcept
    {
        if (timer != nullptr)
        {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG) (seconds * 1.0e7);
            if (SetWaitableTimer (timer, &due, 0, nullptr, nullptr, FALSE))
            {
                WaitForSingleObject (timer, 100);
                return;
            }
        }
        Sleep (1);
    }

    GetThreadDescriptionFn getThreadDescription = nullptr;
    NtQueryInformationThreadFn ntQueryInformationThread = nullptr;
    juce::uint64 selfModuleBase = 0, exeBase = 0;
    juce::String windowsDir;
    HANDLE timer = nullptr;
    DWORD selfTid = 0;

    std::vector<ModuleInfo> modules;   // sorted by base address
    std::map<juce::String, std::pair<juce::String, juce::String>> versionCache;
    std::map<juce::uint32, ThreadState> threads;
    std::vector<ThreadState*> hot;
    juce::Random jitter;
    juce::uint64 lastWall = 0, lastProcessCpu = 0, samplesThisWindow = 0;
};

//==============================================================================
HostProfiler::HostProfiler()
    : Thread ("VstCpu host profiler"), impl (std::make_unique<Impl>())
{
    startThread (juce::Thread::Priority::high);   // must preempt the threads it samples
}

HostProfiler::~HostProfiler()
{
    stopThread (3000);
}

void HostProfiler::run()
{
    impl->selfTid = GetCurrentThreadId();
    int generation = 0;
    double nextRefresh = 0.0;

    while (! threadShouldExit())
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (now >= nextRefresh)
        {
            auto s = impl->refresh (samplingEnabled);
            s.generation = ++generation;
            {
                const juce::ScopedLock sl (lock);
                current = std::move (s);
            }
            nextRefresh = now + 1000.0;
        }

        if (samplingEnabled)
        {
            impl->sampleOnce();
            // Random interval (0.5x..1.5x the mean) so sampling never phase-locks with the
            // audio buffer period, which would always catch the same part of the chain.
            impl->waitTick ((0.5 + impl->jitter.nextDouble()) / sampleRateHz);
        }
        else
        {
            wait (100);
        }
    }
}

#else   // not Windows

struct HostProfiler::Impl {};

HostProfiler::HostProfiler() : Thread ("VstCpu host profiler") { startThread(); }
HostProfiler::~HostProfiler() { stopThread (3000); }

void HostProfiler::run()
{
    {
        const juce::ScopedLock sl (lock);
        current.supported = false;
        current.generation = 1;
    }
    while (! threadShouldExit())
        wait (500);
}

#endif

HostProfiler::Snapshot HostProfiler::getSnapshot() const
{
    const juce::ScopedLock sl (lock);
    return current;
}

int HostProfiler::getGeneration() const
{
    const juce::ScopedLock sl (lock);
    return current.generation;
}
