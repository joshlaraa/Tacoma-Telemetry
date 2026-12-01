import type {
  TelemetryRejectionCounts,
  TelemetryRejectionReason,
  TelemetryFrame,
  TelemetryListener,
  TelemetrySource,
  TelemetrySourceStatus,
} from "@/types/telemetry"
import {
  createTelemetryRejectionCounts,
  TELEMETRY_RANGES,
} from "@/types/telemetry"

/** Scenario presets supported by the deterministic mock source. */
export type MockTelemetryMode = "normal" | "mountain"

const FRAME_PERIOD_MS = 100
const NORMAL_COOLANT_TIME_CONSTANT_SECONDS = 180
const MOUNTAIN_COOLANT_TIME_CONSTANT_SECONDS = 32
const MAX_SPEED_KMH = 160
const RPM_PER_KMH_BY_GEAR = [145, 95, 65, 48, 38]
const UPSHIFT_SPEED_KMH = [20, 38, 62, 90]
const DOWNSHIFT_SPEED_KMH = [14, 29, 50, 76]

function clamp(value: number, min: number, max: number) {
  return Math.min(max, Math.max(min, value))
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null
}

/**
 * Emits deterministic Tacoma telemetry in simulated time.
 *
 * The simulated timestamp is continuous across scenario changes so consumers
 * can rely on the source stream's monotonic-time contract.
 */
export class MockTelemetrySource implements TelemetrySource {
  readonly kind = "mock" as const

  private listener: TelemetryListener | null = null
  private timer: number | null = null
  private mode: MockTelemetryMode
  private simulatedTimeSeconds = 0
  private speedKmh = 0
  private coolantTempC: number
  private gear = 1

  constructor(mode: MockTelemetryMode = "normal") {
    this.mode = mode
    this.coolantTempC = mode === "mountain" ? 88 : 20
  }

  subscribe(listener: TelemetryListener) {
    this.listener = listener
    this.emitFrame()

    if (this.timer === null) {
      this.timer = window.setInterval(() => this.emitFrame(), FRAME_PERIOD_MS)
    }

    return () => {
      if (this.listener === listener) {
        this.stop()
      }
    }
  }

  stop() {
    if (this.timer !== null) {
      window.clearInterval(this.timer)
      this.timer = null
    }
    this.listener = null
  }

  setMode(mode: MockTelemetryMode) {
    if (mode === this.mode) {
      return
    }

    this.mode = mode
    this.speedKmh = 0
    this.gear = 1
    this.coolantTempC = mode === "mountain" ? 88 : 20
  }

  getMode() {
    return this.mode
  }

  private emitFrame() {
    const frame = this.simulateStep(0.1)
    this.listener?.(frame)
  }

  private simulateStep(seconds: number): TelemetryFrame {
    const elapsed = this.simulatedTimeSeconds
    const targetSpeedKmh =
      this.mode === "mountain"
        ? 42 + 4 * Math.sin(elapsed * 0.12)
        : elapsed < 8
          ? 55
          : 78 + 8 * Math.sin((elapsed - 8) * 0.18)
    const speedError = targetSpeedKmh - this.speedKmh
    const throttlePct =
      this.mode === "mountain"
        ? clamp(28 + speedError * 0.5, 20, 62)
        : clamp(14 + speedError * 0.55, 10, 55)
    const accelerationKmhPerSecond = clamp(
      (targetSpeedKmh - this.speedKmh) * 0.45 + (throttlePct - 12) * 0.04,
      -4,
      5
    )

    this.speedKmh = clamp(
      this.speedKmh + accelerationKmhPerSecond * seconds,
      0,
      MAX_SPEED_KMH
    )

    while (
      this.gear < RPM_PER_KMH_BY_GEAR.length &&
      this.speedKmh > UPSHIFT_SPEED_KMH[this.gear - 1]
    ) {
      this.gear += 1
    }
    while (
      this.gear > 1 &&
      this.speedKmh < DOWNSHIFT_SPEED_KMH[this.gear - 2]
    ) {
      this.gear -= 1
    }

    const signal = elapsed * 7
    const rpm = clamp(
      700 +
        this.speedKmh *
          RPM_PER_KMH_BY_GEAR[this.gear - 1] *
          (0.78 + throttlePct / 220) +
        Math.sin(signal) * 18,
      665,
      5800
    )

    const coolantTargetC = this.mode === "mountain" ? 105 : 90
    const timeConstant =
      this.mode === "mountain"
        ? MOUNTAIN_COOLANT_TIME_CONSTANT_SECONDS
        : NORMAL_COOLANT_TIME_CONSTANT_SECONDS
    const warmupFraction = 1 - Math.exp(-seconds / timeConstant)
    this.coolantTempC += (coolantTargetC - this.coolantTempC) * warmupFraction

    const engineLoadPct = clamp(
      12 +
        throttlePct * 0.72 +
        (this.speedKmh > 1 ? 8 : 0) +
        Math.cos(elapsed * 5) * 2,
      0,
      100
    )

    this.simulatedTimeSeconds += seconds

    return {
      timestamp: this.simulatedTimeSeconds,
      rpm,
      speedKmh: clamp(
        this.speedKmh + Math.cos(signal) * 0.15,
        0,
        MAX_SPEED_KMH
      ),
      coolantTempC: clamp(
        this.coolantTempC + Math.sin(elapsed * 5) * 0.2,
        0,
        110
      ),
      throttlePct,
      engineLoadPct,
    }
  }
}

/** Options for the deferred WebSocket telemetry source. */
export type WebSocketTelemetryOptions = {
  reconnectDelayMs?: number
  maxReconnectDelayMs?: number
  reconnectJitterRatio?: number
  random?: () => number
}

type ValidationResult =
  | { frame: TelemetryFrame }
  | { reason: TelemetryRejectionReason }

const MAX_PERCENT = 100

function validateTelemetryFrame(
  value: unknown,
  lastTimestamp: number | null
): ValidationResult {
  if (!isRecord(value)) {
    return { reason: "invalid-shape" }
  }
  if (value.v !== 1) {
    return { reason: "protocol-version" }
  }

  const fields = [
    "timestamp",
    "speedKmh",
    "rpm",
    "coolantTempC",
    "throttlePct",
    "engineLoadPct",
  ] as const
  if (fields.some((field) => typeof value[field] !== "number")) {
    return { reason: "invalid-shape" }
  }

  const frame = {
    timestamp: value.timestamp as number,
    speedKmh: value.speedKmh as number,
    rpm: value.rpm as number,
    coolantTempC: value.coolantTempC as number,
    throttlePct: value.throttlePct as number,
    engineLoadPct: value.engineLoadPct as number,
  } satisfies TelemetryFrame

  if (
    fields.some((field) => !Number.isFinite(frame[field])) ||
    !Number.isFinite(frame.timestamp)
  ) {
    return { reason: "non-finite" }
  }
  if (
    frame.timestamp < 0 ||
    frame.speedKmh < TELEMETRY_RANGES.speedKmh.min ||
    frame.speedKmh > TELEMETRY_RANGES.speedKmh.max ||
    frame.rpm < TELEMETRY_RANGES.rpm.min ||
    frame.rpm > TELEMETRY_RANGES.rpm.max ||
    frame.coolantTempC < TELEMETRY_RANGES.coolantTempC.min ||
    frame.coolantTempC > TELEMETRY_RANGES.coolantTempC.max ||
    frame.throttlePct < 0 ||
    frame.throttlePct > MAX_PERCENT ||
    frame.engineLoadPct < 0 ||
    frame.engineLoadPct > MAX_PERCENT
  ) {
    return { reason: "out-of-range" }
  }
  if (lastTimestamp !== null && frame.timestamp <= lastTimestamp) {
    return { reason: "timestamp-order" }
  }

  return { frame }
}

export class WebSocketTelemetrySource implements TelemetrySource {
  readonly kind = "websocket" as const

  private readonly reconnectDelayMs: number
  private readonly maxReconnectDelayMs: number
  private readonly reconnectJitterRatio: number
  private readonly random: () => number
  private readonly listeners = new Set<TelemetryListener>()
  private readonly statusListeners = new Set<
    (status: TelemetrySourceStatus) => void
  >()
  private readonly rejectionListeners = new Set<
    (counts: TelemetryRejectionCounts) => void
  >()
  private rejectionCounts = createTelemetryRejectionCounts()
  private socket: WebSocket | null = null
  private reconnectTimer: number | null = null
  private reconnectAttempts = 0
  private lastTimestamp: number | null = null
  private stopped = false
  private readonly url: string

  constructor(url: string, options: WebSocketTelemetryOptions = {}) {
    this.url = url
    this.reconnectDelayMs = options.reconnectDelayMs ?? 1000
    this.maxReconnectDelayMs = options.maxReconnectDelayMs ?? 30_000
    this.reconnectJitterRatio = options.reconnectJitterRatio ?? 0.2
    this.random = options.random ?? Math.random
  }

  subscribe(listener: TelemetryListener) {
    this.listeners.add(listener)
    this.stopped = false
    this.connect()

    return () => {
      this.listeners.delete(listener)
    }
  }

  subscribeStatus(listener: (status: TelemetrySourceStatus) => void) {
    this.statusListeners.add(listener)
    return () => this.statusListeners.delete(listener)
  }

  subscribeRejections(listener: (counts: TelemetryRejectionCounts) => void) {
    this.rejectionListeners.add(listener)
    listener({ ...this.rejectionCounts })
    return () => this.rejectionListeners.delete(listener)
  }

  stop() {
    this.stopped = true
    this.lastTimestamp = null
    if (this.reconnectTimer !== null) {
      window.clearTimeout(this.reconnectTimer)
      this.reconnectTimer = null
    }
    this.socket?.close()
    this.socket = null
    this.listeners.clear()
  }

  private connect() {
    if (this.stopped || this.socket) {
      return
    }

    this.publishStatus("reconnecting")
    this.lastTimestamp = null
    const socket = new WebSocket(this.url)
    this.socket = socket

    socket.addEventListener("open", () => {
      if (!this.isCurrentSocket(socket)) {
        return
      }
      this.reconnectAttempts = 0
      this.publishStatus("connected")
    })
    socket.addEventListener("message", (event) => {
      if (!this.isCurrentSocket(socket)) {
        return
      }
      if (typeof event.data !== "string") {
        this.recordRejection("unsupported-message")
        return
      }
      let payload: unknown
      try {
        payload = JSON.parse(event.data)
      } catch {
        this.recordRejection("invalid-json")
        return
      }

      const result = validateTelemetryFrame(payload, this.lastTimestamp)
      if ("reason" in result) {
        this.recordRejection(result.reason)
        return
      }
      this.lastTimestamp = result.frame.timestamp
      this.listeners.forEach((listener) => listener(result.frame))
    })
    socket.addEventListener("close", () => {
      if (!this.isCurrentSocket(socket)) {
        return
      }
      this.socket = null
      if (!this.stopped) {
        this.publishStatus("reconnecting")
        this.scheduleReconnect()
      }
    })
    socket.addEventListener("error", () => {
      if (!this.isCurrentSocket(socket)) {
        return
      }
      this.publishStatus("reconnecting")
    })
  }

  private isCurrentSocket(socket: WebSocket) {
    return !this.stopped && this.socket === socket
  }

  private scheduleReconnect() {
    if (this.reconnectTimer !== null || this.stopped) {
      return
    }

    const exponentialDelay = Math.min(
      this.maxReconnectDelayMs,
      this.reconnectDelayMs * 2 ** this.reconnectAttempts
    )
    const jitterMultiplier =
      1 + (this.random() * 2 - 1) * this.reconnectJitterRatio
    const delay = Math.max(
      0,
      Math.min(this.maxReconnectDelayMs, exponentialDelay * jitterMultiplier)
    )
    this.reconnectAttempts += 1
    this.reconnectTimer = window.setTimeout(() => {
      this.reconnectTimer = null
      this.connect()
    }, delay)
  }

  private recordRejection(reason: TelemetryRejectionReason) {
    this.rejectionCounts = {
      ...this.rejectionCounts,
      [reason]: this.rejectionCounts[reason] + 1,
    }
    const snapshot = { ...this.rejectionCounts }
    this.rejectionListeners.forEach((listener) => listener(snapshot))
  }

  private publishStatus(status: TelemetrySourceStatus) {
    this.statusListeners.forEach((listener) => listener(status))
  }
}

/** Configuration used to choose one telemetry source implementation. */
export type TelemetrySourceConfig =
  | { kind: "mock"; mode?: MockTelemetryMode }
  | {
      kind: "websocket"
      url: string
      options?: WebSocketTelemetryOptions
    }

/**
 * Creates the configured telemetry source behind one application boundary.
 *
 * The default keeps the dashboard deterministic until the backend transport
 * protocol is ready.
 */
export function createTelemetrySource(
  config: TelemetrySourceConfig = { kind: "mock" }
): TelemetrySource {
  if (config.kind === "mock") {
    return new MockTelemetrySource(config.mode)
  }

  return new WebSocketTelemetrySource(config.url, config.options)
}
