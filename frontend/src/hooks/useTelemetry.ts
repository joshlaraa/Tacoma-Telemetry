import { useCallback, useEffect, useMemo, useRef, useState } from "react"

import {
  createTelemetrySource,
  MockTelemetrySource,
  type MockTelemetryMode,
} from "@/lib/telemetry-source"
import { appendTelemetryFrame } from "@/lib/telemetry-history"
import type {
  TelemetryRejectionCounts,
  TelemetryFrame,
  TelemetrySource,
  TelemetrySourceStatus,
} from "@/types/telemetry"
import { createTelemetryRejectionCounts } from "@/types/telemetry"

// The mock emits at 10 Hz; every fifth frame keeps readouts at 2 Hz.
const DISPLAY_FRAME_INTERVAL_FRAMES = 5

/**
 * Bridges one telemetry source to React state.
 *
 * History updates at the source cadence while the current metric frame is
 * exposed every fifth accepted frame for the dashboard's lower-frequency
 * readouts.
 */
export function useTelemetry() {
  const source = useMemo<TelemetrySource>(
    () => {
      if (import.meta.env.VITE_TELEMETRY_SOURCE === "ws") {
        return createTelemetrySource({
          kind: "websocket",
          url:
            import.meta.env.VITE_TELEMETRY_WS_URL ||
            "ws://127.0.0.1:8080",
        })
      }
      return createTelemetrySource({ kind: "mock" })
    },
    []
  )
  const [history, setHistory] = useState<TelemetryFrame[]>([])
  const [metricFrame, setMetricFrame] = useState<TelemetryFrame | null>(null)
  const [status, setStatus] = useState<TelemetrySourceStatus>(
    source.kind === "mock" ? "mock" : "reconnecting"
  )
  const [rejectedFrames, setRejectedFrames] =
    useState<TelemetryRejectionCounts>(() =>
      createTelemetryRejectionCounts()
    )
  const [mockMode, setMockModeState] = useState<MockTelemetryMode>("normal")
  const frameCount = useRef(0)
  const latestTimestampSeconds = useRef<number | null>(null)

  useEffect(() => {
    frameCount.current = 0
    latestTimestampSeconds.current = null
    const handleStatus = (nextStatus: TelemetrySourceStatus) => {
      setStatus(nextStatus)
      if (
        source.kind === "websocket" &&
        (nextStatus === "reconnecting" || nextStatus === "connected")
      ) {
        frameCount.current = 0
        latestTimestampSeconds.current = null
        setHistory([])
        setMetricFrame(null)
      }
    }
    const unsubscribeStatus = source.subscribeStatus?.(handleStatus)
    const unsubscribeRejections = import.meta.env.DEV
      ? source.subscribeRejections?.(setRejectedFrames)
      : undefined

    const unsubscribe = source.subscribe((frame) => {
      if (
        latestTimestampSeconds.current !== null &&
        frame.timestamp <= latestTimestampSeconds.current
      ) {
        if (source.kind !== "websocket") {
          return
        }

        // A new socket can start a fresh server-relative timestamp stream.
        latestTimestampSeconds.current = frame.timestamp
        frameCount.current = 1
        setHistory([frame])
        setMetricFrame(frame)
        return
      }

      latestTimestampSeconds.current = frame.timestamp
      frameCount.current += 1
      setHistory((currentHistory) =>
        appendTelemetryFrame(currentHistory, frame)
      )

      if (
        frameCount.current === 1 ||
        frameCount.current % DISPLAY_FRAME_INTERVAL_FRAMES === 0
      ) {
        setMetricFrame(frame)
      }
    })

    return () => {
      unsubscribeStatus?.()
      unsubscribeRejections?.()
      unsubscribe()
      source.stop()
    }
  }, [source])

  const setMockMode = useCallback(
    (nextMode: MockTelemetryMode) => {
      if (source instanceof MockTelemetrySource) {
        if (source.getMode() === nextMode) {
          return
        }

        source.setMode(nextMode)
        frameCount.current = 0
        setHistory([])
        setMetricFrame(null)
        setMockModeState(nextMode)
      }
    },
    [source]
  )

  return {
    history,
    metricFrame,
    status,
    rejectedFrames: import.meta.env.DEV ? rejectedFrames : null,
    isMockSource: source.kind === "mock",
    mockMode,
    setMockMode,
  }
}
