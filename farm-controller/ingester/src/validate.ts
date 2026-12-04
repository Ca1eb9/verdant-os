// ============================================================
// Payload validation — incoming MQTT JSON is untrusted until it
// matches the shared types. Invalid messages are dropped, not
// stored: a wrong type in SQLite would be read back as real data.
// ============================================================

import {
  type RobotTelemetry,
  type ElevatorTelemetry,
  type ShelfSensorData,
  type RemoteCommand,
  type FarmAlert,
  type AlertsCleared,
  AlertSeverity,
  RobotStatus,
  Heading,
} from "@farm/shared";

const STATUSES = new Set<string>(Object.values(RobotStatus));
const HEADINGS = new Set<unknown>([Heading.NORTH, Heading.EAST, Heading.SOUTH, Heading.WEST]);
const ELEVATOR_STATUSES = new Set(["idle", "moving", "loading", "error"]);
const SEVERITIES = new Set<string>(Object.values(AlertSeverity));
const ALERT_SOURCES = new Set(["robot", "elevator", "shelf", "system"]);

type Obj = Record<string, unknown>;

const isObj = (v: unknown): v is Obj => typeof v === "object" && v !== null && !Array.isArray(v);
const isStr = (v: unknown): v is string => typeof v === "string" && v.length > 0;
const isNum = (v: unknown): v is number => typeof v === "number" && Number.isFinite(v);
const isLevel = (v: unknown): v is number => Number.isInteger(v) && (v as number) >= 0;
const optNum = (v: unknown) => v === undefined || isNum(v);
const nullableNum = (v: unknown) => v === null || isNum(v);
/** Each level's light reading, at most one per level */
const isLights = (v: unknown) =>
  Array.isArray(v) &&
  v.every((l) => isObj(l) && isLevel(l.level) && nullableNum(l.lux)) &&
  new Set(v.map((l) => l.level)).size === v.length;
const optBool = (v: unknown) => v === undefined || typeof v === "boolean";

export function isRobotTelemetry(v: unknown): v is RobotTelemetry {
  return (
    isObj(v) &&
    isStr(v.robot_id) &&
    STATUSES.has(v.status as string) &&
    (v.current_node === null || isStr(v.current_node)) &&
    (v.task_id === null || isStr(v.task_id)) &&
    (v.last_completed_task_id === null || isStr(v.last_completed_task_id)) &&
    isNum(v.battery_pct) &&
    (v.heading === null || HEADINGS.has(v.heading)) &&
    (v.obstacle_cm === undefined || nullableNum(v.obstacle_cm)) &&
    optNum(v.temperature_c) &&
    optNum(v.humidity_pct) &&
    optNum(v.light_lux) &&
    optBool(v.controller_connected) &&
    optNum(v.controller_battery_pct) &&
    isNum(v.timestamp)
  );
}

export function isShelfSensorData(v: unknown): v is ShelfSensorData {
  return (
    isObj(v) &&
    isStr(v.shelf_id) &&
    isLevel(v.level) &&
    nullableNum(v.temperature_c) &&
    nullableNum(v.humidity_pct) &&
    isLights(v.lights) &&
    nullableNum(v.water_temp_c) &&
    (v.water_level_ok === null || typeof v.water_level_ok === "boolean") &&
    nullableNum(v.ph) &&
    isNum(v.timestamp)
  );
}

export function isElevatorTelemetry(v: unknown): v is ElevatorTelemetry {
  return (
    isObj(v) &&
    isStr(v.elevator_id) &&
    isLevel(v.current_level) &&
    ELEVATOR_STATUSES.has(v.status as string) &&
    isLevel(v.target_level) &&
    typeof v.load_detected === "boolean" &&
    isNum(v.timestamp)
  );
}

/** Only what the commands table needs; the orchestrator checks the command itself */
export function isCommand(v: unknown): v is RemoteCommand {
  return (
    isObj(v) &&
    isStr(v.id) &&
    (v.robot_id === undefined || typeof v.robot_id === "string") &&
    isObj(v.command) &&
    typeof v.command.command === "string" &&
    typeof v.issued_by === "string" &&
    isNum(v.issued_at)
  );
}

// metric may be empty: alerts that aren't about a reading (e.g. the
// orchestrator's) send "" with value and threshold 0
export function isAlert(v: unknown): v is FarmAlert {
  return (
    isObj(v) &&
    isStr(v.alert_id) &&
    SEVERITIES.has(v.severity as string) &&
    isStr(v.source) &&
    ALERT_SOURCES.has(v.source_type as string) &&
    isStr(v.message) &&
    typeof v.metric === "string" &&
    isNum(v.value) &&
    isNum(v.threshold) &&
    isNum(v.timestamp) &&
    (v.resolves === null || isStr(v.resolves))
  );
}

export function isAlertsCleared(v: unknown): v is AlertsCleared {
  return isObj(v) && isNum(v.timestamp);
}
