# Tacoma Telemetry

A C++17 backend produces vehicle telemetry, and a React dashboard displays telemetry
in the browser. The simulator and queue are implemented. The backend is not yet
connected to the dashboard.

## What runs today

The backend runs this chain:

```
[ Simulator ] -> [ TelemetryQueue ] -> [ Terminal consumer ]
                                      prints telemetry frames
```

The frontend runs independently on mock data:

```
[ MockTelemetrySource ] -> [ React dashboard ]
```

The simulator uses the `ITelemetrySource` interface and sends frames to the bounded
queue. The terminal consumer prints speed, RPM, coolant temperature, throttle, and
engine load. The dashboard's `useTelemetry` hook currently selects the mock source.

## Planned architecture

The planned backend-to-frontend chain is:

```
[ Simulator or real OBD-II ] -> [ TelemetryQueue ] -> [ WebSocket server ] -> [ React dashboard ]
```

The WebSocket server, JSON transport, and real OBD-II source are not built yet.
The dedicated architecture diagram is also planned; the diagrams here are status
sketches of the current and planned chains.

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
│   │   └── sim/             Simulator implementation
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
2. **Partial — WebSocket + React dashboard.** The React dashboard and mock source
   exist. The WebSocket server and backend-to-dashboard connection are planned.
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

## Design rules

- Use RAII and smart pointers; do not use raw `new` or `delete`.
- Protect data shared between threads with a mutex or atomic, and explain why.
- Keep vehicle data in OBD-native units: km/h, C, rpm, and percent.
- Keep data sources behind `ITelemetrySource`.
