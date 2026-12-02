# Tacoma Telemetry

A C++17 backend produces vehicle telemetry, and a React dashboard displays telemetry
in the browser. The simulator and queue are implemented. The backend is not yet
connected to the dashboard.

## What runs today

The backend runs this chain:

```
[ Simulator ] -> [ TelemetryQueue ] -> [ WebSocket server ]
                                      -> localhost dashboard clients
```

The frontend runs independently on mock data:

```
[ MockTelemetrySource or WebSocketTelemetrySource ] -> [ React dashboard ]
```

The simulator uses the `ITelemetrySource` interface and sends frames to the bounded
queue. A queue consumer broadcasts each frame over a localhost WebSocket server
and keeps a terminal diagnostic line for local comparison. The dashboard selects
the source with `VITE_TELEMETRY_SOURCE=ws|mock`; mock is the default.

## Planned architecture

The backend-to-frontend chain is:

```
[ Simulator or real OBD-II ] -> [ TelemetryQueue ] -> [ WebSocket server ] -> [ React dashboard ]
```

The WebSocket server and JSON transport are implemented. The real OBD-II source
is still planned; the diagrams here are status sketches rather than a complete
deployment diagram.

## Folder layout

```
tacoma-telemetry/
├── backend/                 C++17 backend (CMake)
│   ├── include/tacoma/
│   │   ├── core/            Telemetry frame, source, and queue headers
│   │   └── sim/             Simulator headers
│   ├── src/
│   │   ├── app/             Terminal application
│   │   ├── core/            Queue implementation
│   │   ├── sim/             Simulator implementation
│   │   └── transport/       JSON serializer and WebSocket server
│   └── tests/               GoogleTest tests
├── frontend/                React + TypeScript (Vite)
│   ├── public/              Static public assets
│   └── src/
│       ├── assets/           Frontend assets
│       ├── components/       Dashboard and UI components
│       ├── hooks/            React telemetry hook
│       ├── lib/              Telemetry sources and history utilities
│       └── types/            Telemetry types
├── .github/workflows/       CI configuration
└── .cursor/rules/           Project rules
```

Directories for recordings, documentation, and scripts are not listed because they
do not contain implemented project files.

## Phases

1. **Done — Simulator + core pipeline.** The simulator, bounded queue, terminal
   consumer, tests, and local ThreadSanitizer option are implemented.
2. **Done — WebSocket + React dashboard.** The backend transport, bounded
   per-client delivery, reconnecting source, and mock fallback are implemented.
3. **Planned — Logging + replay.** No recorder, recordings, or replay source exists.
4. **Partial — Tests + CI + polish.** Backend and frontend tests, basic CI, and UI
   polish exist. Clang-tidy and the architecture diagram are planned.
5. **Planned — Real OBD-II.** No ELM327 or other OBD-II source is implemented.
6. **Partial — Stretch.** The frontend has a mountain mock scenario and hot coolant
   alert. GPS route and Kalman filtering are not implemented.

## Build and test

Backend:

```bash
cmake -S backend -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Run the backend application on its default localhost endpoint:

```bash
./build/tacoma_app
```

The simulator defaults to the normal drive scenario, cold-starts at 20 C, and
publishes about 10 frames per wall-clock second. Each frame advances simulated
time by `0.1 * --time-scale` seconds; changing the time scale changes model
progress, not the output rate. Protocol timestamps remain monotonic and
wall-clock-based, so the dashboard's 60-second history remains 60 real seconds
even at an accelerated time scale. Use `--help` to print the complete usage text:

```text
Usage: tacoma_app [options]
  --scenario normal|mountain
  --time-scale N
  --start-warm
  --help
```

The normal scenario settles into a light highway cruise and uses the existing
thermostat behavior. The mountain scenario sustains a loaded 80–90 km/h climb,
holds a lower-gear/high-RPM response, and approaches approximately 105 C when
started warm:

```bash
./build/tacoma_app --scenario mountain --start-warm --time-scale 10
```

The coolant model is intentionally simplified: it approaches a
load-dependent target over simulated time. It is not a full heat-balance model.

ThreadSanitizer build:

```bash
cmake -S backend -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DTACOMA_TSAN=ON
cmake --build build-tsan --parallel
ctest --test-dir build-tsan --output-on-failure
```

Frontend:

```bash
cd frontend
npm install
npm test
npm run lint
npm run build
```

To use the real simulator from the dashboard:

```bash
cd frontend
VITE_TELEMETRY_SOURCE=ws \
VITE_TELEMETRY_WS_URL=ws://127.0.0.1:8080 \
npm run dev
```

## Design rules

- Use RAII and smart pointers; do not use raw `new` or `delete`.
- Protect data shared between threads with a mutex or atomic, and explain why.
- Keep vehicle data in OBD-native units: km/h, C, rpm, and percent.
- Keep data sources behind `ITelemetrySource`.

## Known risks

IXWebSocket is a practical pinned dependency for this local demo, but it has
limited maintenance compared with more actively maintained alternatives. For a
long-lived production transport, evaluate Boost.Beast or uWebSockets and add
the required TLS and authentication boundary.
