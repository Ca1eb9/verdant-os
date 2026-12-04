import type { NavGraph } from "@/lib/farm/navigation";
import { resolveNode } from "@/lib/farm/navigation";
import type { RobotDraw } from "@/lib/farm/map/renderer";
import type {
  GraphNode, GrowthStage, Heading, PlantRecord, RobotPlantSchedule, RobotStateUpdate, RobotStatus, RobotTelemetry,
  TaskType,
} from "@/lib/farm/types";
import { isNum, isPlantSchedule } from "@/lib/farm/validate";
import { nodeName } from "@/lib/format";

/** The orchestrator's assigned task, from farm/robot/{id}/state */
export interface RobotTask {
  id: string;
  type: TaskType;
  targetNode?: string;
}

/** Robot state as the dashboard sees it (telemetry + orchestrator extras) */
export interface RobotView {
  id: string;
  status: RobotStatus;
  /** current_node from telemetry: an RFID tag id (or a node id) */
  currentNode: string | null;
  batteryPct: number;
  heading?: Heading;
  /** Unix ms of the last message from this robot */
  lastSeen: number;
  plant?: PlantRecord;
  /** Planned path from the orchestrator (node ids), when it provides one */
  expectedPath?: string[];
  taskLabel?: string;
  /** Assigned task from the orchestrator; null or missing when it has none */
  task?: RobotTask | null;
  /** Air around the robot (its AHT20); missing when it has no recent reading */
  temperatureC?: number;
  humidityPct?: number;
  /** Its Bluetooth controller is connected (FarmNet telemetry); missing when the robot doesn't say */
  controllerConnected?: boolean;
  /** Its controller's battery, 0-100; missing when none is connected or the robot doesn't say */
  controllerBatteryPct?: number;
  /** Tasks queued for it that Clear queue would cancel; missing when the orchestrator doesn't say (remotely, or an older one) */
  queuedTasks?: number;
  /** Its plant schedule, null when it has none; missing when the orchestrator doesn't say */
  schedule?: RobotPlantSchedule | null;
}

/** What a data source knows of one robot */
export interface RobotEntry {
  telemetry?: RobotTelemetry;
  /** Browser receive time of the last telemetry (there's no clock sync), or Supabase's created_at for one loaded from it. 0 = none yet */
  seenAt: number;
  state?: RobotStateUpdate;
}

/** Optional readings are dropped on their own when malformed, keeping the rest of the telemetry */
const optNum = (v: unknown) => (isNum(v) ? v : undefined);

export function toRobotView(id: string, e: RobotEntry): RobotView {
  const t = e.telemetry;
  const s = e.state;
  const task: RobotTask | null = s?.task
    ? { id: s.task.task_id, type: s.task.type, targetNode: s.task.target_node }
    : null;
  return {
    id,
    // The robot's own status, except "lost", which only the orchestrator knows
    status: s?.status === "lost" ? "lost" : t?.status ?? s?.status ?? "initializing",
    currentNode: t?.current_node ?? null,
    batteryPct: t?.battery_pct ?? 0,
    heading: t?.heading ?? undefined,
    lastSeen: e.seenAt,
    expectedPath: s?.expected_path.length ? s.expected_path : undefined,
    task,
    temperatureC: optNum(t?.temperature_c),
    humidityPct: optNum(t?.humidity_pct),
    controllerConnected: typeof t?.controller_connected === "boolean" ? t.controller_connected : undefined,
    controllerBatteryPct: t?.controller_connected === true && isNum(t.controller_battery_pct) &&
      t.controller_battery_pct >= 0 && t.controller_battery_pct <= 100
      ? t.controller_battery_pct
      : undefined,
    queuedTasks: isNum(s?.queued_tasks) && Number.isInteger(s.queued_tasks) && s.queued_tasks >= 0
      ? s.queued_tasks
      : undefined,
    schedule: s?.plant === null ? null : isPlantSchedule(s?.plant) ? s.plant : undefined,
  };
}

/** Same as orchestrator-config.json heartbeat_timeout_ms */
export const ROBOT_STALE_MS = 30_000;

const GROWTH: Record<GrowthStage, number> = {
  seedling: 0.35,
  vegetative: 0.55,
  mature: 0.75,
  harvest_ready: 0.9,
};

const STATUS_LABEL: Record<RobotStatus, string> = {
  idle: "Idle",
  en_route: "Moving",
  working: "Working",
  returning_to_dock: "Returning",
  docking: "Docking",
  charging: "Charging",
  stopped: "Stopped",
  lost: "Lost",
  error: "Error",
  manual: "Manual",
  initializing: "Starting",
};

const TASK_ACTION: Partial<Record<TaskType, string>> = {
  water: "Water",
  grow: "Grow",
  harvest: "Harvest",
};

/** Short description of a task, e.g. "Water at Water-1-L1" */
export function describeTask(task: RobotTask, graph: NavGraph) {
  if (task.type === "stop") return "Stop";
  if (task.type === "return_to_dock") return "Return to dock";
  const action = TASK_ACTION[task.type];
  const target = task.targetNode ? nodeName(task.targetNode, graph) : "target";
  return action ? `${action} at ${target}` : `Go to ${target}`;
}

/** A duration for the schedule, e.g. "15 min", "4 h", "1.5 h" */
function formatSpan(ms: number) {
  const minutes = Math.round(ms / 60_000);
  if (minutes < 60) return `${Math.max(minutes, 1)} min`;
  return `${Math.round((minutes / 60) * 10) / 10} h`;
}

/** The plant's name, e.g. "Basil" */
export function plantLabel(schedule: RobotPlantSchedule) {
  return schedule.plant_type.charAt(0).toUpperCase() + schedule.plant_type.slice(1);
}

/** Its care, e.g. ["Water 15 min every 4 h at Water-1-L1", "16 h of light every 24 h at CP-2-L1"] */
export function describeSchedule(schedule: RobotPlantSchedule, graph: NavGraph) {
  return [
    `Water ${formatSpan(schedule.water_duration_ms)} every ${formatSpan(schedule.water_interval_ms)} at ${nodeName(schedule.water_node, graph)}`,
    `${formatSpan(schedule.light_duration_ms)} of light every ${formatSpan(schedule.light_interval_ms)} at ${nodeName(schedule.grow_node, graph)}`,
  ];
}

export function statusLabel(status: RobotStatus) {
  return STATUS_LABEL[status] ?? status;
}

export function isStale(robot: RobotView, now: number) {
  return now - robot.lastSeen > ROBOT_STALE_MS;
}

export function isMoving(status: RobotStatus) {
  return status === "en_route" || status === "returning_to_dock" || status === "docking";
}

/** Badge text on the map: what the robot is doing where it is */
export function actionLabel(robot: RobotView, node: GraphNode | undefined, stale: boolean) {
  if (stale) return "Offline";
  if (robot.status === "working") return node?.type === "water" ? "Watering" : "Growing";
  return statusLabel(robot.status);
}

export function toRobotDraw(robot: RobotView, graph: NavGraph, now: number): RobotDraw {
  const node = resolveNode(graph, robot.currentNode);
  const stale = isStale(robot, now);
  const lost = robot.status === "lost";
  return {
    id: robot.id,
    nodeId: lost ? null : node?.id ?? null,
    action: actionLabel(robot, node, stale),
    battery: robot.batteryPct,
    growth: robot.plant ? GROWTH[robot.plant.growth_stage] ?? 0.55 : 0.55,
    lit: robot.status === "working" && node?.type === "checkpoint",
  };
}
