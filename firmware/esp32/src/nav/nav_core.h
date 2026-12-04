// nav_core.h
// The robot state machine (docs/firmware-architecture.md and
// firmware/esp32/docs/state-machine.md): statuses, commands, task context
// and events.
//
// Pure C++ with no Arduino or FreeRTOS calls, so test_host can drive it. The
// nav task feeds it commands, tags, battery readings and the time, and sends
// telemetry from snapshot(). Everything it does goes out through NavOutput.
//
// Events are emitted before the status they explain changes, so telemetry
// taken after any call can never report a status ahead of its event.
//
// Physical work is behind the NavOutput motion hooks and a few inputs, for
// the cards that own it:
//   - driving between tags, turns, the missed-tag fault: RFID navigation
//     (follow_edge, creep, jog, halt; fault()), see nav/motion
//   - battery and obstacle checks: survival overrides (survival_return(),
//     report(), fault()), see nav/survival
//   - backing onto the dock: see nav/motion (start_docking)
//   - charge contact: dock sequence (on_charge_contact(), on_charge_lost())

#pragma once

#include <math.h>
#include <stdint.h>

#include "../graph.h"
#include "../types.h"
#include "task_context.h"

// How the robot drives an edge. It has a single drive motor, so it never
// turns: it always faces ROBOT_HEADING (config.h), away from the dock so it
// backs onto the charger, and drives backward to go the other way.
enum class EdgeDrive : uint8_t {
  Forward,
  Backward,
  // Elevator ride (no x/y change), over one or more levels: wait
  // ELEVATOR_WAIT_MS per level, then drive off the opposite way it drove on,
  // to the elevator tag on the last level.
  ElevatorForward,
  ElevatorBackward,
  // The next node is to the side: it can't get there (placeholder).
  Turn,
};

class NavOutput {
 public:
  // Queue an event. `node` is NO_NODE before the first tag.
  virtual void event(RobotEventType type, const char* task_id, NodeIndex node,
                     const char* details) = 0;

  // ---- Motion hooks ----
  // Each call replaces whatever the robot was doing.

  // Stop the motors now, slowing over STOP_RAMP_MS.
  virtual void halt() = 0;
  // Stop the motors at once, no ramp: the dock's contacts have touched.
  virtual void brake() = 0;
  // Drive along the edge from `from` to `to`, as `drive` says, until the
  // next tag. It may be called while the robot is already between `from` and
  // `to` (e.g. resuming after a stop). For an elevator ride, `to` is the
  // level it drives off at, which may be several levels away.
  virtual void follow_edge(NodeIndex from, NodeIndex to, EdgeDrive drive) = 0;
  // The operator says the elevator has arrived (the elevator_arrived
  // command): drive off it, if the robot is waiting on it for that.
  virtual void elevator_arrived() = 0;
  // Drive forward slowly until a tag is read (localizing).
  virtual void creep() = 0;
  // Drive one JOG_PULSE_MS pulse at JOG_SPEED. Backward reverses without turning.
  virtual void jog(JogDirection direction) = 0;
  // Drive one PAD_PULSE_MS pulse at `speed` (backward below 0): the
  // Bluetooth controller's stick.
  virtual void drive(int16_t speed) = 0;
  // Back onto the dock; report contact with on_charge_contact(), which brakes.
  virtual void start_docking() = 0;

  // Why a command or input was ignored, for the serial log.
  virtual void note(const char* message) = 0;

  virtual ~NavOutput() {}
};

class NavCore {
 public:
  explicit NavCore(NavOutput& out);

  // Boot: reports `initializing` and creeps until the first tag.
  void begin();

  // ---- Inputs ----
  // Before the first tag only stop, resume and jogs are accepted (driving it
  // by hand onto a tag, or off the farm).
  void on_command(const Command& cmd, uint32_t now);
  // A new tag arrival (SensorData.tag_seq changed). NO_NODE for a tag that
  // isn't in the graph: ignored.
  void on_tag(NodeIndex node, uint32_t now);
  // Latest battery reading, every nav loop. NAN until the first one.
  void on_battery(float battery_pct);
  // Timers: action duration, manual timeout, charge complete. Every nav loop.
  void tick(uint32_t now);

  // BOOT_CREEP (config.h): creep forward to find the first tag, or wait in
  // place. Set once by the nav task, before begin().
  void set_boot_creep(bool on) { boot_creep_ = on; }
  // CHARGE_SENSE_ALWAYS (config.h), for bench tests: set once by the nav task.
  void set_charge_sense_always(bool on) { charge_sense_always_ = on; }
  // HAND_ELEVATOR (config.h): stop before any edge to or from an elevator, and
  // hold manual control on an elevator tag. Set once by the nav task.
  void set_hand_elevator(bool on) { hand_elevator_ = on; }
  // Dock sequence: the charger contacts closed while `docking`. With
  // charge_sense_always, also when they close while idle, stopped or
  // initializing (a bench): it charges where it is, then goes back to that
  // status (initializing: halted, or idle if a tag was read meanwhile).
  void on_charge_contact();
  // Dock sequence: the contacts opened while `charging` (knocked off the
  // charger). At or above CHARGE_RESUME_PCT it's done charging, as at
  // charge_complete; below it, it backs onto the dock again. With
  // charge_sense_always it never backs on: done charging at any level.
  void on_charge_lost(uint32_t now);
  // Charges completed since boot, whichever way they ended (CHARGE_COMPLETE_PCT,
  // knocked off, stalled, the charge_complete command): survival re-arms on it.
  uint32_t charges_completed() const { return charges_completed_; }
  // RFID navigation: can't continue (e.g. missed tag, or no tag found while
  // creeping after boot). Reports `error`, keeping the task, until a known
  // tag is read again. While initializing it only halts and publishes the
  // event.
  void fault(const char* details);
  // Survival overrides: forced return to dock, keeping the task. Publishes
  // battery_critical. Ignored while stopped (a stop beats it), in manual
  // (only the motor cutoff applies in both), while already on a dock trip
  // and while initializing. False when ignored.
  bool survival_return(const char* details, uint32_t now);
  // Survival overrides: an event that changes no status (battery_low,
  // obstacle_detected, path_blocked).
  void report(RobotEventType type, const char* details) { emit(type, details); }

  // ---- State ----
  RobotStatus status() const { return status_; }
  NodeIndex current_node() const { return node_; }
  // True while driving backward (a backward edge or jog), and after it until
  // the next move: obstacle_cm comes from the rear sensor.
  bool reversing() const { return reversing_; }
  // The last jog (or Bluetooth input) in manual: its pulse drives JOG_PULSE_MS.
  uint32_t last_manual_input_ms() const { return last_manual_input_ms_; }
  const TaskContext& context() const { return ctx_; }
  // The task_id telemetry reports: the current task, else the kept task.
  const char* reported_task_id() const;
  // Fills status, current_node, task_id, last_completed_task_id and heading.
  // The caller adds uptime, battery and sensor readings.
  void snapshot(TelemetryMsg& t) const;

 private:
  // Commands
  void navigate(const Command& cmd, uint32_t now);
  void stop(uint32_t now);
  void resume(uint32_t now);
  void return_to_dock(const char* dock_task_id, uint32_t now);
  void cancel(const char* task_id);
  // `controller`: from the Bluetooth controller, which also overrides a dock trip.
  void jog(JogDirection direction, bool controller, uint32_t now);
  // The controller's stick: a jog at a speed.
  void drive(int16_t speed, uint32_t now);
  // A jog or drive may start: enters manual if it isn't already. False (and
  // noted) where driving by hand isn't allowed.
  bool take_manual(bool controller, uint32_t now);

  // Transitions
  void emit(RobotEventType type, const char* details = "");
  void emit_for(RobotEventType type, const char* task_id, const char* details = "");
  bool has_task() const { return ctx_.current.target != NO_NODE; }
  // The status stop or manual interrupted, else the current one.
  RobotStatus paused_or_current() const;
  void clear_task(TaskSpec& t);
  uint8_t command_path(const Command& cmd, NodeIndex goal, NodeIndex* out) const;
  // Plans a route to goal from the current node, for follow_path. NoPath:
  // there's none; PassiveElevator: the only one rides a passive elevator up.
  enum class Plan : uint8_t { Ok, NoPath, PassiveElevator };
  Plan set_path(NodeIndex goal);
  EdgeDrive edge_drive(NodeIndex from, NodeIndex to) const;
  void follow_path(uint32_t now);
  void arrive(uint32_t now);
  void redock();
  // Every way a charge ends: charge_complete, then on as after charging.
  void finish_charging(const char* details, uint32_t now);
  // Charging: charge_stalled if the battery stops rising (CHARGE_STALL_MS).
  void watch_charge(uint32_t now);
  // The charge_complete command: ends a dock trip as if it had charged.
  void end_charge(uint32_t now);
  void complete_task();
  void go_to_task(uint32_t now);
  void go_to_dock(uint32_t now);
  void resume_kept(uint32_t now);
  void resume_paused(uint32_t now);
  void continue_from(RobotStatus from, uint32_t now);
  // Its task's target read while driven by hand or stopped, with nothing to
  // do there: done, without leaving manual or the stop.
  void reach_by_hand();
  void go_idle(const char* details);
  void exit_manual(bool timed_out, uint32_t now);

  NavOutput& out_;
  RobotStatus status_ = RobotStatus::Initializing;
  NodeIndex node_ = NO_NODE;
  bool reversing_ = false;
  // Which way to drive off the elevator: opposite to the way it drove onto
  // it, taken when the elevator tag was read.
  bool elevator_exit_backward_ = false;
  TaskContext ctx_ = {};
  uint8_t trip_replans_ = 0;  // since the trip began (TRIP_REPLANS_MAX)
  bool passed_twice_ = false;  // the error is that: no recovery on a tag read

  float battery_pct_ = NAN;
  uint32_t charges_completed_ = 0;
  bool boot_creep_ = false;
  bool charge_sense_always_ = false;
  bool hand_elevator_ = false;
  // Charging on a bench (charge_sense_always), from bench_from_ (idle,
  // stopped or initializing), where it goes back to when the charge ends.
  bool bench_charge_ = false;
  RobotStatus bench_from_ = RobotStatus::Idle;
  // From stopped: what that stop paused, put back when the charge ends
  bool bench_had_paused_ = false;
  RobotStatus bench_paused_ = RobotStatus::Idle;
  uint32_t bench_paused_at_ms_ = 0;
  // Charging: the highest reading so far and since when, for watch_charge().
  bool charge_watched_ = false;
  bool charge_stall_reported_ = false;
  float charge_best_pct_ = NAN;
  uint32_t charge_best_ms_ = 0;

  // Status `error` interrupted, continued after recovery.
  RobotStatus error_from_ = RobotStatus::Idle;

  // Manual control
  RobotStatus manual_from_ = RobotStatus::Idle;
  uint32_t last_manual_input_ms_ = 0;
};
