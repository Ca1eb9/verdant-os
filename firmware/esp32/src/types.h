// types.h
// Shared structs, queue handles, volatile flags.
//
// These structs are the ONLY interface between FreeRTOS tasks. Each one is
// copied by value through a queue, so keep them fixed-size (no pointers,
// no String).
//
// Enum values mirror farm-controller/shared/src/types.ts. The comms task
// converts them to the exact JSON strings the Pi services expect
// (see comms/comms_json.cpp). If types.ts changes, update both files.

#pragma once

#include <stddef.h>
#include <stdint.h>

// ---- Fixed string sizes ------------------------------------------------------

// RFID tag UIDs as read by the sensor task: "0x" + uppercase hex.
// A 10-byte UID is 22 chars + NUL, so 24 covers every ISO14443A UID size.
// Tag UIDs stay on the robot; the nav task maps them to node ids.
constexpr size_t TAG_ID_LEN = 24;
// Orchestrator task IDs (UUIDs are 36 chars).
constexpr size_t TASK_ID_LEN = 40;
// Graph node IDs such as "elev-1-L0". Everything on the wire uses these.
constexpr size_t NODE_ID_LEN = 24;
// Max waypoints in one navigate command. topology.json has 13 nodes today.
constexpr size_t MAX_PATH_LEN = 24;
constexpr size_t EVENT_DETAILS_LEN = 64;

// ---- Enums (mirror types.ts) -------------------------------------------------
// CamelCase names on purpose: Arduino #defines LOW and HIGH, which would
// break an enum member called LOW.

enum class RobotStatus : uint8_t {
  Idle,             // "idle"
  EnRoute,          // "en_route"
  Working,          // "working"
  ReturningToDock,  // "returning_to_dock"
  Docking,          // "docking"
  Charging,         // "charging"
  Stopped,          // "stopped"
  Error,            // "error"
  Manual,           // "manual"
  Initializing,     // "initializing"
  // "lost" is orchestrator-only: the robot never reports it.
};

enum class RobotEventType : uint8_t {
  Arrived,           // "arrived"
  TaskStarted,       // "task_started"
  TaskComplete,      // "task_complete"
  TaskFailed,        // "task_failed"
  BatteryLow,        // "battery_low"
  BatteryCritical,   // "battery_critical"
  ObstacleDetected,  // "obstacle_detected"
  PathBlocked,       // "path_blocked"
  DockConnected,     // "dock_connected"
  ChargeComplete,    // "charge_complete"
  Error,             // "error"
  Recovery,          // "recovery"
  ChargeStalled,     // "charge_stalled"
};

// Numeric on the wire, same values as types.ts.
enum class Heading : uint8_t { North = 0, East = 1, South = 2, West = 3 };
enum class Turn : uint8_t { Straight = 0, Right = 1, UTurn = 2, Left = 3 };

// ConnectController and DisconnectController go to the pad task, not nav
// (g_pad_connect_requests, g_pad_disconnect_requests).
// ChargeComplete: the operator ends a dock trip as if the charge completed.
// ElevatorArrived: the operator says the elevator has reached the level the
// robot rides to (MANUAL_ELEVATOR in config.h).
// Drive: the Bluetooth controller's stick, at a speed (robot-only, never on
// the wire): keep it last, after every wire command.
enum class CommandType : uint8_t {
  Navigate, ReturnToDock, Stop, Resume, Cancel, Jog, ConnectController, ChargeComplete,
  ElevatorArrived, DisconnectController, Drive
};

// jog only; None means the field was absent.
enum class JogDirection : uint8_t { None, Forward, Backward };

// action_at_target; None means the field was absent.
enum class TargetAction : uint8_t { None, Water, Grow, Harvest, Charge, Idle };

enum class TaskPriority : uint8_t { Low, Normal, High, Critical };
// Controller: the Bluetooth controller (pad task), robot-only and never on
// the wire. Keep it last: from_wire() only accepts Scheduler..Local.
enum class CommandSource : uint8_t { Scheduler, Alert, Remote, Local, Controller };

// ---- sensor task -> nav task (g_sensor_queue) --------------------------------

struct SensorData {
  uint32_t uptime_ms;          // millis() when the reading was taken

  // RFID
  bool rfid_ok;                // reader initialised and responding
  bool tag_in_field;           // a tag is under the reader right now
  uint32_t tag_seq;            // increments on every NEW tag arrival
  char tag_uid[TAG_ID_LEN];    // most recent tag ("" until the first read)
  // Nav should act when tag_seq changes, not on tag_in_field. The sequence
  // number survives dropped queue messages; a one-shot bool would not.

  // Obstacles (VL53L4CX time-of-flight, front and rear)
  bool tof_front_ok;           // sensor producing measurements
  float obstacle_front_cm;     // nearest valid target, NAN when none in range
  bool obstacle_front_stop;    // copy of g_obstacle_front_flag at reading time
  bool tof_rear_ok;
  float obstacle_rear_cm;
  bool obstacle_rear_stop;     // copy of g_obstacle_rear_flag

  // Battery
  float battery_v;             // pack voltage (smoothed), NAN until first read
  float battery_pct;           // 0-100, NAN until first read
  bool battery_ok;             // the latest read was the pack (BATTERY_UNPLUGGED_V)

  // Dock charge contact, debounced. Only read while g_charge_sense_on, and
  // not known for the first few readings after: act only when charge_sensed.
  bool charge_sensed;
  bool charge_contact;

  // Air (AHT20). NAN until the first reading, and when none in ENV_STALE_MS.
  float temperature_c;
  float humidity_pct;
};

// ---- nav task -> motor task (g_drive_queue) ---------------------------------
// The motor task runs the newest command until a new one replaces it. Every
// cycle it stops on g_motor_kill_flag, and while driving on the obstacle flag
// for the side it's driving toward: front when left_speed + right_speed > 0,
// rear when < 0. A pivot moves toward neither side, so no obstacle flag
// applies.
//
// A Drive with duration_ms stops by itself when the time runs out, so a jog
// pulse ends even if the nav task stalls. When a Turn or a timed Drive
// finishes, the motor task sets g_drive_done_seq to its seq.
//
// A Drive the opposite way to the motor's current direction (e.g. a backward
// jog straight after a forward one) first slows to 0 over REVERSE_RAMP_MS, then
// drives the new way. duration_ms still counts from receipt, ramp included.
// Every stop slows to 0 over STOP_RAMP_MS rather than braking at once: a Stop,
// a timed Drive running out, the kill flag and the obstacle flags alike. Only
// a Stop with `brake` brakes at once (reaching the elevator or dock wall, the
// charge contacts touching).

enum class DriveMode : uint8_t {
  Stop,   // motors off
  Drive,  // left_speed / right_speed
  Turn,   // pivot in place by `turn`; the motor task owns the calibration
};

struct DriveCommand {
  uint32_t seq;          // nav increments it for every command it sends
  DriveMode mode;
  int16_t left_speed;    // -255..255, Drive only
  int16_t right_speed;   // -255..255, Drive only
  Turn turn;             // Turn only: Right, Left or UTurn
  uint32_t duration_ms;  // Drive only: stop after this long; 0 = until replaced
  bool brake;            // Stop only: brake at once instead of over STOP_RAMP_MS
};

// ---- comms task -> nav task (g_command_queue) --------------------------------
// Parsed form of RobotCommand (types.ts). Absent optional fields are marked
// with the has_* flags or empty strings. `immediate` is for the orchestrator
// and isn't parsed.

struct Command {
  CommandType type;
  char task_id[TASK_ID_LEN];           // "" if absent; required for cancel
  uint8_t path_len;                    // 0 if absent: plan the route on board
  char path[MAX_PATH_LEN][NODE_ID_LEN];// node ids
  char target_node[NODE_ID_LEN];       // "" if absent
  TargetAction action_at_target;       // None if absent
  bool has_duration;
  uint32_t duration_ms;
  JogDirection direction;              // jog only
  int16_t speed;                       // Drive only: -255..255, backward below 0
  TaskPriority priority;
  CommandSource source;
};

// ---- nav task -> comms task (g_telemetry_queue) ------------------------------
// One RobotTelemetry message. The comms task adds robot_id, and sends
// uptime_ms as `timestamp` (the Pi uses its own receive time).

struct TelemetryMsg {
  uint32_t uptime_ms;
  RobotStatus status;
  char current_node[NODE_ID_LEN];            // node id; "" -> null before the first tag
  char task_id[TASK_ID_LEN];                 // "" -> null when there's no task
  char last_completed_task_id[TASK_ID_LEN];  // "" -> null
  float battery_pct;                         // NAN until the first sample: not published
  bool heading_known;                        // false -> heading: null
  Heading heading;
  // From the sensor on the side of the last drive direction: front, or rear
  // after reversing. Kept when stopped. NAN -> JSON null.
  float obstacle_cm;
  float temperature_c;            // NAN -> field omitted
  float humidity_pct;             // NAN -> field omitted
  float light_lux;                // NAN -> field omitted
  bool controller_connected;      // the Bluetooth controller is connected (g_pad_connected)
  int8_t controller_battery_pct;  // its battery level (g_pad_battery_pct); -1 -> field omitted
};

// ---- nav task -> comms task (g_event_queue) ----------------------------------

struct RobotEventMsg {
  uint32_t uptime_ms;
  RobotEventType event;
  char task_id[TASK_ID_LEN];          // "" -> field omitted
  char node_id[NODE_ID_LEN];          // node id; "" -> field omitted
  char details[EVENT_DETAILS_LEN];    // "" -> field omitted
};

// ---- Queue handles + shared flags (firmware only) ---------------------------

#ifdef ARDUINO
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

extern QueueHandle_t g_sensor_queue;     // SensorData    sensor -> nav
extern QueueHandle_t g_drive_queue;      // DriveCommand  nav    -> motor (mailbox)
extern QueueHandle_t g_command_queue;    // Command       comms  -> nav
// Comms always publishes queued events before queued telemetry, so a status
// change can never reach the Pi ahead of the event that caused it.
extern QueueHandle_t g_telemetry_queue;  // TelemetryMsg  nav    -> comms
extern QueueHandle_t g_event_queue;      // RobotEventMsg nav    -> comms

// Safety flags: checked every motor cycle with no queue overhead.
// Single-byte/word writes are atomic on the ESP32, so volatile is enough.
// The motor task checks the flag on the side it's driving toward, so the
// robot can still back away from an obstacle in front (and vice versa).
extern volatile bool g_obstacle_front_flag;  // set/cleared by sensor task
extern volatile bool g_obstacle_rear_flag;   // set/cleared by sensor task
extern volatile bool g_motor_kill_flag;  // set by survival overrides (nav)
// Distance under which the sensor task sets that side's flag: OBSTACLE_STOP_CM,
// lowered by nav while it creeps into the elevator or dock. Aligned 32-bit
// writes are atomic on the ESP32 too.
extern volatile float g_obstacle_front_stop_cm;
extern volatile float g_obstacle_rear_stop_cm;
// Set by nav while docking or charging: only then does the sensor task read
// the charge contact.
extern volatile bool g_charge_sense_on;
// seq of the last Turn or timed Drive the motor task finished.
extern volatile uint32_t g_drive_done_seq;

// Link state, for diagnostics. There is no Pi heartbeat watchdog: losing the
// Pi never sends the robot to the dock (docs/firmware-architecture.md).
extern volatile bool g_mqtt_connected;
// millis() of the last command received. 0 means none since boot.
extern volatile uint32_t g_last_command_ms;
// connect_controller commands received (comms counts, the pad task watches):
// each one opens a PAD_CONNECT_WINDOW_MS window to look for the controller.
extern volatile uint32_t g_pad_connect_requests;
// disconnect_controller commands received (comms counts, the pad task
// watches): each one drops a connected controller.
extern volatile uint32_t g_pad_disconnect_requests;
// The Bluetooth controller's link (pad task writes, the status LED and telemetry read):
// connected or not, and millis() of the last change. 0 = never.
extern volatile bool g_pad_connected;
extern volatile uint32_t g_pad_link_changed_ms;
// millis() of the controller's last input: stick out of its deadzone or a
// button held (pad task writes, comms reads: an idle controller lets WiFi
// come first). 0 = none yet.
extern volatile uint32_t g_pad_input_ms;
// The connected controller's battery level, 0-100, from its link checks (pad
// task writes, telemetry reads). -1 = not known: none connected, or no answer yet.
extern volatile int8_t g_pad_battery_pct;
// A WiFi join the comms task is starting, its network found by a scan (comms
// writes): Bluetooth gives up the radio until it ends. g_pad_radio_on (pad
// task writes) says whether Bluetooth is still running.
extern volatile bool g_wifi_joining;
extern volatile bool g_pad_radio_on;

// Creates every queue. Call once from setup() before creating tasks.
// Returns false if any allocation failed.
bool create_queues();
#endif
