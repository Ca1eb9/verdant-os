// nav_core.cpp
// See nav_core.h. The simulator (farm-controller/simulator) implements the
// same behaviour and is the reference when in doubt.

#include "nav_core.h"

#include <stdio.h>
#include <string.h>

#include "../comms/comms_json.h"
#include "../config.h"
#include "../utils/nav_helpers.h"

namespace {

// A passive elevator only carries the robot down from its top level: a route
// that rides it any other way (up, or boarding below the top) would drive the
// robot at an empty shaft. The orchestrator refuses such tasks too, but the
// robot re-plans on its own: after manual control or a stop (it may have been
// carried to another level), recovering from an error, and after charging.
constexpr const char* PASSIVE_ELEVATOR_REFUSAL = "needs the elevator to go up (passive elevator)";

bool passive_elevator_refuses(const NodeIndex* path, uint8_t len) {
  return GRAPH_PASSIVE_ELEVATOR && needs_active_elevator(path, len);
}

bool is_dock_trip(RobotStatus s) {
  return s == RobotStatus::ReturningToDock || s == RobotStatus::Docking ||
         s == RobotStatus::Charging;
}

bool is_on_task(RobotStatus s) { return s == RobotStatus::EnRoute || s == RobotStatus::Working; }

// An elevator move: no x/y change.
bool is_elevator_edge(NodeIndex from, NodeIndex to) {
  Heading h;
  return !compute_heading(from, to, h);
}

uint32_t default_duration_ms(TargetAction a) {
  switch (a) {
    case TargetAction::Water: return DEFAULT_WATER_MS;
    case TargetAction::Grow: return DEFAULT_GROW_MS;
    case TargetAction::Harvest: return DEFAULT_HARVEST_MS;
    default: return DEFAULT_IDLE_MS;
  }
}

template <size_t N>
void copy_id(char (&dst)[N], const char* src) {
  strncpy(dst, src, N - 1);
  dst[N - 1] = '\0';
}

}  // namespace

NavCore::NavCore(NavOutput& out) : out_(out) {
  ctx_.current.target = NO_NODE;
  ctx_.kept.target = NO_NODE;
}

// ---- State ----------------------------------------------------------------------

const char* NavCore::reported_task_id() const {
  if (has_task()) return ctx_.current.task_id;
  if (ctx_.kept.target != NO_NODE) return ctx_.kept.task_id;
  return "";
}

void NavCore::snapshot(TelemetryMsg& t) const {
  t.status = status_;
  copy_id(t.current_node, node_ == NO_NODE ? "" : GRAPH_NODES[node_].id);
  copy_id(t.task_id, reported_task_id());
  copy_id(t.last_completed_task_id, ctx_.last_completed_task_id);
  t.heading_known = true;
  t.heading = ROBOT_HEADING;
}

// ---- Inputs ----------------------------------------------------------------------

void NavCore::begin() {
  status_ = RobotStatus::Initializing;
  if (boot_creep_) out_.creep();
}

void NavCore::on_battery(float battery_pct) { battery_pct_ = battery_pct; }

void NavCore::on_command(const Command& cmd, uint32_t now) {
  // No position yet (initializing, or stopped or driven by hand before the
  // first tag): no path can be planned, and the orchestrator never gives
  // work to a robot without a node. Stop and resume still work, and so does
  // driving by hand, e.g. onto a tag, or off the farm where there's none.
  if (node_ == NO_NODE) {
    bool allowed = cmd.type == CommandType::Stop || cmd.type == CommandType::Resume ||
                   cmd.type == CommandType::Jog || cmd.type == CommandType::Drive ||
                   cmd.type == CommandType::ChargeComplete;  // a bench charge needs no node
    if (!allowed) {
      out_.note("ignored: no position yet (no tag read)");
      return;
    }
  }
  switch (cmd.type) {
    case CommandType::Navigate: navigate(cmd, now); break;
    case CommandType::Stop: stop(now); break;
    case CommandType::Resume: resume(now); break;
    case CommandType::ReturnToDock: return_to_dock(cmd.task_id, now); break;
    case CommandType::Cancel: cancel(cmd.task_id); break;
    case CommandType::Jog: jog(cmd.direction, cmd.source == CommandSource::Controller, now); break;
    case CommandType::ConnectController:
    case CommandType::DisconnectController: break;  // comms hands them to the pad task
    case CommandType::Drive: drive(cmd.speed, now); break;
    case CommandType::ChargeComplete: end_charge(now); break;
    case CommandType::ElevatorArrived:
      // Only a robot following its path rides the elevator.
      if (status_ == RobotStatus::EnRoute || status_ == RobotStatus::ReturningToDock) {
        out_.elevator_arrived();
      } else {
        out_.note("ignored: elevator_arrived while not riding the elevator");
      }
      break;
  }
}

void NavCore::on_tag(NodeIndex node, uint32_t now) {
  if (node == NO_NODE) {
    out_.note("ignored: tag isn't in the graph");
    return;
  }
  // Not on a re-read of the same tag (e.g. during the ride), nor on the tag
  // it drives off onto after a ride: by then reversing_ is already the way
  // off, and the elevator is behind it.
  bool rode_here = node_ != NO_NODE && GRAPH_NODES[node_].type == NodeType::Elevator;
  if (node != node_ && !rode_here && GRAPH_NODES[node].type == NodeType::Elevator) {
    elevator_exit_backward_ = !reversing_;
  }
  node_ = node;

  switch (status_) {
    case RobotStatus::Initializing:
      out_.halt();
      status_ = RobotStatus::Idle;
      break;
    case RobotStatus::Error:
      // Passed its target twice: another tag read (often the one it stopped
      // on, read again) would only send it back past it. An operator clears it.
      if (passed_twice_) {
        out_.note("ignored: passed the target twice, waiting for an operator");
        break;
      }
      emit(RobotEventType::Recovery, "known tag read");
      continue_from(error_from_, now);
      break;
    case RobotStatus::EnRoute:
    case RobotStatus::ReturningToDock: {
      // Usually the next node on the path. A tag further along means one was
      // missed; any other tag means the robot left its path: re-plan.
      for (uint8_t i = ctx_.path_index + 1; i < ctx_.path_len; i++) {
        if (ctx_.path[i] == node) {
          ctx_.path_index = i;
          follow_path(now);
          return;
        }
      }
      // Off the path (not a re-read of the tag it's leaving): past a missed
      // target, say. Again in the same trip is the target missed on the way
      // back too: stop rather than drive back and forth past it.
      NodeIndex goal = ctx_.path[ctx_.path_len - 1];
      if (node != ctx_.path[ctx_.path_index] && ++trip_replans_ > TRIP_REPLANS_MAX) {
        char details[EVENT_DETAILS_LEN];
        snprintf(details, sizeof(details), "missed tag: passed %s again", GRAPH_NODES[goal].id);
        fault(details);
        passed_twice_ = true;
        return;
      }
      Plan plan = set_path(goal);
      if (plan == Plan::Ok) {
        follow_path(now);
      } else {
        go_idle(plan == Plan::PassiveElevator ? PASSIVE_ELEVATOR_REFUSAL : "can't follow the path");
      }
      break;
    }
    case RobotStatus::Manual:
    case RobotStatus::Stopped:
      // Moved by hand (driven, or pushed while stopped): position updated.
      // A task with nothing to do at its target is done once the robot is
      // on it, however it got there: else leaving manual or the stop would
      // drive it back to a tag it already reached.
      if (has_task() && !ctx_.dock_task && node == ctx_.current.target &&
          ctx_.current.duration_ms == 0) {
        reach_by_hand();
      }
      break;
    default:
      break;  // moved by hand while not driving: position updated
  }
}

void NavCore::tick(uint32_t now) {
  // A new watch each time it starts charging (docked, or resumed on the charger)
  if (status_ != RobotStatus::Charging) charge_watched_ = false;
  switch (status_) {
    case RobotStatus::Working:
      if (now - ctx_.action_started_ms >= ctx_.current.duration_ms) complete_task();
      break;
    case RobotStatus::Manual:
      // hand_elevator: on the elevator, it waits to be driven off however long
      if (hand_elevator_ && node_ != NO_NODE && GRAPH_NODES[node_].type == NodeType::Elevator) break;
      if (now - last_manual_input_ms_ >= MANUAL_TIMEOUT_MS) {
        exit_manual(true, now);
      }
      break;
    case RobotStatus::Charging:
      if (!isnan(battery_pct_) && battery_pct_ >= CHARGE_COMPLETE_PCT) {
        char details[EVENT_DETAILS_LEN];
        snprintf(details, sizeof(details), "%.1f%%", battery_pct_);
        finish_charging(details, now);
        break;
      }
      watch_charge(now);
      break;
    default:
      break;
  }
}

void NavCore::on_charge_contact() {
  // Bench test: a charger plugged into the pads of a robot that isn't moving
  // on its own, or is still looking for its first tag (the search stops).
  // Stopped keeps its paused task and latch for afterwards.
  if (charge_sense_always_ && (status_ == RobotStatus::Idle || status_ == RobotStatus::Stopped ||
                               status_ == RobotStatus::Initializing)) {
    out_.halt();
    emit(RobotEventType::DockConnected, "charge_sense_always: charging off the dock");
    bench_charge_ = true;
    bench_from_ = status_;
    // A stop or manual control while charging overwrites the paused status
    bench_had_paused_ = ctx_.has_paused_status;
    bench_paused_ = ctx_.paused_status;
    bench_paused_at_ms_ = ctx_.paused_at_ms;
    status_ = RobotStatus::Charging;
    return;
  }
  if (status_ != RobotStatus::Docking) {
    out_.note("ignored: charge contact while not docking");
    return;
  }
  bench_charge_ = false;
  out_.brake();
  emit(RobotEventType::DockConnected);
  // A dock task is done once connected; a kept task waits for the charge.
  if (ctx_.dock_task) {
    emit(RobotEventType::TaskComplete, "docked");
    copy_id(ctx_.last_completed_task_id, ctx_.current.task_id);
    clear_task(ctx_.current);
    ctx_.dock_task = false;
  }
  status_ = RobotStatus::Charging;
}

void NavCore::on_charge_lost(uint32_t now) {
  if (status_ != RobotStatus::Charging) {
    out_.note("ignored: charge contact lost while not charging");
    return;
  }
  if (!isnan(battery_pct_) && battery_pct_ >= CHARGE_RESUME_PCT) {
    char details[EVENT_DETAILS_LEN];
    snprintf(details, sizeof(details), "%.1f%%, knocked off the charger", battery_pct_);
    finish_charging(details, now);
    return;
  }
  // Bench test: unplugging the charger mustn't drive the motor.
  if (charge_sense_always_) {
    finish_charging("charge contact lost, charge_sense_always: not backing on", now);
    return;
  }
  // Slowly, until the contact closes again. None within APPROACH_TIMEOUT_MS is
  // a fault (nav/motion): something it can't fix, such as a dead charger.
  out_.note("charge contact lost: backing onto the dock again");
  redock();
}

void NavCore::watch_charge(uint32_t now) {
  if (isnan(battery_pct_)) return;
  if (!charge_watched_) {
    charge_watched_ = true;
    charge_stall_reported_ = false;
    charge_best_pct_ = battery_pct_;
    charge_best_ms_ = now;
    return;
  }
  if (battery_pct_ >= charge_best_pct_ + CHARGE_STALL_RISE_PCT) {
    charge_best_pct_ = battery_pct_;
    charge_best_ms_ = now;
    return;
  }
  if (now - charge_best_ms_ < CHARGE_STALL_MS) return;
  char details[EVENT_DETAILS_LEN];
  snprintf(details, sizeof(details), "%.1f%%, no rise in %lu min", battery_pct_,
           (unsigned long)(CHARGE_STALL_MS / 60000));
  // Once per charge; below CHARGE_RESUME_PCT it stays on and keeps watching.
  if (!charge_stall_reported_) {
    charge_stall_reported_ = true;
    emit(RobotEventType::ChargeStalled, details);
  }
  // Enough to work on: off the charger, as when knocked off it.
  if (battery_pct_ >= CHARGE_RESUME_PCT) finish_charging(details, now);
}

void NavCore::end_charge(uint32_t now) {
  if (!is_dock_trip(status_)) {
    out_.note("ignored: charge_complete while not on a dock trip");
    return;
  }
  // A dock task was the trip itself: done, as on docking.
  if (ctx_.dock_task) {
    emit(RobotEventType::TaskComplete, "charging ended by operator");
    copy_id(ctx_.last_completed_task_id, ctx_.current.task_id);
    clear_task(ctx_.current);
    ctx_.dock_task = false;
  }
  char details[EVENT_DETAILS_LEN];
  if (isnan(battery_pct_)) snprintf(details, sizeof(details), "ended by operator");
  else snprintf(details, sizeof(details), "%.1f%%, ended by operator", battery_pct_);
  finish_charging(details, now);
}

void NavCore::finish_charging(const char* details, uint32_t now) {
  charges_completed_++;
  emit(RobotEventType::ChargeComplete, details);
  if (bench_charge_) {
    bench_charge_ = false;
    out_.halt();
    if (bench_from_ == RobotStatus::Stopped) {
      ctx_.has_paused_status = bench_had_paused_;
      ctx_.paused_status = bench_paused_;
      ctx_.paused_at_ms = bench_paused_at_ms_;
    }
    // A resume while charging released the stop: carry on as it says.
    if (bench_from_ == RobotStatus::Stopped && !ctx_.stop_latched) {
      resume_paused(now);
    } else if (bench_from_ == RobotStatus::Initializing) {
      // Placed by a tag read meanwhile; else halted, as it never drives off a
      // bench on its own: resume starts the search again.
      if (node_ != NO_NODE) go_idle("");
      else status_ = RobotStatus::Initializing;
    } else {
      status_ = bench_from_;
    }
    return;
  }
  // A stop that came in before or during the dock trip still holds.
  if (ctx_.stop_latched) {
    ctx_.has_paused_status = false;
    out_.halt();
    status_ = RobotStatus::Stopped;
  } else if (ctx_.kept.target != NO_NODE) {
    resume_kept(now);
  } else {
    go_idle("");
  }
}

void NavCore::fault(const char* details) {
  // Couldn't find a tag after boot: stop looking, but with no node it can
  // only report initializing. A tag read still brings it to idle.
  if (status_ == RobotStatus::Initializing) {
    emit(RobotEventType::Error, details);
    out_.halt();
    return;
  }
  if (status_ == RobotStatus::Error || status_ == RobotStatus::Stopped ||
      status_ == RobotStatus::Manual) {
    out_.note("ignored: fault while not driving on its own");
    return;
  }
  error_from_ = status_;
  passed_twice_ = false;
  emit(RobotEventType::Error, details);
  out_.halt();
  status_ = RobotStatus::Error;
}

bool NavCore::survival_return(const char* details, uint32_t now) {
  // A stop beats it: an operator stopped the robot on purpose. So does an
  // operator driving it by hand.
  if (status_ == RobotStatus::Initializing || status_ == RobotStatus::Stopped ||
      status_ == RobotStatus::Manual || is_dock_trip(status_)) {
    return false;
  }
  emit(RobotEventType::BatteryCritical, details);
  return_to_dock("", now);
  return true;
}

// ---- Commands ----------------------------------------------------------------------

void NavCore::navigate(const Command& cmd, uint32_t now) {
  const char* id = cmd.task_id;
  // A redelivered command: the task is in hand or already done.
  if (id[0] && (strcmp(id, reported_task_id()) == 0 ||
                strcmp(id, ctx_.last_completed_task_id) == 0)) {
    out_.note("ignored: duplicate navigate");
    return;
  }
  NodeIndex goal = node_by_id(cmd.target_node);
  char details[EVENT_DETAILS_LEN];
  if (goal == NO_NODE) {
    snprintf(details, sizeof(details), "unknown target %s", cmd.target_node);
    emit_for(RobotEventType::TaskFailed, id, details);
    return;
  }
  // The robot only passes through an elevator: stopping on its tag leaves it
  // off the platform, with nothing to drive it back on.
  if (GRAPH_NODES[goal].type == NodeType::Elevator) {
    snprintf(details, sizeof(details), "%s is an elevator, not a target", cmd.target_node);
    emit_for(RobotEventType::TaskFailed, id, details);
    return;
  }
  NodeIndex path[MAX_PATH_LEN];
  uint8_t len = command_path(cmd, goal, path);
  if (!len) len = dijkstra(node_, goal, path, MAX_PATH_LEN);
  if (!len) {
    snprintf(details, sizeof(details), "no path to %s", cmd.target_node);
    emit_for(RobotEventType::TaskFailed, id, details);
    return;
  }
  if (passive_elevator_refuses(path, len)) {
    snprintf(details, sizeof(details), "%s %s", cmd.target_node, PASSIVE_ELEVATOR_REFUSAL);
    emit_for(RobotEventType::TaskFailed, id, details);
    return;
  }

  // A new task leaves error (also one stopped or driven by hand meanwhile):
  // the Pi resolves its error alert on recovery.
  if (paused_or_current() == RobotStatus::Error) emit(RobotEventType::Recovery, "new task");
  // Replaces everything: task, kept task, paused status, stop latch, manual,
  // a bench charge.
  bench_charge_ = false;
  clear_task(ctx_.kept);
  ctx_.dock_task = false;
  ctx_.has_paused_status = false;
  ctx_.stop_latched = false;
  copy_id(ctx_.current.task_id, id);
  ctx_.current.target = goal;
  ctx_.current.action =
      cmd.action_at_target == TargetAction::None ? TargetAction::Idle : cmd.action_at_target;
  ctx_.current.duration_ms =
      cmd.has_duration ? cmd.duration_ms : default_duration_ms(ctx_.current.action);
  memcpy(ctx_.path, path, len * sizeof(NodeIndex));
  ctx_.path_len = len;
  ctx_.path_index = 0;
  trip_replans_ = 0;
  status_ = RobotStatus::EnRoute;
  follow_path(now);
}

void NavCore::stop(uint32_t now) {
  if (status_ == RobotStatus::Stopped) {
    out_.note("ignored: already stopped");
    return;
  }
  RobotStatus from = status_;
  if (from == RobotStatus::Manual) {
    // Stop ends the manual session and pauses what manual interrupted.
    from = manual_from_;
  }
  ctx_.stop_latched = true;
  out_.halt();
  // Manual from a stop: that stop's paused status still applies.
  if (from != RobotStatus::Stopped) {
    ctx_.has_paused_status = true;
    ctx_.paused_status = from;
    ctx_.paused_at_ms = now;
  }
  status_ = RobotStatus::Stopped;
}

void NavCore::resume(uint32_t now) {
  if (status_ == RobotStatus::Manual) {
    exit_manual(false, now);
    return;
  }
  // Halted while initializing (after manual control, or after the search
  // timed out): look for a tag again.
  if (status_ == RobotStatus::Initializing) {
    if (boot_creep_) out_.creep();
    else out_.note("ignored: BOOT_CREEP is off, waiting for a tag");
    return;
  }
  if (!ctx_.stop_latched) {
    out_.note("ignored: resume without a stop");
    return;
  }
  ctx_.stop_latched = false;
  // Latched through a dock trip: it now carries on after charging.
  if (status_ != RobotStatus::Stopped) return;
  resume_paused(now);
}

void NavCore::return_to_dock(const char* dock_task_id, uint32_t now) {
  // A bench charge isn't a trip to the dock: the robot can still go there.
  if (!bench_charge_ && (is_dock_trip(status_) || is_dock_trip(paused_or_current()))) {
    out_.note("ignored: already on a dock trip");
    return;
  }
  NodeIndex path[MAX_PATH_LEN];
  uint8_t len = node_ == GRAPH_DOCK ? 1 : dijkstra(node_, GRAPH_DOCK, path, MAX_PATH_LEN);
  const char* why = !len                                         ? "no path to the dock"
                    : node_ != GRAPH_DOCK && passive_elevator_refuses(path, len)
                        ? "the dock needs the elevator to go up (passive elevator)"
                        : nullptr;
  if (why) {
    if (!has_task() && dock_task_id[0]) {
      emit_for(RobotEventType::TaskFailed, dock_task_id, why);
    } else {
      out_.note(why);
    }
    return;
  }

  if (has_task() && !ctx_.dock_task) {
    // Carried on after charging; telemetry keeps reporting it.
    ctx_.kept = ctx_.current;
    clear_task(ctx_.current);
  } else if (!has_task() && ctx_.kept.target == NO_NODE && dock_task_id[0]) {
    copy_id(ctx_.current.task_id, dock_task_id);
    ctx_.current.target = GRAPH_DOCK;
    ctx_.current.action = TargetAction::Charge;
    ctx_.current.duration_ms = 0;
    ctx_.dock_task = true;
  }
  if (paused_or_current() == RobotStatus::Error) emit(RobotEventType::Recovery, "sent to the dock");
  // The stop latch stays: after charging the robot reports stopped.
  ctx_.has_paused_status = false;
  bench_charge_ = false;
  go_to_dock(now);
}

void NavCore::cancel(const char* task_id) {
  if (!task_id[0]) return;
  // A kept task: the dock trip carries on, so the robot still charges.
  if (ctx_.kept.target != NO_NODE && strcmp(ctx_.kept.task_id, task_id) == 0) {
    clear_task(ctx_.kept);
  }
  if (!has_task() || strcmp(ctx_.current.task_id, task_id) != 0) return;

  bool was_dock_task = ctx_.dock_task;
  clear_task(ctx_.current);
  ctx_.dock_task = false;

  RobotStatus doing = paused_or_current();
  bool driving_for_it =
      is_on_task(doing) || (was_dock_task && (doing == RobotStatus::ReturningToDock ||
                                              doing == RobotStatus::Docking));
  if (!driving_for_it) return;  // e.g. error: stays there, with no task
  if (status_ == RobotStatus::Stopped) {
    ctx_.paused_status = RobotStatus::Idle;  // resume goes to idle
  } else if (status_ == RobotStatus::Manual) {
    manual_from_ = RobotStatus::Idle;
  } else {
    out_.halt();
    status_ = RobotStatus::Idle;
  }
}

void NavCore::jog(JogDirection direction, bool controller, uint32_t now) {
  if (!take_manual(controller, now)) return;
  reversing_ = direction == JogDirection::Backward;
  out_.jog(direction);
}

void NavCore::drive(int16_t speed, uint32_t now) {
  // Only the controller sends it.
  if (!take_manual(true, now)) return;
  reversing_ = speed < 0;
  out_.drive(speed);
}

bool NavCore::take_manual(bool controller, uint32_t now) {
  switch (status_) {
    case RobotStatus::Idle:
    case RobotStatus::EnRoute:
    case RobotStatus::Working:
    case RobotStatus::Stopped:
    case RobotStatus::Error:
    case RobotStatus::Manual:
      break;
    case RobotStatus::ReturningToDock:
    case RobotStatus::Docking:
    case RobotStatus::Charging:
      // The controller's operator is at the robot: it overrides a dock
      // trip too. Leaving manual picks the trip back up.
      if (controller) break;
      out_.note("ignored: jog not allowed on a dock trip");
      return false;
    case RobotStatus::Initializing:
      // Looking for its first tag, or given up: it can still be driven,
      // e.g. onto a tag, or on a bench away from the farm's tags.
      break;
    default:
      out_.note("ignored: jog not allowed now");
      return false;
  }
  if (BATTERY_FAILSAFE && !isnan(battery_pct_) && battery_pct_ <= BATTERY_CUTOFF_PCT) {
    out_.note("ignored: battery below the motor cutoff");
    return false;
  }
  if (status_ != RobotStatus::Manual) {
    manual_from_ = status_;
    status_ = RobotStatus::Manual;
  }
  last_manual_input_ms_ = now;
  return true;
}

// ---- Transitions ----------------------------------------------------------------------

void NavCore::emit(RobotEventType type, const char* details) {
  out_.event(type, reported_task_id(), node_, details);
}

void NavCore::emit_for(RobotEventType type, const char* task_id, const char* details) {
  out_.event(type, task_id, node_, details);
}

RobotStatus NavCore::paused_or_current() const {
  if (status_ == RobotStatus::Stopped && ctx_.has_paused_status) return ctx_.paused_status;
  if (status_ == RobotStatus::Manual) return manual_from_;
  return status_;
}

void NavCore::clear_task(TaskSpec& t) {
  t = TaskSpec{};
  t.target = NO_NODE;
}

uint8_t NavCore::command_path(const Command& cmd, NodeIndex goal, NodeIndex* out) const {
  // The orchestrator plans from where it last saw the robot; follow its path
  // from the robot's current node on. Anything inconsistent: plan on board.
  uint8_t len = 0;
  bool started = false;
  for (uint8_t i = 0; i < cmd.path_len; i++) {
    NodeIndex n = node_by_id(cmd.path[i]);
    if (n == NO_NODE) return 0;
    if (!started && n != node_) continue;
    if (started && !has_edge(out[len - 1], n)) return 0;
    started = true;
    out[len++] = n;
  }
  return len && out[len - 1] == goal ? len : 0;
}

NavCore::Plan NavCore::set_path(NodeIndex goal) {
  NodeIndex path[MAX_PATH_LEN];
  uint8_t len = dijkstra(node_, goal, path, MAX_PATH_LEN);
  if (!len) return Plan::NoPath;
  if (passive_elevator_refuses(path, len)) return Plan::PassiveElevator;
  memcpy(ctx_.path, path, len * sizeof(NodeIndex));
  ctx_.path_len = len;
  ctx_.path_index = 0;
  return Plan::Ok;
}

void NavCore::follow_path(uint32_t now) {
  if (ctx_.path_index + 1 >= ctx_.path_len) {
    arrive(now);
    return;
  }
  NodeIndex from = ctx_.path[ctx_.path_index];
  uint8_t last = ctx_.path_index + 1;
  // One ride over several levels: it drives off only at the last one.
  if (is_elevator_edge(from, ctx_.path[last])) {
    while (last + 1 < ctx_.path_len && is_elevator_edge(ctx_.path[last], ctx_.path[last + 1])) {
      last++;
    }
  }
  NodeIndex to = ctx_.path[last];
  // hand_elevator: an operator drives it onto and off the elevator. It waits
  // here, status and task kept, until manual control moves it on.
  if (hand_elevator_ &&
      (GRAPH_NODES[from].type == NodeType::Elevator || GRAPH_NODES[to].type == NodeType::Elevator)) {
    out_.halt();
    char note[EVENT_DETAILS_LEN];
    bool on = GRAPH_NODES[from].type == NodeType::Elevator;
    bool ride = on && GRAPH_NODES[to].type == NodeType::Elevator;
    snprintf(note, sizeof(note), "waiting at %s: %s by hand", GRAPH_NODES[from].id,
             ride ? "ride the elevator down, then drive it off" : on ? "drive it off the elevator" : "drive it onto the elevator");
    out_.note(note);
    return;
  }
  EdgeDrive drive = edge_drive(from, to);
  if (drive != EdgeDrive::Turn) {
    reversing_ = drive == EdgeDrive::Backward || drive == EdgeDrive::ElevatorBackward;
  }
  out_.follow_edge(from, to, drive);
}

EdgeDrive NavCore::edge_drive(NodeIndex from, NodeIndex to) const {
  Heading travel;
  if (!compute_heading(from, to, travel)) {
    return elevator_exit_backward_ ? EdgeDrive::ElevatorBackward : EdgeDrive::ElevatorForward;
  }
  if (travel == ROBOT_HEADING) return EdgeDrive::Forward;
  return compute_turn(ROBOT_HEADING, travel) == Turn::UTurn ? EdgeDrive::Backward
                                                             : EdgeDrive::Turn;
}

void NavCore::arrive(uint32_t now) {
  out_.halt();
  if (status_ == RobotStatus::ReturningToDock) {
    emit(RobotEventType::Arrived, "at the dock");
    redock();
    return;
  }
  char details[EVENT_DETAILS_LEN];
  snprintf(details, sizeof(details), "at %s", GRAPH_NODES[node_].id);
  emit(RobotEventType::Arrived, details);
  snprintf(details, sizeof(details), "%s for %lu s", to_wire(ctx_.current.action),
           (unsigned long)(ctx_.current.duration_ms / 1000));
  emit(RobotEventType::TaskStarted, details);
  ctx_.action_started_ms = now;
  status_ = RobotStatus::Working;
  // With no duration, the task is done right after it starts.
  if (ctx_.current.duration_ms == 0) complete_task();
}

void NavCore::redock() {
  status_ = RobotStatus::Docking;
  out_.start_docking();
}

void NavCore::reach_by_hand() {
  char details[EVENT_DETAILS_LEN];
  snprintf(details, sizeof(details), "%s at %s, by hand", to_wire(ctx_.current.action),
           GRAPH_NODES[node_].id);
  emit(RobotEventType::TaskComplete, details);
  if (ctx_.current.task_id[0]) copy_id(ctx_.last_completed_task_id, ctx_.current.task_id);
  clear_task(ctx_.current);
}

void NavCore::complete_task() {
  char details[EVENT_DETAILS_LEN];
  snprintf(details, sizeof(details), "%s at %s", to_wire(ctx_.current.action),
           GRAPH_NODES[node_].id);
  emit(RobotEventType::TaskComplete, details);
  // A navigate without a task_id has nothing to report: keep the last one.
  if (ctx_.current.task_id[0]) copy_id(ctx_.last_completed_task_id, ctx_.current.task_id);
  clear_task(ctx_.current);
  go_idle("");
}

void NavCore::go_to_task(uint32_t now) {
  trip_replans_ = 0;
  Plan plan = set_path(ctx_.current.target);
  if (plan != Plan::Ok) {
    go_idle(plan == Plan::PassiveElevator ? PASSIVE_ELEVATOR_REFUSAL : "target unreachable");
    return;
  }
  status_ = RobotStatus::EnRoute;
  follow_path(now);
}

void NavCore::go_to_dock(uint32_t now) {
  if (node_ == GRAPH_DOCK) {
    // Already there but not charging: run the dock sequence again.
    out_.halt();
    redock();
    return;
  }
  trip_replans_ = 0;
  Plan plan = set_path(GRAPH_DOCK);
  if (plan != Plan::Ok) {
    go_idle(plan == Plan::PassiveElevator ? PASSIVE_ELEVATOR_REFUSAL : "no path to the dock");
    return;
  }
  status_ = RobotStatus::ReturningToDock;
  follow_path(now);
}

void NavCore::resume_kept(uint32_t now) {
  ctx_.current = ctx_.kept;
  clear_task(ctx_.kept);
  ctx_.dock_task = false;
  go_to_task(now);
}

void NavCore::resume_paused(uint32_t now) {
  bool had = ctx_.has_paused_status;
  RobotStatus paused = ctx_.paused_status;
  ctx_.has_paused_status = false;

  // Stopped at the dock after charging: continue the kept task, if any.
  if (!had) {
    if (ctx_.kept.target != NO_NODE) resume_kept(now);
    else go_idle("");
    return;
  }
  // Still at its target: keep working for the remaining time.
  if (paused == RobotStatus::Working && has_task() && node_ == ctx_.current.target) {
    ctx_.action_started_ms += now - ctx_.paused_at_ms;
    status_ = RobotStatus::Working;
    return;
  }
  // Still on the charger.
  if (paused == RobotStatus::Charging && node_ == GRAPH_DOCK) {
    status_ = RobotStatus::Charging;
    return;
  }
  continue_from(paused, now);
}

// Picks an interrupted activity back up from the current node, re-planning
// since the robot may have moved.
void NavCore::continue_from(RobotStatus from, uint32_t now) {
  switch (from) {
    case RobotStatus::Initializing:
      // A tag read meanwhile (stopped, or driven by hand) placed it.
      if (node_ != NO_NODE) {
        go_idle("");
        return;
      }
      status_ = RobotStatus::Initializing;
      if (boot_creep_) out_.creep();
      else out_.halt();
      return;
    case RobotStatus::Charging:
      // A bench charge (stopped or driven by hand meanwhile) stays where it is;
      // with the charger gone, on_charge_lost() ends it.
      if (bench_charge_) {
        out_.halt();
        status_ = RobotStatus::Charging;
        return;
      }
      go_to_dock(now);
      return;
    case RobotStatus::ReturningToDock:
    case RobotStatus::Docking:
      go_to_dock(now);
      return;
    case RobotStatus::Stopped:
      out_.halt();
      status_ = RobotStatus::Stopped;
      return;
    case RobotStatus::Error:
      out_.halt();
      status_ = RobotStatus::Error;
      return;
    default:
      // A working robot restarts its action on arrival.
      if (has_task()) go_to_task(now);
      else if (ctx_.kept.target != NO_NODE) resume_kept(now);
      else go_idle("");
      return;
  }
}

// idle never holds a task: anything still held has failed.
void NavCore::go_idle(const char* details) {
  if (has_task()) {
    emit_for(RobotEventType::TaskFailed, ctx_.current.task_id, details);
    clear_task(ctx_.current);
  }
  if (ctx_.kept.target != NO_NODE) {
    emit_for(RobotEventType::TaskFailed, ctx_.kept.task_id, details);
    clear_task(ctx_.kept);
  }
  ctx_.dock_task = false;
  out_.halt();
  status_ = RobotStatus::Idle;
}

// Re-plans from current_node, the last tag read. The robot may have been
// left a little past it; that doesn't change the route.
void NavCore::exit_manual(bool timed_out, uint32_t now) {
  RobotStatus from = manual_from_;
  // Driven by hand before any tag (a bench, or carried off the farm): don't
  // drive off looking for one by itself. Resume starts the search again.
  if (timed_out && from == RobotStatus::Initializing && node_ == NO_NODE) {
    out_.halt();
    status_ = RobotStatus::Initializing;
    return;
  }
  // A timeout gives a stopped robot back stopped (latch kept); resume
  // releases the stop and continues instead.
  if (timed_out && from == RobotStatus::Stopped) {
    out_.halt();
    status_ = RobotStatus::Stopped;
    return;
  }
  if (!timed_out) ctx_.stop_latched = false;
  if (from == RobotStatus::Error) {
    emit(RobotEventType::Recovery, "position taken from the last tag after manual control");
    from = error_from_;
  }
  if (from == RobotStatus::Stopped) {
    resume_paused(now);
    return;
  }
  continue_from(from, now);
}
