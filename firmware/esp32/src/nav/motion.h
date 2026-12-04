// motion.h
// Turns NavCore's motion hooks into DriveCommands, and notices when a motion
// can't finish (RFID navigation).
//
// The hooks can't block: the nav loop has to keep reading tags and commands.
// So each hook only starts its motion, and check(), every nav loop, steps it
// on and reports a fault for NavCore::fault(). A tag arrival needs nothing
// here: NavCore calls follow_edge() for the next edge, which restarts the
// timer.
//
// Single drive motor, no encoder: the robot drives forward or backward until
// the next tag (EdgeDrive in nav_core.h). An edge that needs a turn faults.
//
// ToF approach: driving an edge, it slows to APPROACH_SPEED once anything
// ahead is inside SLOW_ZONE_CM (until the next edge). After the elevator tag
// it creeps in until the end wall is ELEVATOR_STOP_CM away and brakes there
// at once (every other stop eases off), lowering that side's stop distance
// (stop_cm()) so the obstacle flag doesn't stop it at OBSTACLE_STOP_CM first.
// Docking ignores the rear sensor, which can't measure as close as the
// charging pins: it backs on until the charge contact brakes it. Only after
// the tag: before it, anything inside OBSTACLE_STOP_CM is a real obstruction. Driving by hand (jog, the
// controller's drive) it slows to APPROACH_SPEED inside SLOW_ZONE_CM too.
//
// Missed tags: no tag within MISSED_TAG_TIMEOUT_MS of driving faults, or
// MISSED_TAG_END_TIMEOUT_MS toward an end of the track. With END_WALL_ASSIST,
// the dock or elevator wall where it should be stands in for a missed tag on
// those (take_wall_tag()).
//
// Pure C++ (no Arduino or FreeRTOS calls), so test_host can drive it.

#pragma once

#include <math.h>
#include <stdint.h>

#include "../config.h"
#include "../graph.h"
#include "../types.h"
#include "nav_core.h"

// Where DriveCommands go: the drive mailbox on the robot.
class DriveSink {
 public:
  virtual void send(const DriveCommand& c) = 0;
  virtual ~DriveSink() {}
};

class Motion {
 public:
  explicit Motion(DriveSink& sink) : sink_(sink) {}

  // Each call replaces whatever the robot was doing (NavOutput motion hooks).
  void halt();
  void brake();
  // Timed pulses, driving by hand: a jog at JOG_SPEED for JOG_PULSE_MS, and
  // the controller's drive at `speed` for PAD_PULSE_MS.
  void jog(JogDirection direction, uint32_t now);
  void drive(int16_t speed, uint32_t now);
  // An elevator ride first creeps onto the platform, the opposite way to the
  // way off, then waits ELEVATOR_WAIT_MS per level ridden.
  void follow_edge(NodeIndex from, NodeIndex to, EdgeDrive drive, uint32_t now);
  void creep(uint32_t now);
  // MANUAL_ELEVATOR (config.h): the ride ends on elevator_arrived(), not
  // after ELEVATOR_WAIT_MS. Set once by the nav task.
  void set_manual_elevator(bool on) { manual_elevator_ = on; }
  // END_WALL_ASSIST (config.h). Set once by the nav task.
  void set_end_wall_assist(bool on) { end_wall_assist_ = on; }
  // The operator's elevator_arrived command: drives off the elevator. False
  // (nothing done) unless it's waiting on the elevator with manual_elevator.
  bool elevator_arrived(uint32_t now);
  // Backs onto the dock (the robot faces away from it) until the charge
  // contact, reported separately, brakes it. No contact within
  // APPROACH_TIMEOUT_MS of driving: it couldn't get onto the dock.
  void start_docking(uint32_t now);

  // Every nav loop, with the latest sensor reading. `motors_killed` is the
  // motor cutoff. Time with the motors held off (obstacle flag ahead, motor
  // cutoff) doesn't count toward the timeouts. Returns why the motion can't
  // continue, once, or nullptr.
  const char* check(uint32_t now, const SensorData& s, bool motors_killed);

  // END_WALL_ASSIST: the dock or elevator tag the end wall shows it passed
  // without reading, once (NO_NODE otherwise). The nav task treats it as read.
  NodeIndex take_wall_tag();

  // The distance under which the sensor task should flag that side. NAN: the
  // side is ignored (the rear while docking), so it never flags.
  float stop_cm(bool rear) const;

 private:
  enum class Phase : uint8_t { Idle, Driving, Creeping, Entering, Riding, Docking, Manual, Failed };

  void send(DriveMode mode, int16_t speed, uint32_t duration_ms, bool brake = false);
  void start_driving(Phase phase, bool backward, int16_t speed, uint32_t now);
  void start_manual(int16_t speed, uint32_t pulse_ms, uint32_t now);
  // APPROACH_SPEED, the right way, if the last reading ahead is in the slow zone.
  int16_t manual_speed() const;
  bool approaching() const { return phase_ == Phase::Entering || phase_ == Phase::Docking; }

  DriveSink& sink_;
  uint32_t seq_ = 0;
  Phase phase_ = Phase::Idle;
  const char* fault_ = nullptr;  // Failed: what check() reports
  bool backward_ = false;        // the way it's driving
  bool slowed_ = false;          // Driving: in the slow zone since the edge began
  uint32_t missed_tag_ms_ = MISSED_TAG_TIMEOUT_MS;  // Driving: this edge's
  // Driving toward the dock or an elevator tag (END_WALL_ASSIST): that tag,
  // where its wall reads from it, whether that was read, and the tag made up.
  NodeIndex wall_tag_ = NO_NODE;
  float wall_cm_ = NAN;
  bool wall_seen_ = false;
  NodeIndex wall_tag_found_ = NO_NODE;
  // Riding: on the elevator since, for how long, and the way off.
  uint32_t ride_started_ms_ = 0;
  uint32_t ride_ms_ = 0;
  bool exit_backward_ = false;
  bool manual_elevator_ = false;
  bool end_wall_assist_ = false;
  // Driving/Creeping/Entering/Docking: time spent with the motors free.
  uint32_t driven_ms_ = 0;
  uint32_t last_check_ms_ = 0;
  // Manual: the speed asked for, the speed sent, and when the pulse ends.
  int16_t manual_asked_ = 0;
  int16_t manual_sent_ = 0;
  uint32_t manual_until_ms_ = 0;
  // The last readings check() saw, for a pulse starting between checks.
  float front_cm_ = NAN;
  float rear_cm_ = NAN;
};
