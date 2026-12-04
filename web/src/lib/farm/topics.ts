// ============================================================
// MQTT topics the dashboard uses.
//
// Mirrors the matching entries of farm-controller/shared/src/topics.ts.
// Vercel only builds web/, so the shared package cannot be imported
// directly. Keep in sync.
// ============================================================

export const TOPICS = {
  robot: {
    telemetryAll: "farm/robot/+/telemetry",
    /** Orchestrator's view of each robot (retained): assigned task, path */
    stateAll: "farm/robot/+/state",
  },
  commands: {
    /** The only path the orchestrator accepts jog on */
    local: "farm/commands/local",
    /** Remote commands, relayed from Supabase by the farm's bridge */
    remote: "farm/commands/remote",
    /** Commands from any source */
    all: "farm/commands/+",
  },
  shelf: {
    /** Every shelf's sensor readings (from the Pi's shelf bridge) */
    sensorsAll: "farm/shelf/+/sensors",
  },
  system: {
    /** The farm layout (retained, published by the orchestrator) */
    topology: "farm/system/topology",
    /** The alert engine's limits per metric (retained) */
    alertThresholds: "farm/system/alert-thresholds",
  },
  /** Alerts from every service; not retained */
  alerts: "farm/alerts",
  /** Every alert cleared (npm run clear-alerts on the Pi); not retained */
  alertsClear: "farm/alerts/clear",
  lights: {
    /** The operator switching one level's lights; FarmNet only */
    set: "farm/lights/set",
    /** Each level's light switch and relay (retained, from the shelf bridge) */
    state: "farm/lights/state",
  },
  wifi: {
    /** Check FarmNet's stations now and drop stale ones (farmnet-stations on the Pi); FarmNet only */
    clearStations: "farm/wifi/clear-stations",
    /** What that check dropped */
    stationsCleared: "farm/wifi/stations-cleared",
  },
} as const;

/** "farm/robot/robot-1/telemetry" → "robot-1" */
export function extractIdFromTopic(topic: string): string | null {
  const parts = topic.split("/");
  return parts.length >= 4 ? parts[2] : null;
}
