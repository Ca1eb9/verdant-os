// motion.cpp
// See motion.h.

#include "motion.h"

#include <math.h>
#include <stdlib.h>

#include "../config.h"
#include "../utils/nav_helpers.h"

namespace {

// The node next to `n` the `way` it's heading on the same level, or NO_NODE
// at the end of the track.
NodeIndex beyond(NodeIndex n, Heading way) {
  for (NodeIndex i = 0; i < GRAPH_NODE_COUNT; i++) {
    Heading h;
    if (has_edge(n, i) && compute_heading(n, i, h) && h == way) return i;
  }
  return NO_NODE;
}

// The node past `to`, driving to it from `from` (NO_NODE: `to` is at an end
// of the track, or it's no level edge).
NodeIndex past(NodeIndex from, NodeIndex to) {
  Heading way;
  if (!compute_heading(from, to, way)) return NO_NODE;
  return beyond(to, way);
}

// Driving from `from` to `to`, is `to` at an end of the track, or just before
// an elevator that is (only the elevator's bay past it)?
bool toward_track_end(NodeIndex from, NodeIndex to) {
  NodeIndex next = past(from, to);
  if (next == NO_NODE) return true;
  return GRAPH_NODES[next].type == NodeType::Elevator && past(to, next) == NO_NODE;
}

}  // namespace

void Motion::halt() {
  phase_ = Phase::Idle;
  send(DriveMode::Stop, 0, 0);
}

void Motion::brake() {
  phase_ = Phase::Idle;
  send(DriveMode::Stop, 0, 0, true);
}

void Motion::jog(JogDirection direction, uint32_t now) {
  start_manual(direction == JogDirection::Backward ? -JOG_SPEED : JOG_SPEED, JOG_PULSE_MS, now);
}

void Motion::drive(int16_t speed, uint32_t now) { start_manual(speed, PAD_PULSE_MS, now); }

void Motion::follow_edge(NodeIndex from, NodeIndex to, EdgeDrive drive, uint32_t now) {
  switch (drive) {
    case EdgeDrive::Forward:
    case EdgeDrive::Backward: {
      start_driving(Phase::Driving, drive == EdgeDrive::Backward, CRUISE_SPEED, now);
      missed_tag_ms_ = toward_track_end(from, to) ? MISSED_TAG_END_TIMEOUT_MS : MISSED_TAG_TIMEOUT_MS;
      NodeType type = GRAPH_NODES[to].type;
      // Only at an end of the track: an elevator further along has no wall ahead.
      if (end_wall_assist_ && (type == NodeType::Dock || type == NodeType::Elevator) &&
          past(from, to) == NO_NODE) {
        wall_tag_ = to;
        wall_cm_ = type == NodeType::Dock ? DOCK_TAG_WALL_CM : ELEVATOR_TAG_WALL_CM;
      }
      break;
    }
    case EdgeDrive::ElevatorForward:
    case EdgeDrive::ElevatorBackward:
      exit_backward_ = drive == EdgeDrive::ElevatorBackward;
      // z is the level: the wait is per level ridden.
      ride_ms_ = ELEVATOR_WAIT_MS *
                 (uint32_t)lround(fabs(GRAPH_NODES[to].z - GRAPH_NODES[from].z));
      // Onto the platform first, the opposite way to the way off. Already
      // in place (e.g. resumed during the ride): it stops at once.
      start_driving(Phase::Entering, !exit_backward_, APPROACH_SPEED, now);
      break;
    case EdgeDrive::Turn:
      // Placeholder: the single-motor robot can't turn.
      send(DriveMode::Stop, 0, 0);
      phase_ = Phase::Failed;
      fault_ = "turn needed: not supported yet";
      break;
  }
}

bool Motion::elevator_arrived(uint32_t now) {
  if (!manual_elevator_ || phase_ != Phase::Riding) return false;
  start_driving(Phase::Driving, exit_backward_, CRUISE_SPEED, now);
  return true;
}

void Motion::creep(uint32_t now) { start_driving(Phase::Creeping, false, CREEP_SPEED, now); }

void Motion::start_docking(uint32_t now) {
  start_driving(Phase::Docking, true, DOCK_SPEED, now);
}

const char* Motion::check(uint32_t now, const SensorData& s, bool motors_killed) {
  front_cm_ = s.obstacle_front_cm;
  rear_cm_ = s.obstacle_rear_cm;
  switch (phase_) {
    case Phase::Idle:
      return nullptr;
    case Phase::Failed:
      phase_ = Phase::Idle;
      return fault_;
    case Phase::Riding:
      // manual_elevator: until elevator_arrived(), however long.
      if (!manual_elevator_ && now - ride_started_ms_ >= ride_ms_) {
        start_driving(Phase::Driving, exit_backward_, CRUISE_SPEED, now);
      }
      return nullptr;
    case Phase::Manual: {
      // Timed: the motor task stops it when the pulse ends. Until then, slow
      // down (never up) for the rest of it on reaching the slow zone.
      if ((int32_t)(manual_until_ms_ - now) <= 0) {
        phase_ = Phase::Idle;
        return nullptr;
      }
      int16_t speed = manual_speed();
      if (abs(speed) < abs(manual_sent_)) {
        manual_sent_ = speed;
        send(DriveMode::Drive, speed, manual_until_ms_ - now);
      }
      return nullptr;
    }
    case Phase::Driving:
    case Phase::Creeping:
    case Phase::Entering:
    case Phase::Docking:
      break;
  }

  float ahead_cm = backward_ ? s.obstacle_rear_cm : s.obstacle_front_cm;
  bool held = motors_killed || (backward_ ? s.obstacle_rear_stop : s.obstacle_front_stop);
  // The nav task starts drives with a fresh millis(), so a drive started this
  // loop can be a few ms ahead of `now`: counting that would wrap to ~49 days
  // of driving and fault at once. Wait for the clock to catch up instead.
  // Creeping in on a dead sensor never reaches the wall, and its held flag
  // (OBSTACLE_FAILSAFE) would stop the clock for good: that time counts, so
  // the robot faults instead of sitting there.
  bool blind = phase_ == Phase::Entering && !(backward_ ? s.tof_rear_ok : s.tof_front_ok);
  int32_t elapsed = (int32_t)(now - last_check_ms_);
  if (elapsed > 0) {
    if (!held || blind) driven_ms_ += (uint32_t)elapsed;
    last_check_ms_ = now;
  }

  if (approaching()) {
    bool entering = phase_ == Phase::Entering;
    if (entering && !isnan(ahead_cm) && ahead_cm <= ELEVATOR_STOP_CM) {
      // Already at APPROACH_SPEED, and easing off would roll into the wall.
      send(DriveMode::Stop, 0, 0, true);
      phase_ = Phase::Riding;
      ride_started_ms_ = now;
      return nullptr;
    }
    if (driven_ms_ < APPROACH_TIMEOUT_MS) return nullptr;
    phase_ = Phase::Idle;
    // Halts it too (NavCore::fault), which matters with OBSTACLE_FAILSAFE off.
    if (blind) return backward_ ? "rear distance sensor not working" : "front distance sensor not working";
    return entering ? "couldn't get onto the elevator" : "couldn't get onto the dock";
  }

  // The end wall read where it is from the tag, then closer: the tag was
  // passed unread. Only a wall seen coming through that window counts, not
  // something that turns up close.
  if (phase_ == Phase::Driving && wall_tag_ != NO_NODE && !isnan(ahead_cm)) {
    if (fabsf(ahead_cm - wall_cm_) <= END_WALL_TOLERANCE_CM) {
      wall_seen_ = true;
    } else if (wall_seen_ && ahead_cm < wall_cm_) {
      wall_tag_found_ = wall_tag_;
      wall_tag_ = NO_NODE;
      return nullptr;
    }
  }

  if (phase_ == Phase::Driving && !slowed_ && !isnan(ahead_cm) && ahead_cm < SLOW_ZONE_CM) {
    slowed_ = true;
    send(DriveMode::Drive, backward_ ? -APPROACH_SPEED : APPROACH_SPEED, 0);
  }
  bool creeping = phase_ == Phase::Creeping;
  if (driven_ms_ < (creeping ? CREEP_TIMEOUT_MS : missed_tag_ms_)) return nullptr;
  phase_ = Phase::Idle;
  return creeping ? "no tag found" : "missed tag";
}

void Motion::start_manual(int16_t speed, uint32_t pulse_ms, uint32_t now) {
  phase_ = Phase::Manual;
  backward_ = speed < 0;
  manual_asked_ = speed;
  manual_until_ms_ = now + pulse_ms;
  manual_sent_ = manual_speed();
  send(DriveMode::Drive, manual_sent_, pulse_ms);
}

int16_t Motion::manual_speed() const {
  float ahead_cm = backward_ ? rear_cm_ : front_cm_;
  if (isnan(ahead_cm) || ahead_cm >= SLOW_ZONE_CM || abs(manual_asked_) <= APPROACH_SPEED) {
    return manual_asked_;
  }
  return backward_ ? -APPROACH_SPEED : APPROACH_SPEED;
}

NodeIndex Motion::take_wall_tag() {
  NodeIndex n = wall_tag_found_;
  wall_tag_found_ = NO_NODE;
  return n;
}

float Motion::stop_cm(bool rear) const {
  if (!approaching() || rear != backward_) return OBSTACLE_STOP_CM;
  return phase_ == Phase::Entering ? ELEVATOR_STOP_CM : NAN;
}

void Motion::send(DriveMode mode, int16_t speed, uint32_t duration_ms, bool brake) {
  DriveCommand c = {};
  c.seq = ++seq_;
  c.mode = mode;
  c.left_speed = speed;
  c.right_speed = speed;
  c.duration_ms = duration_ms;
  c.brake = brake;
  sink_.send(c);
}

void Motion::start_driving(Phase phase, bool backward, int16_t speed, uint32_t now) {
  send(DriveMode::Drive, backward ? -speed : speed, 0);
  phase_ = phase;
  backward_ = backward;
  slowed_ = false;
  missed_tag_ms_ = MISSED_TAG_TIMEOUT_MS;  // follow_edge() sets an edge's own
  wall_tag_ = NO_NODE;
  wall_seen_ = false;
  wall_tag_found_ = NO_NODE;
  driven_ms_ = 0;
  last_check_ms_ = now;
}
