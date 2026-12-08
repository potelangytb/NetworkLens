# NetworkLens

**Real-time network profiler for multiplayer games.** A single C++17 header, no dependencies, no allocation during gameplay.

Record how many bytes each game object sends and receives, spot the one that floods the network, and replay any past frame in a standalone viewer.

![NetworkLens Viewer](docs/viewer.png.png)

## Features

- **Single-header library** (`networklens.hpp`): drop it in your project, nothing to link.
- **Zero allocation at runtime**: all memory is reserved once at `NL_Init()`. Fixed-size ring buffers.
- **Per-entity accounting**: bytes and message counts, sent and received, grouped by category (`Vehicle_01` is in category `Vehicle`).
- **Anomaly detection**: bandwidth spikes, entities sending too often, high client latency, high packet loss.
- **Frame replay**: pause, then inspect the exact traffic of any frame still in the history.
- **Standalone viewer**: one HTML page, bundled in the header. English and French. Works offline.
- **Thread-safe recording**: short spin lock (CPU pause, then yield).
- **Zero cost when disabled**: `-DNETWORKLENS_ENABLE=0` turns every `NL_*` macro into a no-op.

## Quick start

Copy `networklens.hpp` into your project.

In **one** `.cpp` file, define the implementation before the include:

```cpp
#define NETWORKLENS_IMPLEMENTATION
#include "networklens.hpp"
```

Everywhere else, include it normally:

```cpp
#include "networklens.hpp"

NL_Init();                                  // 1. at startup

NL_RecordSent("Vehicle_01", numBytes);     // 2. each time you serialize an object
NL_RecordReceived("Player_03", numBytes);   //    ... or deserialize one
NL_FrameMark();                             // 3. once per frame

NL_Shutdown();                              // 4. at exit
```

Optional client metrics (raise latency and packet-loss alerts):

```cpp
NL_UpdatePeer(clientId, pingMs, jitterMs, lossPercent);
NL_RemovePeer(clientId);
```

### Save a session and open the viewer

```cpp
nl::WriteViewerHtmlFile("networklens_viewer.html");   // once: writes the viewer
nl::GetSession()->Pause();                            // optional: avoids holding the lock during export
nl::GetSession()->ExportBinaryFile("session.nls");    // each capture
```

Open `networklens_viewer.html` in any browser and drop `session.nls` on it. The file is read locally, nothing is uploaded. You can try it right now with [`docs/example_session.nls`](docs/example_session.nls).

A JSON export is also available (`ExportJsonFile`) for your own tooling.

## Build and run the demo

The demo simulates 600 frames of a game where `Vehicle_01` spams the network, prints an ASCII report, then exports and re-imports a session.

```sh
g++ -std=c++17 -DNETWORKLENS_IMPLEMENTATION -DNETWORKLENS_DEMO -x c++ networklens.hpp -o demo -pthread
./demo
```

It writes `networklens_demo.nls`, `networklens_demo.json` and `networklens_viewer.html` in the current directory.

MSVC:

```bat
cl /std:c++17 /EHsc /utf-8 /DNETWORKLENS_IMPLEMENTATION /DNETWORKLENS_DEMO /Tp networklens.hpp /Fe:demo.exe
```

## Configuration

Compile-time options:

| Macro | Effect |
| --- | --- |
| `NETWORKLENS_IMPLEMENTATION` | Emits the implementation. Define in exactly one `.cpp`. |
| `NETWORKLENS_ENABLE=0` | Disables the library. Macros become no-ops, direct `nl::` calls resolve to empty stubs. |
| `NETWORKLENS_NO_FILE_IO` | Removes everything using `<cstdio>`. Export through the `WriteFn` / `ReadFn` callbacks instead (useful on consoles). |
| `NETWORKLENS_DEMO` | Builds the demo `main()` (needs `NETWORKLENS_IMPLEMENTATION`). |

Runtime options, passed to `NL_Init(config)`:

```cpp
nl::Config cfg;
cfg.maxEvents = 65536;                 // event ring buffer
cfg.maxFrames = 2048;                  // frame history (about 34 s at 60 fps)
cfg.maxEntities = 1024;
cfg.anomaly.maxSendsPerSecond = 120;   // per entity
cfg.anomaly.spikeFactor = 3.0f;        // x moving average
cfg.anomaly.maxPingMs = 250.0f;
cfg.anomaly.maxLossPercent = 10.0f;
cfg.onAlert = &MyAlertHandler;         // optional; keep it very short
NL_Init(cfg);
```

## Notes

- **Threading**: recording functions can be called from several threads. `Init()` and `Shutdown()` must not run concurrently with other calls. `onAlert` runs with the internal lock held: do not call NetworkLens from it.
- **Export holds the lock** while writing. Call `Pause()` first so the game does not stall.
- **Entity limit**: when `maxEntities` is reached, extra entities are counted under `<overflow>`.
- **Session format**: binary `NLS1`, little-endian, with a format version in the header. The viewer refuses files from a newer format instead of misreading them.
- **Known limitation (v0.1)**: entities cannot be removed individually. If a future `RemoveEntity()` is added, the open-addressing table will need tombstones.

## License

[MIT](LICENSE). Free to use in commercial games.
