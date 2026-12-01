# Telemetry WebSocket Protocol

The dashboard connects to the local telemetry server over an unencrypted
WebSocket. The default endpoint is `ws://127.0.0.1:8080`.

## Frame messages

Each telemetry sample is one UTF-8 JSON text message with protocol version 1:

```json
{
  "v": 1,
  "timestamp": 12.3,
  "speedKmh": 42.5,
  "rpm": 2150.0,
  "coolantTempC": 88.2,
  "throttlePct": 31.0,
  "engineLoadPct": 47.5
}
```

The seven defined fields are:

- `v`: integer protocol version, currently `1`.
- `timestamp`: finite seconds since the backend server started. Timestamps
  strictly increase within a connection.
- `speedKmh`: vehicle speed in kilometres per hour.
- `rpm`: engine speed in revolutions per minute.
- `coolantTempC`: coolant temperature in degrees Celsius.
- `throttlePct`: throttle position from 0 to 100 percent.
- `engineLoadPct`: calculated engine load from 0 to 100 percent.

All measurements remain in OBD-native units. The UI performs display-unit
conversion only after accepting a frame. The backend never emits NaN or
infinity.

Clients must ignore unknown fields so compatible servers can add fields later.
They should reject missing fields, unsupported `v` values, non-finite values,
out-of-range values, malformed JSON, and timestamps that are not strictly
increasing for the current connection.

## Reconnect semantics

The backend's timestamp origin resets when the backend process restarts. A
frontend WebSocket source therefore resets its timestamp-order validator when
it creates a new socket generation. This permits a restarted backend to emit
small server-relative timestamps without causing the dashboard to reject every
new frame. Events from an older socket generation are ignored.

## Local-server security limits

The server binds to `127.0.0.1` by default and accepts the Origin
`http://localhost:5173` by default. The allow-list and limits are configurable
for tests or local deployments. The default maximum is eight concurrent
clients, and inbound WebSocket messages are capped at 4096 bytes and ignored
by the application.

This transport has no TLS and no authentication. It is intended for localhost
development and must not be exposed to an untrusted network without adding an
authenticated, encrypted transport boundary.
