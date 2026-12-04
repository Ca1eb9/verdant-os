// ============================================================
// Farm system types — shared between all Pi services
// ============================================================

// --- Enums ------------

export enum RobotStatus {
  IDLE = "idle",
  EN_ROUTE = "en_route",
  WORKING = "working",
  RETURNING_TO_DOCK = "returning_to_dock",
  DOCKING = "docking",
  CHARGING = "charging",
  STOPPED = "stopped",
  LOST = "lost",
  ERROR = "error",
  MANUAL = "manual",
  INITIALIZING = "initializing"
}

// --- Robot event types (discrete, one-time signals)
export enum RobotEventType {
  ARRIVED = "arrived",
  TASK_STARTED = "task_started",
  TASK_COMPLETE = "task_complete",
  TASK_FAILED = "task_failed",
  BATTERY_LOW = "battery_low",
  BATTERY_CRITICAL = "battery_critical",
  OBSTACLE_DETECTED = "obstacle_detected",
  PATH_BLOCKED = "path_blocked",
  DOCK_CONNECTED = "dock_connected",
  CHARGE_COMPLETE = "charge_complete",
  ERROR = "error",
  RECOVERY = "recovery",
  /** Charging, but the battery stopped rising: it leaves the charger if it has enough to work */
  CHARGE_STALLED = "charge_stalled",
}

export enum Heading {
  NORTH = 0,
  EAST = 1,
  SOUTH = 2,
  WEST = 3,
}

export enum Turn {
  STRAIGHT = 0,
  RIGHT = 1,
  U_TURN = 2,
  LEFT = 3,
}

export enum AlertSeverity {
  INFO = "info",
  WARNING = "warning",
  CRITICAL = "critical",
}

export enum TaskPriority {
  LOW = "low",
  NORMAL = "normal",
  HIGH = "high",
  CRITICAL = "critical",
}

export enum TaskStatus {
  PENDING = "pending",
  ASSIGNED = "assigned",
  IN_PROGRESS = "in_progress",
  COMPLETED = "completed",
  FAILED = "failed",
  CANCELLED = "cancelled",
}

export enum CommandSource {
  SCHEDULER = "scheduler",
  ALERT = "alert",
  REMOTE = "remote",
  LOCAL = "local",
}

export enum PlantType {
  BASIL = "basil",
  LETTUCE = "lettuce",
  SPINACH = "spinach",
  CILANTRO = "cilantro",
  MINT = "mint",
  STRAWBERRY = "strawberry",
  CUSTOM = "custom",
}

export enum GrowthStage {
  SEEDLING = "seedling",
  VEGETATIVE = "vegetative",
  MATURE = "mature",
  HARVEST_READY = "harvest_ready",
}

// --- MQTT message payloads -----------

/** Published by robot to farm/robot/{id}/telemetry */
export interface RobotTelemetry {
  robot_id: string;
  status: RobotStatus;
  /** Node id (not RFID tag id); null until the first tag is read */
  current_node: string | null;
  /** Task the robot is carrying out; null when it has none */
  task_id: string | null;
  /** Last task the robot completed successfully; null if none since boot */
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

/**
 * Published to farm/robot/{id}/command. connect_controller: the robot looks
 * for its Bluetooth controller for a few seconds; disconnect_controller: it
 * drops a connected one (both farm network only, like jog).
 */
export interface RobotCommand {
  command:
    | "navigate" | "return_to_dock" | "stop" | "resume" | "cancel" | "jog" | "connect_controller"
    | "disconnect_controller"
    /** End a dock trip (on the way, docking or charging) as if the charge completed */
    | "charge_complete"
    /**
     * The elevator has reached the level the robot rides to: drive off it. Only
     * acted on by a robot built with MANUAL_ELEVATOR (farm network only, like jog).
     */
    | "elevator_arrived"
    /**
     * Orchestrator only, never sent to a robot: cancel the tasks queued for
     * robot_id (not yet assigned), except a queued stop
     */
    | "clear_queue";
  task_id?: string;
  path?: string[];
  target_node?: string;
  action_at_target?: "water" | "grow" | "harvest" | "charge" | "idle";
  duration_ms?: number;
  /** jog only: drive for a fixed pulse (robot side) in this direction */
  direction?: "forward" | "backward";
  priority: TaskPriority;
  source: CommandSource;
  /** Skip the queue (dashboard sends it here); the robot ignores it */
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

/** Published by elevator to farm/elevator/{id}/telemetry */
export interface ElevatorTelemetry {
  elevator_id: string;
  current_level: number;
  status: "idle" | "moving" | "loading" | "error";
  target_level: number;
  load_detected: boolean;
  timestamp: number;
}

/** Published to farm/elevator/{id}/command */
export interface ElevatorCommand {
  command: "go_to_level" | "stop" | "calibrate";
  target_level: number;
  requested_by: string;
}

/** A light sensor's reading of one level's grow light */
export interface LightReading {
  level: number;
  /** Null when the sensor failed to read */
  lux: number | null;
}

/** Published by shelf sensor nodes to farm/shelf/{id}/sensors */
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

/** Published to farm/alerts by alert engine or any service */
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

/** Published to farm/commands/remote by Supabase bridge */
export interface RemoteCommand {
  id: string;
  robot_id?: string;
  immediate?: boolean;
  include_path?: boolean;
  command: RobotCommand;
  issued_by: string;
  issued_at: number;
}

/** Published (retained) by the orchestrator to farm/robot/{id}/state */
export interface RobotStateUpdate {
  robot_id: string;
  /** Orchestrator's view, e.g. "lost" while the robot is silent */
  status: RobotStatus;
  /** Task the orchestrator has assigned to this robot */
  task: Pick<FarmTask, "task_id" | "type" | "target_node" | "status"> | null;
  expected_path: string[];
  /**
   * Tasks queued for this robot that clear_queue would cancel (a queued stop
   * isn't counted). Missing from an orchestrator that doesn't report it.
   */
  queued_tasks?: number;
  /**
   * The plant this robot carries and its care schedule (robot_plants), or
   * null when the plant scheduler has none for it. Missing from an
   * orchestrator that doesn't report it.
   */
  plant?: RobotPlantSchedule | null;
  timestamp: number;
}

/** A robot's plant and the schedule the plant scheduler cares for it on (RobotPlant + PlantSchedule) */
export interface RobotPlantSchedule {
  plant_type: PlantType;
  water_node: string;
  grow_node: string;
  /** Water this often, for this long */
  water_interval_ms: number;
  water_duration_ms: number;
  /** This much light in every light_interval_ms */
  light_interval_ms: number;
  light_duration_ms: number;
}

/////////////
// --- Orchestrator internal types --------
/////////////
export interface FarmTask {
  task_id: string;
  type: "water" | "grow" | "harvest" | "custom" | "stop" | "return_to_dock";
  /** Required for navigate task types; unused for stop / return_to_dock */
  target_node?: string;
  duration_ms?: number;
  priority: TaskPriority;
  source: CommandSource;
  created_at: number;
  status: TaskStatus;
  /** Only this robot may take the task; survives requeue */
  pinned_robot?: string;
  assigned_robot?: string;
  assigned_at?: number;
  /** When it finished: completed, failed or cancelled */
  completed_at?: number;
  error?: string;
  include_path?: boolean;
  /** Times requeued because the robot dropped it */
  retries?: number;
  /** Not assignable before this time (retry delay) */
  not_before?: number;
}

export interface RobotState {
  id: string;
  status: RobotStatus;
  current_node: string | null;
  heading: Heading | null;
  battery_pct: number;
  assigned_task: FarmTask | null;
  expected_path: string[];
  waypoints_hit: string[];
  last_seen: number;
  /** When the orchestrator last sent a low-battery return_to_dock */
  dock_requested_at: number | null;
  /** Critical-battery alert sent; re-armed above battery_low_pct */
  battery_critical_alerted: boolean;
  plant?: PlantRecord;
}

// --- Topology types -------------

export type NodeType = "checkpoint" | "elevator" | "dock" | "water";

export interface GraphNode {
  id: string;
  tag_id: string;
  x: number;
  y: number;
  z: number;
  type: NodeType;
}

export interface GraphEdge {
  from: string;
  to: string;
  cost: number;
  bidirectional: boolean;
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

export interface PlantRecord {
  robot_id: string;
  plant_type: PlantType;
  growth_stage: GrowthStage;
  planted_date: string;            // ISO 8601
  last_watered_at: number | null;  // Unix ms
  last_light_at: number | null;    // Unix ms
  total_light_ms: number;
  total_water_cycles: number;
  notes?: string;
}

// --- Alert threshold config ---------

/** Acceptable range of one telemetry field, by its name in the payload */
export interface SensorThreshold {
  metric: string;
  warning_min: number;
  warning_max: number;
  critical_min: number;
  critical_max: number;
  /** Once raised, an alert clears only when the value is back inside its limit by this much */
  deadband: number;
  /** Placeholders: {source} {value} {limit} {direction} ("below"/"above") {severity} */
  message_template: string;
  /** The message once the value is back in range. Placeholders: {source} {value} */
  resolved_template: string;
}

/** One metric's alert limits, as the alert engine applies them */
export type ThresholdLimits = Pick<SensorThreshold, "metric" | "warning_min" | "warning_max" | "critical_min" | "critical_max">;

/**
 * Published (retained) by the alert engine to farm/system/alert-thresholds
 * at startup: the limits it loaded, for dashboards to draw
 */
export interface AlertThresholds {
  thresholds: ThresholdLimits[];
}

/** The alert engine's config. Silence is the orchestrator's and shelf bridge's job */
export interface AlertConfig {
  /** A reading must stay out of range this long before it raises (or escalates) an alert */
  hold_ms: number;
  /** While a metric stays in the same band, it re-alerts at most this often */
  cooldown_ms: number;
  thresholds: SensorThreshold[];
}

export interface PlantSchedule {
  plant_type: PlantType;
  light_duration_ms: number;
  light_interval_ms: number;
  water_duration_ms: number;
  water_interval_ms: number;
  harvest_after_days?: number;
}

/** The plant a robot carries (one per robot) and where it's cared for */
export interface RobotPlant {
  robot_id: string;
  plant_type: PlantType;
  /** A water node */
  water_node: string;
  /** Where it sits under the grow light: not an elevator or the dock */
  grow_node: string;
}

export interface OrchestratorConfig {
  watchdog_interval_ms: number;
  heartbeat_timeout_ms: number;
  battery_low_pct: number;
  battery_critical_pct: number;
  /** Extra charge above battery_low_pct required before assigning a task */
  battery_assign_margin_pct: number;
  /**
   * false: no low-battery return to the dock and no charge needed to take
   * work (bench tests). The robot's own forced return at 15% still applies.
   */
  battery_failsafe: boolean;
  /** Telemetry messages in a row with a node outside the topology before its alert */
  unknown_node_alert_count: number;
  /** Grace period for the robot to act on a command before reconciling */
  command_ack_timeout_ms: number;
  /** Max finished tasks kept in memory */
  completed_task_limit: number;
  max_task_retries: number;
  task_retry_delay_ms: number;
  plant_schedules: PlantSchedule[];
  /** How often the plant scheduler checks each plant */
  scheduler_interval_ms: number;
  robot_plants: RobotPlant[];
}