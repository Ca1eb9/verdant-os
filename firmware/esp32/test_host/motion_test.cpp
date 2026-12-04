// motion_test.cpp
// Drives the motion hooks (src/nav/motion) on a laptop. The last scenario
// wires Motion to NavCore the way the nav task does, against the farm graph
// (src/graph.cpp):
//
//   dock-1 - cp-01 - water-01 - cp-02 - elev-1-L0 = elev-1-L1 - cp-11 ...
//
// Checks the DriveCommands each hook sends, the ToF slow zone and approaches
// (elevator, dock), the elevator wait, and every fault check() reports.
// Built a second time with -DTHREE_LEVELS against
// fixtures/three_level_topology.json for a ride through more than one level,
// whatever the farm has. Build + run with ./run.sh

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "config.h"
#include "nav/motion.h"
#include "nav/nav_core.h"
#include "utils/nav_helpers.h"

static int failures = 0;
static const char* g_scenario = "";
#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      printf("  FAIL [%s] %s:%d  %s\n", g_scenario, __FILE__, __LINE__, #cond);  \
      failures++;                                                                \
    }                                                                            \
  } while (0)
#define SCENARIO(name) g_scenario = name;

static NodeIndex N(const char* id) {
  NodeIndex n = node_by_id(id);
  if (n == NO_NODE) printf("  test bug: no node %s\n", id);
  return n;
}

static bool same(const char* a, const char* b) {
  return a && b ? strcmp(a, b) == 0 : a == b;
}

// Nothing in range on either side, no flags.
static SensorData open_road() {
  SensorData s = {};
  s.obstacle_front_cm = NAN;
  s.obstacle_rear_cm = NAN;
  s.tof_front_ok = true;
  s.tof_rear_ok = true;
  return s;
}
// The rear sensor stopped answering: no distance, its flag held (OBSTACLE_FAILSAFE).
static SensorData rear_dead() {
  SensorData s = open_road();
  s.tof_rear_ok = false;
  s.obstacle_rear_stop = true;
  return s;
}
static SensorData front(float cm, bool flag = false) {
  SensorData s = open_road();
  s.obstacle_front_cm = cm;
  s.obstacle_front_stop = flag;
  return s;
}
static SensorData rear(float cm, bool flag = false) {
  SensorData s = open_road();
  s.obstacle_rear_cm = cm;
  s.obstacle_rear_stop = flag;
  return s;
}

class Sink : public DriveSink {
 public:
  std::vector<DriveCommand> sent;
  void send(const DriveCommand& c) override { sent.push_back(c); }
  const DriveCommand& last() const { return sent.back(); }
  bool last_is_drive(int16_t speed) const {
    return last().mode == DriveMode::Drive && last().left_speed == speed &&
           last().right_speed == speed && last().duration_ms == 0;
  }
  // Reaching the elevator or dock wall brakes at once; every other stop eases off.
  bool last_is_stop(bool brake) const { return last().mode == DriveMode::Stop && last().brake == brake; }
};

#ifndef THREE_LEVELS

static void test_follow_edge() {
  SCENARIO("follow edge");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  m.follow_edge(N("cp-01"), N("water-01"), EdgeDrive::Forward, now);
  CHECK(s.sent.size() == 1 && s.last_is_drive(CRUISE_SPEED));
  CHECK(m.check(now += 20, open_road(), false) == nullptr);
  m.follow_edge(N("water-01"), N("cp-01"), EdgeDrive::Backward, now);
  CHECK(s.last_is_drive(-CRUISE_SPEED));

  // A turn (placeholder): stops and reports it once.
  m.follow_edge(N("cp-01"), N("water-01"), EdgeDrive::Turn, now);
  CHECK(s.last().mode == DriveMode::Stop);
  CHECK(same(m.check(now += 20, open_road(), false), "turn needed: not supported yet"));
  CHECK(m.check(now += 20, open_road(), false) == nullptr);
  for (const DriveCommand& c : s.sent) CHECK(c.mode != DriveMode::Turn);
}

static void test_slow_zone() {
  SCENARIO("slow zone");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  // Forward: the front sensor. Slows once, and stays slow for the edge.
  m.follow_edge(N("cp-01"), N("water-01"), EdgeDrive::Forward, now);
  m.check(now += 20, front(SLOW_ZONE_CM + 1), false);
  m.check(now += 20, rear(1), false);  // behind it: doesn't matter
  CHECK(s.last_is_drive(CRUISE_SPEED));
  m.check(now += 20, front(SLOW_ZONE_CM - 1), false);
  CHECK(s.last_is_drive(APPROACH_SPEED));
  size_t sent = s.sent.size();
  m.check(now += 20, front(SLOW_ZONE_CM - 10), false);
  m.check(now += 20, open_road(), false);
  CHECK(s.sent.size() == sent);
  // The normal stop distance applies throughout.
  CHECK(m.stop_cm(false) == OBSTACLE_STOP_CM && m.stop_cm(true) == OBSTACLE_STOP_CM);
  // The next edge starts at cruise speed again.
  m.follow_edge(N("water-01"), N("cp-02"), EdgeDrive::Forward, now);
  CHECK(s.last_is_drive(CRUISE_SPEED));

  // Backward: the rear sensor.
  m.follow_edge(N("water-01"), N("cp-01"), EdgeDrive::Backward, now);
  m.check(now += 20, front(1), false);
  CHECK(s.last_is_drive(-CRUISE_SPEED));
  m.check(now += 20, rear(SLOW_ZONE_CM - 1), false);
  CHECK(s.last_is_drive(-APPROACH_SPEED));
}

static void test_elevator() {
  SCENARIO("elevator");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  // Drove on forward, so it creeps forward to the end wall, with the front
  // stop distance lowered so the flag doesn't stop it at OBSTACLE_STOP_CM.
  m.follow_edge(N("elev-1-L0"), N("elev-1-L1"), EdgeDrive::ElevatorBackward, now);
  CHECK(s.last_is_drive(APPROACH_SPEED));
  CHECK(m.stop_cm(false) == ELEVATOR_STOP_CM && m.stop_cm(true) == OBSTACLE_STOP_CM);
  CHECK(m.check(now += 100, front(10), false) == nullptr);
  CHECK(s.last_is_drive(APPROACH_SPEED));
  CHECK(m.check(now += 100, front(ELEVATOR_STOP_CM), false) == nullptr);
  CHECK(s.last_is_stop(true));
  CHECK(m.stop_cm(false) == OBSTACLE_STOP_CM);
  // Then the ride: stays put, then backs off. No missed tag while waiting.
  size_t sent = s.sent.size();
  CHECK(m.check(now += ELEVATOR_WAIT_MS - 1, front(1, true), false) == nullptr);
  CHECK(s.sent.size() == sent);
  CHECK(m.check(now += 1, front(1, true), false) == nullptr);
  CHECK(s.last_is_drive(-CRUISE_SPEED));
  // The missed-tag clock starts when it drives off.
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS - 1, front(1, true), false) == nullptr);
  CHECK(same(m.check(now += 1, open_road(), false), "missed tag"));

  // Resumed during the ride, already at the wall: stops at once, waits again.
  m.follow_edge(N("elev-1-L1"), N("elev-1-L0"), EdgeDrive::ElevatorForward, now);
  CHECK(s.last_is_drive(-APPROACH_SPEED) && m.stop_cm(true) == ELEVATOR_STOP_CM);
  m.check(now += 20, rear(ELEVATOR_STOP_CM - 1, true), false);
  CHECK(s.last_is_stop(true));
  m.check(now += ELEVATOR_WAIT_MS, open_road(), false);
  CHECK(s.last_is_drive(CRUISE_SPEED));

  // A stop during the ride cancels it.
  m.follow_edge(N("elev-1-L1"), N("elev-1-L0"), EdgeDrive::ElevatorForward, now);
  m.check(now += 20, rear(1), false);
  m.halt();
  sent = s.sent.size();
  CHECK(m.check(now += ELEVATOR_WAIT_MS * 2, open_road(), false) == nullptr);
  CHECK(s.sent.size() == sent);

  // The wall never comes into range: error after APPROACH_TIMEOUT_MS of
  // driving. Time held by the flag doesn't count.
  m.follow_edge(N("elev-1-L0"), N("elev-1-L1"), EdgeDrive::ElevatorBackward, now);
  CHECK(m.check(now += APPROACH_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  CHECK(m.check(now += APPROACH_TIMEOUT_MS, front(NAN, true), false) == nullptr);
  CHECK(same(m.check(now += 1, open_road(), false), "couldn't get onto the elevator"));
  CHECK(m.stop_cm(false) == OBSTACLE_STOP_CM);
}

static void test_manual_elevator() {
  SCENARIO("manual elevator");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  // Off: the command does nothing, the ride is timed.
  m.follow_edge(N("elev-1-L0"), N("elev-1-L1"), EdgeDrive::ElevatorBackward, now);
  m.check(now += 100, front(ELEVATOR_STOP_CM), false);
  CHECK(!m.elevator_arrived(now));
  CHECK(s.last_is_stop(true));

  // On: it waits on the elevator far past ELEVATOR_WAIT_MS, with no fault.
  m.set_manual_elevator(true);
  m.follow_edge(N("elev-1-L0"), N("elev-1-L1"), EdgeDrive::ElevatorBackward, now);
  // Not while still creeping on.
  CHECK(!m.elevator_arrived(now));
  CHECK(s.last_is_drive(APPROACH_SPEED));
  m.check(now += 100, front(ELEVATOR_STOP_CM), false);
  CHECK(s.last_is_stop(true));
  size_t sent = s.sent.size();
  CHECK(m.check(now += 100 * ELEVATOR_WAIT_MS, front(1, true), false) == nullptr);
  CHECK(s.sent.size() == sent);
  // The operator's command drives it off, the way the timer would have.
  CHECK(m.elevator_arrived(now));
  CHECK(s.last_is_drive(-CRUISE_SPEED));
  // Once: it's driving now, and the missed-tag clock runs from here.
  CHECK(!m.elevator_arrived(now));
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  CHECK(same(m.check(now += 1, open_road(), false), "missed tag"));
}

static void test_dead_sensor() {
  SCENARIO("dead sensor while creeping in");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  // Onto the elevator with the front sensor dead: its held flag doesn't
  // stop the clock, so it faults rather than sit there.
  SensorData front_dead = open_road();
  front_dead.tof_front_ok = false;
  front_dead.obstacle_front_stop = true;
  m.follow_edge(N("elev-1-L0"), N("elev-1-L1"), EdgeDrive::ElevatorBackward, now);
  CHECK(m.check(now += APPROACH_TIMEOUT_MS - 1, front_dead, false) == nullptr);
  CHECK(same(m.check(now += 1, front_dead, false), "front distance sensor not working"));

  // Between tags a dead sensor is an obstacle (survival reports it): no fault.
  m.follow_edge(N("water-01"), N("cp-01"), EdgeDrive::Backward, now);
  CHECK(m.check(now += 10 * MISSED_TAG_TIMEOUT_MS, rear_dead(), false) == nullptr);
}

static void test_docking() {
  SCENARIO("docking");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  // Backs on (it faces away from the dock), ignoring the rear sensor: it
  // can't measure as close as the charging pins. Only the contact stops it.
  m.start_docking(now);
  CHECK(s.last_is_drive(-APPROACH_SPEED));
  CHECK(isnan(m.stop_cm(true)) && m.stop_cm(false) == OBSTACLE_STOP_CM);
  CHECK(m.check(now += 100, rear(5), false) == nullptr);
  CHECK(m.check(now += 100, rear(0), false) == nullptr);
  CHECK(m.check(now += 100, rear_dead(), false) == nullptr);
  CHECK(s.last_is_drive(-APPROACH_SPEED));
  // The charger contact brakes it, and then nothing times out.
  m.brake();
  CHECK(s.last_is_stop(true) && m.stop_cm(true) == OBSTACLE_STOP_CM);
  CHECK(m.check(now += APPROACH_TIMEOUT_MS * 2, rear(0), false) == nullptr);

  m.start_docking(now);
  CHECK(m.check(now += APPROACH_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  CHECK(same(m.check(now += 1, open_road(), false), "couldn't get onto the dock"));
}

static void test_track_ends() {
  SCENARIO("track ends");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  // Toward an end of the track, or just before an elevator at one: a missed
  // tag stops it after MISSED_TAG_END_TIMEOUT_MS.
  // Each the way the robot drives it: backward toward the dock's end (west).
  const EdgeDrive B = EdgeDrive::Backward, F = EdgeDrive::Forward;
  struct Leg {
    const char* from;
    const char* to;
    EdgeDrive drive;
  };
  const Leg ends[] = {{"water-11", "water-12", B}, {"cp-01", "dock-1", B}, {"water-01", "cp-02", F},
                      {"water-11", "cp-11", F},    {"cp-11", "elev-1-L1", F}, {"cp-02", "elev-1-L0", F}};
  for (auto& e : ends) {
    m.follow_edge(N(e.from), N(e.to), e.drive, now);
    CHECK(m.check(now += MISSED_TAG_END_TIMEOUT_MS - 1, open_road(), false) == nullptr);
    CHECK(same(m.check(now += 1, open_road(), false), "missed tag"));
  }
  // Anywhere else, MISSED_TAG_TIMEOUT_MS: the next node along isn't an end.
  const Leg inner[] = {{"water-01", "cp-01", B}, {"dock-1", "cp-01", F}, {"cp-11", "water-11", B},
                       {"elev-1-L1", "cp-11", B}, {"water-12", "water-11", F}};
  for (auto& e : inner) {
    m.follow_edge(N(e.from), N(e.to), e.drive, now);
    CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS - 1, open_road(), false) == nullptr);
    CHECK(same(m.check(now += 1, open_road(), false), "missed tag"));
  }
  // Off the elevator, the next edge's own: the full time.
  m.follow_edge(N("elev-1-L1"), N("elev-1-L0"), EdgeDrive::ElevatorBackward, now);
  m.check(now += 20, front(ELEVATOR_STOP_CM), false);
  m.check(now += ELEVATOR_WAIT_MS, open_road(), false);
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  CHECK(same(m.check(now += 1, open_road(), false), "missed tag"));
}

static void test_end_wall_assist() {
  SCENARIO("end wall assist");
  Sink s;
  Motion m(s);
  m.set_end_wall_assist(true);
  uint32_t now = 1000;
  const float past = DOCK_TAG_WALL_CM - END_WALL_TOLERANCE_CM - 1;

  // Backing toward the dock: its wall comes into the window where the tag
  // is, then closer with no tag read. The tag counts as read, once.
  m.follow_edge(N("cp-01"), N("dock-1"), EdgeDrive::Backward, now);
  CHECK(m.check(now += 20, rear(DOCK_TAG_WALL_CM + 10), false) == nullptr);
  CHECK(m.check(now += 20, rear(DOCK_TAG_WALL_CM + END_WALL_TOLERANCE_CM), false) == nullptr);
  CHECK(m.take_wall_tag() == NO_NODE);
  CHECK(m.check(now += 20, rear(past), false) == nullptr);
  CHECK(m.take_wall_tag() == N("dock-1") && m.take_wall_tag() == NO_NODE);
  CHECK(m.check(now += 20, rear(past - 1), false) == nullptr && m.take_wall_tag() == NO_NODE);

  // Onto the elevator the same way, with the sensor ahead.
  m.follow_edge(N("cp-11"), N("elev-1-L1"), EdgeDrive::Forward, now);
  m.check(now += 20, front(ELEVATOR_TAG_WALL_CM), false);
  m.check(now += 20, front(ELEVATOR_TAG_WALL_CM - END_WALL_TOLERANCE_CM - 1), false);
  CHECK(m.take_wall_tag() == N("elev-1-L1"));

  // Something that turns up close, not through the window: not the wall.
  m.follow_edge(N("cp-01"), N("dock-1"), EdgeDrive::Backward, now);
  m.check(now += 20, rear(past), false);
  CHECK(m.take_wall_tag() == NO_NODE);
  // Nor the other side, nor a wall when the tag ahead isn't the dock or an elevator.
  m.follow_edge(N("cp-01"), N("dock-1"), EdgeDrive::Backward, now);
  m.check(now += 20, front(DOCK_TAG_WALL_CM), false);
  m.check(now += 20, front(past), false);
  CHECK(m.take_wall_tag() == NO_NODE);
  m.follow_edge(N("water-01"), N("cp-02"), EdgeDrive::Forward, now);
  m.check(now += 20, front(ELEVATOR_TAG_WALL_CM), false);
  m.check(now += 20, front(ELEVATOR_TAG_WALL_CM - END_WALL_TOLERANCE_CM - 1), false);
  CHECK(m.take_wall_tag() == NO_NODE);
  // No wall at all (no dock there): a missed tag, at the end timeout.
  m.follow_edge(N("cp-01"), N("dock-1"), EdgeDrive::Backward, now);
  CHECK(m.check(now += MISSED_TAG_END_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  CHECK(same(m.check(now += 1, open_road(), false), "missed tag") && m.take_wall_tag() == NO_NODE);

  // Off (the default): the wall never stands in for the tag.
  Motion off(s);
  off.follow_edge(N("cp-01"), N("dock-1"), EdgeDrive::Backward, now);
  off.check(now += 20, rear(DOCK_TAG_WALL_CM), false);
  off.check(now += 20, rear(past), false);
  CHECK(off.take_wall_tag() == NO_NODE);
}

static void test_other_hooks() {
  SCENARIO("halt, jog, creep");
  Sink s;
  Motion m(s);
  m.creep(1000);
  CHECK(s.last_is_drive(CREEP_SPEED));
  m.halt();
  CHECK(s.last_is_stop(false));
  // Halted: nothing left to time out.
  CHECK(m.check(1000 + CREEP_TIMEOUT_MS * 2, open_road(), false) == nullptr);

  m.jog(JogDirection::Backward, 2000);
  CHECK(s.last().mode == DriveMode::Drive && s.last().left_speed == -JOG_SPEED &&
        s.last().duration_ms == JOG_PULSE_MS);
  CHECK(m.check(100000, open_road(), false) == nullptr);
  m.drive(-100, 100000);
  CHECK(s.last().mode == DriveMode::Drive && s.last().left_speed == -100 &&
        s.last().duration_ms == PAD_PULSE_MS);

  // Every command gets the next seq, whichever hook sent it.
  for (size_t i = 0; i < s.sent.size(); i++) CHECK(s.sent[i].seq == i + 1);
}

static void test_manual_slow_zone() {
  SCENARIO("manual slow zone");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  // A jog slows to APPROACH_SPEED for the rest of its pulse in the slow zone
  // ahead, and doesn't speed up again within the pulse.
  m.jog(JogDirection::Forward, now);
  CHECK(m.check(now += 20, front(SLOW_ZONE_CM + 1), false) == nullptr);
  CHECK(s.last().left_speed == JOG_SPEED);
  m.check(now += 20, rear(1), false);  // behind it: doesn't matter
  CHECK(s.last().left_speed == JOG_SPEED);
  size_t sent = s.sent.size();
  m.check(now += 20, front(SLOW_ZONE_CM - 1), false);
  CHECK(s.sent.size() == sent + 1 && s.last().left_speed == APPROACH_SPEED);
  CHECK(s.last().duration_ms == JOG_PULSE_MS - 60);  // what's left of the pulse
  m.check(now += 20, front(SLOW_ZONE_CM - 5), false);
  m.check(now += 20, open_road(), false);
  CHECK(s.sent.size() == sent + 1);
  // The next jog starts slow while the last reading is still in the zone.
  m.check(now += 20, front(SLOW_ZONE_CM - 5), false);
  m.jog(JogDirection::Forward, now);
  CHECK(s.last().left_speed == APPROACH_SPEED && s.last().duration_ms == JOG_PULSE_MS);
  // The pulse ran out: nothing more is sent.
  sent = s.sent.size();
  m.check(now += JOG_PULSE_MS, front(SLOW_ZONE_CM - 5), false);
  m.check(now += 20, front(1), false);
  CHECK(s.sent.size() == sent);

  // Backward: the rear sensor. Slower than APPROACH_SPEED already: unchanged.
  m.drive(-PAD_MAX_SPEED, now);
  m.check(now += 20, front(1), false);
  CHECK(s.last().left_speed == -PAD_MAX_SPEED);
  m.check(now += 20, rear(SLOW_ZONE_CM - 1), false);
  CHECK(s.last().left_speed == -APPROACH_SPEED);
  m.drive(-(APPROACH_SPEED - 10), now);
  sent = s.sent.size();
  m.check(now += 20, rear(SLOW_ZONE_CM - 1), false);
  CHECK(s.sent.size() == sent && s.last().left_speed == -(APPROACH_SPEED - 10));
  // Never a fault: the pulse ends by itself.
  CHECK(m.check(now += 100000, open_road(), false) == nullptr);
}

static void test_timeouts() {
  SCENARIO("timeouts");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;

  // Missed tag: reported once, after MISSED_TAG_TIMEOUT_MS of driving.
  m.follow_edge(N("cp-01"), N("water-01"), EdgeDrive::Forward, now);
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  CHECK(same(m.check(now += 1, open_road(), false), "missed tag"));
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS, open_road(), false) == nullptr);

  // Time with the motors held off doesn't count: the flag ahead, or the
  // motor cutoff. The flag behind does.
  m.follow_edge(N("water-01"), N("cp-01"), EdgeDrive::Backward, now);
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS - 100, open_road(), false) == nullptr);
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS * 3, rear(10, true), false) == nullptr);
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS * 3, open_road(), true) == nullptr);
  CHECK(m.check(now += 50, front(10, true), false) == nullptr);
  CHECK(same(m.check(now += 50, open_road(), false), "missed tag"));

  // The next edge (a tag was read) starts the clock again.
  m.follow_edge(N("cp-01"), N("water-01"), EdgeDrive::Forward, now);
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  m.follow_edge(N("cp-01"), N("water-01"), EdgeDrive::Forward, now);
  CHECK(m.check(now += MISSED_TAG_TIMEOUT_MS - 1, open_road(), false) == nullptr);

  // Creeping has its own, longer limit.
  m.creep(now);
  CHECK(m.check(now += CREEP_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  CHECK(same(m.check(now += 1, open_road(), false), "no tag found"));
}

// NavCore -> Motion, as in nav_task.cpp.
class Robot : public NavOutput {
 public:
  Sink sink;
  Motion motion{sink};
  NavCore core{*this};
  uint32_t now = 1000;
  std::vector<RobotEventType> events;

  void event(RobotEventType type, const char*, NodeIndex, const char*) override {
    events.push_back(type);
  }
  void halt() override { motion.halt(); }
  void brake() override { motion.brake(); }
  void follow_edge(NodeIndex from, NodeIndex to, EdgeDrive drive) override {
    motion.follow_edge(from, to, drive, now);
  }
  void creep() override { motion.creep(now); }
  void elevator_arrived() override { motion.elevator_arrived(now); }
  void jog(JogDirection d) override { motion.jog(d, now); }
  void drive(int16_t speed) override { motion.drive(speed, now); }
  void start_docking() override { motion.start_docking(now); }
  void note(const char*) override {}

  void loop(uint32_t ms, const SensorData& s = open_road()) {
    now += ms;
    core.tick(now);
    const char* fault = motion.check(now, s, false);
    if (fault) core.fault(fault);
  }
  void tag(const char* node) { core.on_tag(N(node), now); }
  void navigate(const char* task_id, const char* target) {
    Command c = {};
    c.type = CommandType::Navigate;
    strncpy(c.task_id, task_id, sizeof(c.task_id) - 1);
    strncpy(c.target_node, target, sizeof(c.target_node) - 1);
    c.action_at_target = TargetAction::Water;
    core.on_command(c, now);
  }
};

static void test_with_nav_core() {
  SCENARIO("with NavCore");
  // Boot: creeps, and gives up (still initializing) if no tag turns up.
  Robot r;
  r.core.on_battery(80.0f);
  r.core.set_boot_creep(true);
  r.core.begin();
  CHECK(r.sink.last_is_drive(CREEP_SPEED));
  r.loop(CREEP_TIMEOUT_MS);
  CHECK(r.events.size() == 1 && r.events[0] == RobotEventType::Error);
  CHECK(r.core.status() == RobotStatus::Initializing);
  CHECK(r.sink.last().mode == DriveMode::Stop);
  r.tag("cp-01");
  CHECK(r.core.status() == RobotStatus::Idle);

  // Up a level: forward to the elevator, until a missed tag puts it in error.
  r.navigate("t1", "cp-11");
  CHECK(r.core.status() == RobotStatus::EnRoute && r.sink.last_is_drive(CRUISE_SPEED));
  r.loop(MISSED_TAG_TIMEOUT_MS - 20);
  r.tag("water-01");
  // cp-02 is just before the elevator at the end of level 0: the end timeout.
  r.loop(MISSED_TAG_END_TIMEOUT_MS - 20);
  CHECK(r.core.status() == RobotStatus::EnRoute);
  r.loop(20);
  CHECK(r.core.status() == RobotStatus::Error && r.sink.last().mode == DriveMode::Stop);
  CHECK(r.events.back() == RobotEventType::Error);

  // Set back on a tag: recovery, and it carries on, slowing near the elevator.
  r.tag("water-01");
  CHECK(r.events.back() == RobotEventType::Recovery);
  CHECK(r.core.status() == RobotStatus::EnRoute && r.sink.last_is_drive(CRUISE_SPEED));
  r.tag("cp-02");
  r.loop(20, front(SLOW_ZONE_CM - 1));
  CHECK(r.sink.last_is_drive(APPROACH_SPEED));
  r.tag("elev-1-L0");
  // On the elevator tag: creeps in to the wall, waits, backs off to the
  // level-1 tag and on to cp-11.
  CHECK(r.sink.last_is_drive(APPROACH_SPEED) && r.motion.stop_cm(false) == ELEVATOR_STOP_CM);
  r.loop(20, front(ELEVATOR_STOP_CM));
  CHECK(r.sink.last_is_stop(true));
  r.loop(ELEVATOR_WAIT_MS);
  CHECK(r.sink.last_is_drive(-CRUISE_SPEED) && r.core.status() == RobotStatus::EnRoute);
  r.tag("elev-1-L1");
  CHECK(r.sink.last_is_drive(-CRUISE_SPEED));
  r.tag("cp-11");
  CHECK(r.core.status() == RobotStatus::Working);

  // To the dock: backward, then backs on until the contact stops it.
  Robot d;
  d.core.on_battery(50.0f);  // below CHARGE_COMPLETE_PCT: it stays on the charger
  d.core.begin();
  d.tag("water-01");
  Command c = {};
  c.type = CommandType::ReturnToDock;
  d.core.on_command(c, d.now);
  CHECK(d.core.status() == RobotStatus::ReturningToDock);
  CHECK(d.sink.last_is_drive(-CRUISE_SPEED));
  d.tag("cp-01");
  d.tag("dock-1");
  CHECK(d.core.status() == RobotStatus::Docking && d.sink.last_is_drive(-DOCK_SPEED));
  d.loop(20, rear(3));
  d.core.on_charge_contact();
  CHECK(d.core.status() == RobotStatus::Charging && d.sink.last_is_stop(true));
  d.loop(APPROACH_TIMEOUT_MS * 2);
  CHECK(d.core.status() == RobotStatus::Charging);

  // Knocked off the charger low: backs on again, and faults when there's
  // still no contact after APPROACH_TIMEOUT_MS (a dead charger).
  d.core.on_battery(CHARGE_RESUME_PCT - 1);
  d.core.on_charge_lost(d.now);
  CHECK(d.core.status() == RobotStatus::Docking && d.sink.last_is_drive(-DOCK_SPEED));
  d.loop(APPROACH_TIMEOUT_MS - 20, rear(0));
  CHECK(d.core.status() == RobotStatus::Docking && d.sink.last_is_drive(-DOCK_SPEED));
  d.loop(40, rear(0));
  CHECK(d.core.status() == RobotStatus::Error && d.events.back() == RobotEventType::Error);
}

// The nav task's hooks read millis() after the loop's `now`: a drive that
// starts a few ms "later" than the check that follows mustn't fault.
static void test_drive_started_after_now() {
  SCENARIO("drive started after the loop's now");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;
  m.follow_edge(N("cp-01"), N("water-01"), EdgeDrive::Forward, now + 3);
  CHECK(m.check(now, open_road(), false) == nullptr);
  CHECK(m.check(now += 20, open_road(), false) == nullptr);
  m.start_docking(now + 3);
  CHECK(m.check(now, open_road(), false) == nullptr);
  CHECK(m.check(now += 20, open_road(), false) == nullptr);
  m.creep(now + 3);
  CHECK(m.check(now, open_road(), false) == nullptr);
  // ...and it still times out on schedule after that
  CHECK(m.check(now += CREEP_TIMEOUT_MS - 1, open_road(), false) == nullptr);
  CHECK(same(m.check(now += 10, open_road(), false), "no tag found"));
}

int main() {
  test_drive_started_after_now();
  test_follow_edge();
  test_slow_zone();
  test_elevator();
  test_manual_elevator();
  test_dead_sensor();
  test_docking();
  test_other_hooks();
  test_manual_slow_zone();
  test_track_ends();
  test_end_wall_assist();
  test_timeouts();
  test_with_nav_core();
  printf("motion_test: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}

#else

// Against fixtures/three_level_topology.json: elevator stops elev-1-L0/L1/L2.
static void test_two_level_ride() {
  SCENARIO("two levels in one ride");
  Sink s;
  Motion m(s);
  uint32_t now = 1000;
  // Twice the wait, then off.
  m.follow_edge(N("elev-1-L0"), N("elev-1-L2"), EdgeDrive::ElevatorBackward, now);
  m.check(now += 20, front(1), false);
  size_t sent = s.sent.size();
  CHECK(m.check(now += 2 * ELEVATOR_WAIT_MS - 1, open_road(), false) == nullptr);
  CHECK(s.sent.size() == sent);
  m.check(now += 1, open_road(), false);
  CHECK(s.last_is_drive(-CRUISE_SPEED));
}

int main() {
  test_two_level_ride();
  printf("motion_test (three levels): %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}

#endif
