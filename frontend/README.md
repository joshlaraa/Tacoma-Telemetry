# Tacoma Telemetry frontend

The frontend is a React and TypeScript dashboard for vehicle telemetry. It currently
runs on mock data; the C++ backend is not connected to it.

## Run

```bash
npm install
npm run dev
```

Open the local URL printed by Vite.

## Mock mode

`frontend/src/hooks/useTelemetry.ts` currently selects
`createTelemetrySource({ kind: "mock" })`. The mock source emits deterministic
telemetry in simulated time. Use the dashboard settings menu to switch between the
Normal drive and Mountain climb scenarios.

## Switch the data source

The source is selected in `src/hooks/useTelemetry.ts`. When a WebSocket server is
available, replace the mock configuration with the WebSocket configuration and use
the server's URL:

```ts
() =>
  createTelemetrySource({
    kind: "websocket",
    url: "ws://localhost:<port>",
  })
```

The WebSocket source exists in the frontend, but the backend WebSocket server does
not exist yet.

## Tests and checks

```bash
npm test
npm run lint
npm run build
```
