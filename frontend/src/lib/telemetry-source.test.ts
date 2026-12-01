import { afterEach, beforeEach, describe, expect, it, vi } from "vitest"

import {
  MockTelemetrySource,
  WebSocketTelemetrySource,
} from "./telemetry-source"
import type { TelemetryRejectionCounts } from "@/types/telemetry"

type FakeEvent = { data?: unknown }

class FakeWebSocket {
  static instances: FakeWebSocket[] = []

  readonly url: string
  private readonly listeners = new Map<
    string,
    Set<(event: FakeEvent) => void>
  >()

  constructor(url: string) {
    this.url = url
    FakeWebSocket.instances.push(this)
  }

  addEventListener(
    type: string,
    listener: (event: FakeEvent) => void
  ) {
    const listeners = this.listeners.get(type) ?? new Set()
    listeners.add(listener)
    this.listeners.set(type, listeners)
  }

  close() {
    this.emit("close")
  }

  open() {
    this.emit("open")
  }

  message(data: unknown) {
    this.emit("message", { data })
  }

  error() {
    this.emit("error")
  }

  emit(type: string, event: FakeEvent = {}) {
    this.listeners.get(type)?.forEach((listener) => listener(event))
  }
}

const validFrame = {
  v: 1,
  timestamp: 1,
  speedKmh: 42,
  rpm: 2200,
  coolantTempC: 88,
  throttlePct: 30,
  engineLoadPct: 45,
}

describe("MockTelemetrySource", () => {
  beforeEach(() => {
    vi.useFakeTimers()
  })

  afterEach(() => {
    vi.useRealTimers()
  })

  it("keeps timestamps increasing across scenario switches", () => {
    const timestamps: number[] = []
    const source = new MockTelemetrySource()
    const unsubscribe = source.subscribe((frame) => {
      timestamps.push(frame.timestamp)
    })

    vi.advanceTimersByTime(300)
    source.setMode("mountain")
    vi.advanceTimersByTime(300)
    source.setMode("normal")
    vi.advanceTimersByTime(300)
    unsubscribe()

    expect(timestamps.length).toBe(10)
    timestamps.slice(1).forEach((timestamp, index) => {
      expect(timestamp).toBeGreaterThan(timestamps[index])
    })
  })
})

describe("WebSocketTelemetrySource", () => {
  beforeEach(() => {
    FakeWebSocket.instances = []
    vi.stubGlobal("WebSocket", FakeWebSocket)
    vi.useFakeTimers()
  })

  afterEach(() => {
    vi.unstubAllGlobals()
    vi.useRealTimers()
  })

  it("delivers valid frames and ignores unknown fields", () => {
    const frames: unknown[] = []
    const source = new WebSocketTelemetrySource("ws://test")
    source.subscribe((frame) => frames.push(frame))
    const socket = FakeWebSocket.instances[0]
    socket.open()
    socket.message(JSON.stringify({ ...validFrame, futureField: "ignored" }))

    expect(frames).toEqual([
      {
        timestamp: 1,
        speedKmh: 42,
        rpm: 2200,
        coolantTempC: 88,
        throttlePct: 30,
        engineLoadPct: 45,
      },
    ])
    source.stop()
  })

  it("counts invalid payloads by rejection reason", () => {
    let counts: TelemetryRejectionCounts | undefined
    const source = new WebSocketTelemetrySource("ws://test")
    source.subscribeRejections?.((nextCounts) => {
      counts = nextCounts
    })
    source.subscribe(() => {})
    const socket = FakeWebSocket.instances[0]
    socket.open()
    socket.message("{not-json")
    socket.message(JSON.stringify({ ...validFrame, v: 2 }))
    socket.message(
      '{"v":1,"timestamp":1,"speedKmh":42,"rpm":1e999,"coolantTempC":88,"throttlePct":30,"engineLoadPct":45}'
    )
    socket.message(JSON.stringify({ ...validFrame, speedKmh: 181 }))
    socket.message(JSON.stringify(validFrame))
    socket.message(JSON.stringify(validFrame))
    socket.message(new ArrayBuffer(1))

    expect(counts).toMatchObject({
      "invalid-json": 1,
      "protocol-version": 1,
      "non-finite": 1,
      "out-of-range": 1,
      "timestamp-order": 1,
      "unsupported-message": 1,
    })
    source.stop()
  })

  it("ignores events from stale sockets", () => {
    const frames: number[] = []
    const statuses: string[] = []
    const source = new WebSocketTelemetrySource("ws://test", {
      reconnectDelayMs: 10,
      reconnectJitterRatio: 0,
    })
    source.subscribeStatus((status) => statuses.push(status))
    source.subscribe((frame) => frames.push(frame.timestamp))

    const firstSocket = FakeWebSocket.instances[0]
    firstSocket.open()
    firstSocket.close()
    vi.advanceTimersByTime(10)
    const secondSocket = FakeWebSocket.instances[1]
    secondSocket.open()

    firstSocket.open()
    firstSocket.message(JSON.stringify(validFrame))
    firstSocket.error()
    firstSocket.close()

    expect(frames).toEqual([])
    expect(statuses).toEqual([
      "reconnecting",
      "connected",
      "reconnecting",
      "reconnecting",
      "connected",
    ])
    source.stop()
  })

  it("uses jittered exponential backoff with a cap", () => {
    const source = new WebSocketTelemetrySource("ws://test", {
      reconnectDelayMs: 100,
      maxReconnectDelayMs: 250,
      reconnectJitterRatio: 0.2,
      random: () => 1,
    })
    source.subscribe(() => {})

    FakeWebSocket.instances[0].close()
    vi.advanceTimersByTime(119)
    expect(FakeWebSocket.instances).toHaveLength(1)
    vi.advanceTimersByTime(1)
    expect(FakeWebSocket.instances).toHaveLength(2)

    FakeWebSocket.instances[1].close()
    vi.advanceTimersByTime(239)
    expect(FakeWebSocket.instances).toHaveLength(2)
    vi.advanceTimersByTime(1)
    expect(FakeWebSocket.instances).toHaveLength(3)

    FakeWebSocket.instances[2].close()
    vi.advanceTimersByTime(249)
    expect(FakeWebSocket.instances).toHaveLength(3)
    vi.advanceTimersByTime(1)
    expect(FakeWebSocket.instances).toHaveLength(4)
    source.stop()
  })

  it("resets backoff after a successful open", () => {
    const source = new WebSocketTelemetrySource("ws://test", {
      reconnectDelayMs: 100,
      maxReconnectDelayMs: 500,
      reconnectJitterRatio: 0,
    })
    source.subscribe(() => {})

    FakeWebSocket.instances[0].close()
    vi.advanceTimersByTime(100)
    const secondSocket = FakeWebSocket.instances[1]
    secondSocket.open()
    secondSocket.close()

    vi.advanceTimersByTime(99)
    expect(FakeWebSocket.instances).toHaveLength(2)
    vi.advanceTimersByTime(1)
    expect(FakeWebSocket.instances).toHaveLength(3)
    source.stop()
  })

  it("resets timestamp ordering for a new socket generation", () => {
    const frames: number[] = []
    const source = new WebSocketTelemetrySource("ws://test", {
      reconnectDelayMs: 10,
      reconnectJitterRatio: 0,
    })
    source.subscribe((frame) => frames.push(frame.timestamp))

    const firstSocket = FakeWebSocket.instances[0]
    firstSocket.open()
    firstSocket.message(JSON.stringify(validFrame))
    firstSocket.close()
    vi.advanceTimersByTime(10)

    const secondSocket = FakeWebSocket.instances[1]
    secondSocket.open()
    secondSocket.message(
      JSON.stringify({ ...validFrame, timestamp: 0.1 })
    )

    expect(frames).toEqual([1, 0.1])
    source.stop()
  })

  it("cancels a pending reconnect on stop", () => {
    const source = new WebSocketTelemetrySource("ws://test", {
      reconnectDelayMs: 100,
    })
    source.subscribe(() => {})
    FakeWebSocket.instances[0].close()
    source.stop()

    vi.advanceTimersByTime(1000)
    expect(FakeWebSocket.instances).toHaveLength(1)
  })
})
