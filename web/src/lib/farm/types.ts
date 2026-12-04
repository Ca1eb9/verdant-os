// ============================================================
// Farm system types used by the dashboard.
//
// Mirrors farm-controller/shared/src/types.ts. Vercel only builds web/,
// so the shared package cannot be imported directly. Keep in sync.
// ============================================================

export type RobotStatus =
  | "idle"
  | "en_route"
  | "working"
  | "returning_to_dock"
  | "docking"
  | "charging"
  | "stopped"
  | "lost"
  | "error"
  | "manual"
  | "initializing";

export type RobotEventType =
  | "arrived"
  | "task_started"
  | "task_complete"
  | "task_failed"
  | "battery_low"
  | "battery_critical"
  | "obstacle_detected"
  | "path_blocked"
  | "dock_connected"
  | "charge_complete"
  | "error"
  | "recovery"
  | "charge_stalled";

/** N = 0, E = 1, S = 2, W = 3 */
export type Heading = 0 | 1 | 2 | 3;

export type TaskPriority = "low" | "normal" | "high" | "critical";

export type CommandSource = "scheduler" | "alert" | "remote" | "local";

export type AlertSeverity = "info" | "warning" | "critical";

export type PlantType =
  | "basil"
  | "lettuce"
  | "spinach"
  | "cilantro"
  | "mint"
  | "strawberry"
  | "custom";

export type GrowthStage = "seedling" | "vegetative" | "mature" | "harvest_ready";

export type CommandType =
  | "navigate" | "return_to_dock" | "stop" | "resume" | "cancel" | "jog" | "connect_controller"
  | "disconnect_controller"
  | "charge_complete"
  | "elevator_arrived"
  /** Orchestrator only, never sent to a robot: cancel the tasks queued for the robot, except a queued stop */
  | "clear_queue";

export type JogDirection = "forward" | "backward";

/** FarmTask.type in the orchestrator */
export type TaskType = "water" | "grow" | "harvest" | "custom" | "stop" | "return_to_dock";

export type TaskStatus = "pending" | "assigned" | "in_progress" | "completed" | "failed" | "cancelled";

export type ActionAtTarget = "water" | "grow" | "harvest" | "charge" | "idle";

/** Published by robot to farm/robot/{id}/telemetry */
export interface RobotTelemetry {
  robot_id: string;
  status: RobotStatus;
  /** Node id of the last tag the robot read; null until the first read */
  current_node: string | null;
  /** Task the robot is carrying out; null when it has none */
  task_id: string | null;
  /** Last task the robot completed successfully */
  last_completed_task_id: string | null;
  battery_pct: number;
  heading: Heading | null;
  /** Distance ahead in the robot's drive direction (front, or rear after reversing) */
  obstacle_cm?: number | null;
  temperature_c?: number;
  humidity_pct?: number;
  light_lux?: number;
  /** Its Bluetooth controller is connected; missing from firmware that doesn't report it */
  controller_connected?: boolean;
  /** The controller's battery level, 0-100; only while connected, once it has answered */
  controller_battery_pct?: number;
  timestamp: number;
}

/** Published to farm/robot/{id}/command */
export interface RobotCommand {
  command: CommandType;
  task_id?: string;
  path?: string[];
  target_node?: string;
  action_at_target?: ActionAtTarget;
  duration_ms?: number;
  /** jog only: the robot drives a fixed 400 ms pulse this way */
  direction?: JogDirection;
  priority: TaskPriority;
  source: CommandSource;
  /** Interrupt the current task instead of queueing behind it */
  immediate?: boolean;
}

/** Published by robot to farm/robot/{id}/events */
export interface RobotEvent {
  robot_id: string;
  event: RobotEventType;
  task_id?: string;
  node_id?: string;
  details?: string;
  timestamp: number;
}

/** Published (retained) by the orchestrator to farm/robot/{id}/state */
export interface RobotStateUpdate {
  robot_id: string;
  status: RobotStatus;
  /** Task the orchestrator has assigned to this robot */
  task: { task_id: string; type: TaskType; target_node?: string; status: TaskStatus } | null;
  expected_path: string[];
  /** Tasks queued for this robot that clear_queue would cancel. Missing from an older orchestrator */
  queued_tasks?: number;
  /** Its plant and care schedule, or null when it has none. Missing from an older orchestrator */
  plant?: RobotPlantSchedule | null;
  timestamp: number;
}

/** A robot's plant and the schedule the orchestrator's plant scheduler cares for it on */
export interface RobotPlantSchedule {
  plant_type: PlantType;
  water_node: string;
  grow_node: string;
  water_interval_ms: number;
  water_duration_ms: number;
  light_interval_ms: number;
  light_duration_ms: number;
}

/** Published by elevator to farm/elevator/{id}/telemetry */
export interface ElevatorTelemetry {
  elevator_id: string;
  current_level: number;
  status: "idle" | "moving" | "loading" | "error";
  target_level: number;
  load_detected: boolean;
  timestamp: number;
}

/**
 * Published to farm/commands/remote by the Supabase bridge.
 * robot_id is not in the shared type yet; the bridge needs it to pick
 * farm/robot/{id}/command.
 */
export interface RemoteCommand {
  id: string;
  robot_id: string;
  command: RobotCommand;
  issued_by: string;
  issued_at: number;
}

/** A light sensor's reading of one level's grow light */
export interface LightReading {
  level: number;
  /** Null when the sensor failed to read */
  lux: number | null;
}

/** Published by the Pi's shelf bridge to farm/shelf/{id}/sensors */
export interface ShelfSensorData {
  shelf_id: string;
  level: number;
  /** Each reading is null when its sensor failed to read */
  temperature_c: number | null;
  humidity_pct: number | null;
  /** Each level's grow light, one per light sensor on the node */
  lights: LightReading[];
  /** Hydroponic reservoir water temperature */
  water_temp_c: number | null;
  /** False when the reservoir is below the level sensor */
  water_level_ok: boolean | null;
  ph: number | null;
  /** Receive time on the Pi (the node has no clock) */
  timestamp: number;
}

/**
 * Published to farm/lights/set by the dashboard, on FarmNet only: the operator
 * switches one level's grow lights
 */
export interface LightSwitch {
  /** The level whose lights it switches */
  level: number;
  on: boolean;
  issued_by: string;
  timestamp: number;
}

/**
 * Published to farm/wifi/clear-stations by the dashboard, on FarmNet only:
 * check FarmNet's stations now and drop the ones that stopped answering
 * (scripts/farmnet-stations.sh)
 */
export interface StationsClearRequest {
  /** Echoed in the result: letters, digits, - and _, up to 64 */
  id: string;
}

/** Published to farm/wifi/stations-cleared by farmnet-stations after a request */
export interface StationsCleared {
  id: string;
  /** Stations dropped */
  dropped: number;
}

/** One level's grow lights (one relay channel on the shelf node) */
export interface LightState {
  level: number;
  /** The operator's switch: false keeps it off */
  operator_on: boolean;
  /** Whether it's lit: switched on by the operator and the robots aren't all docked */
  on: boolean;
}

/** Published (retained) to farm/lights/state by the shelf bridge whenever a light changes */
export interface LightsState {
  lights: LightState[];
  /** Every robot is parked on the dock, which turns every light off */
  robots_docked: boolean;
  timestamp: number;
}

/** One metric's alert limits, as the alert engine applies them */
export interface ThresholdLimits {
  metric: string;
  warning_min: number;
  warning_max: number;
  critical_min: number;
  critical_max: number;
}

/** Published (retained) by the alert engine to farm/system/alert-thresholds at startup */
export interface AlertThresholds {
  thresholds: ThresholdLimits[];
}

/** Published to farm/alerts by any service (orchestrator, alert engine) */
export interface FarmAlert {
  alert_id: string;
  severity: AlertSeverity;
  source: string;
  source_type: "robot" | "elevator" | "shelf" | "system";
  message: string;
  metric: string;
  value: number;
  threshold: number;
  timestamp: number;
  /**
   * The alert_id this one resolves, or null. An info alert with it set means
   * the problem cleared; a warning with it set eased a critical alert; any
   * other alert with it set replaces the earlier alert for the same problem.
   */
  resolves: string | null;
}

/**
 * Published to farm/alerts/clear by `npm run clear-alerts`: every service
 * forgets its alerts, stored and open, and dashboards empty their lists
 */
export interface AlertsCleared {
  timestamp: number;
}

export interface PlantRecord {
  robot_id: string;
  plant_type: PlantType;
  growth_stage: GrowthStage;
  planted_date: string;
  last_watered_at: number | null;
  last_light_at: number | null;
  total_light_ms: number;
  total_water_cycles: number;
  notes?: string;
}

// --- Topology ------------------------------------------------

export type NodeType = "checkpoint" | "elevator" | "dock" | "water";

export interface GraphNode {
  id: string;
  tag_id: string;
  /** Along the shelf row (left to right) */
  x: number;
  /** Depth of the farm (front to back), one aisle per value */
  y: number;
  /** Shelf level, 0 = lowest */
  z: number;
  type: NodeType;
}

export interface GraphEdge {
  from: string;
  to: string;
  cost: number;
  bidirectional?: boolean;
}

export interface FarmTopology {
  version: string;
  name: string;
  nodes: GraphNode[];
  edges: GraphEdge[];
  /**
   * true: the elevator is passive. It rests on its top level and only carries
   * a robot down, returning up once it gets off, so no task may route through
   * it any other way. Missing or false: it goes both ways. Any other value
   * counts as passive.
   */
  passive_elevator?: boolean;
}
