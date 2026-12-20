# VstCpu

A VST3 plug-in (JUCE 8) for seeing what your DAW is running and what it costs in CPU.

## Tabs

- **Running in DAW** – every plug-in loaded in the DAW's process (VST3 / VST2 / CLAP) with vendor,
  version, status (processing / idle) and estimated CPU, without loading anything. A sampling
  profiler briefly pauses busy DAW threads (~500 Hz, only while the tab is open) to see which
  plug-in is running. *Advanced* adds all modules and every DAW thread.
- **Rack** – load plug-ins as layers in a serial chain for exact per-instance measurement: DSP load
  per layer (% of buffer time), peak, worst block, overload count, history graph, bypass / solo /
  reorder, and a details panel (I/O layout, latency, parameters...). Saved with the DAW project.
- **System processes** – every process on the machine with CPU, memory and threads.

Windows only for the DAW and process views. Plug-ins running in a separate (sandboxed / bridged)
process are not visible from inside the DAW's process. Instances of the same plug-in are combined.

## Build

Requires CMake 3.22+ and Visual Studio 2022 (Build Tools are enough). JUCE 8.0.18 is taken from
`-DJUCE_DIR=...`, or downloaded automatically.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target VstCpu_VST3 VstCpu_Standalone
```

The plug-in is at `build/VstCpu_artefacts/Release/VST3/VstCpu.vst3`; copy it to
`C:\Program Files\Common Files\VST3\`.

## Test

```
cmake --build build --config Release --target RackTest
build\RackTest_artefacts\Release\RackTest.exe "C:\Program Files\Common Files\VST3\Some.vst3"
```

Loads the given plug-ins into the rack, runs audio through them, and checks the meters,
bypass / solo, reordering and state save / restore.

## License

GNU Affero General Public License v3.0 – see [LICENSE](LICENSE). VstCpu is built with
[JUCE](https://juce.com), which is used here under its AGPLv3 option.
