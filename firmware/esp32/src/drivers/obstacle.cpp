// obstacle.cpp
// See obstacle.h. Moved unchanged from the sensor task.

#include "obstacle.h"

#include <Arduino.h>
#include <math.h>

#include "../config.h"
#include "../log.h"

namespace {

void set_obstacle_flag(ObstacleState& obs, bool on, const char* why) {
  if (*obs.flag == on) return;
  *obs.flag = on;
  LOG("sensor", "%s obstacle flag %s (%s)", obs.tof->name(), on ? "SET" : "cleared", why);
}

}  // namespace

void update_obstacle(ObstacleState& obs, uint32_t now) {
  float cm = NAN;
  TofReading r = obs.tof->poll(&cm);

  switch (r) {
    case TofReading::Pending:
      break;
    case TofReading::Target:
    case TofReading::Clear: {
      obs.last_data_ms = now;
      obs.fault_logged = false;
      // A gap: the last good distance stands in for up to TOF_HOLD_MS.
      if (r == TofReading::Target) {
        obs.cm = cm;
        obs.last_target_ms = now;
        obs.gap_logged = false;
      } else if (isnan(obs.cm) || now - obs.last_target_ms >= TOF_HOLD_MS) {
        // Nothing in range is normal (open space); an untrusted target is
        // worth knowing about while tuning.
        uint8_t status = obs.tof->rejected_status();
        if (!isnan(obs.cm) && status != VL53L4CX_RANGESTATUS_NONE && !obs.gap_logged) {
          LOG("sensor", "%s ToF: no trusted distance for %lu ms (last: status %u at %d mm), "
              "reporting none (logged once until it reads one)", obs.tof->name(),
              (unsigned long)TOF_HOLD_MS, status, obs.tof->rejected_mm());
          obs.gap_logged = true;
        }
        obs.cm = NAN;
      }
      bool target = !isnan(obs.cm);
      float stop_cm = *obs.stop_cm;
      // Ignored (the rear while docking): never flags, and drops a flag it had.
      if (isnan(stop_cm)) {
        obs.judged_stop_cm = stop_cm;
        obs.clear_count = 0;
        set_obstacle_flag(obs, false, "ignored while docking");
        break;
      }
      bool rejudge = stop_cm != obs.judged_stop_cm;
      obs.judged_stop_cm = stop_cm;
      if (target && obs.cm < stop_cm) {
        obs.clear_count = 0;
        set_obstacle_flag(obs, true, "target in range");
      } else if (rejudge) {
        obs.clear_count = OBSTACLE_CLEAR_COUNT;
        set_obstacle_flag(obs, false, "stop distance changed");
      } else if (!target || obs.cm > stop_cm + (OBSTACLE_CLEAR_CM - OBSTACLE_STOP_CM)) {
        if (obs.clear_count < OBSTACLE_CLEAR_COUNT) obs.clear_count++;
        if (obs.clear_count >= OBSTACLE_CLEAR_COUNT) set_obstacle_flag(obs, false, "path clear");
      }
      // Between stop and clear: hold the current flag state.
      break;
    }
    case TofReading::Error:
      break;
  }

  // Fault: sensor dead or silent. Optionally fail safe (hold motors).
  bool faulted = !obs.tof->ok() || (now - obs.last_data_ms >= TOF_TIMEOUT_MS);
  obs.faulted = faulted;
  if (faulted) {
    obs.cm = NAN;
    obs.clear_count = 0;
    if (!obs.fault_logged) {
      LOG("sensor", "%s ToF sensor fault%s", obs.tof->name(),
          OBSTACLE_FAILSAFE ? " - holding its obstacle flag" : "");
      obs.fault_logged = true;
    }
    // Off: a dead sensor blocks nothing, so a flag it had set must not
    // stay set with no readings left to clear it.
    set_obstacle_flag(obs, OBSTACLE_FAILSAFE && !isnan(*obs.stop_cm), "sensor fault");
    if (now - obs.last_reinit_ms >= TOF_REINIT_MS) {
      obs.last_reinit_ms = now;
      if (obs.tof->begin()) obs.last_data_ms = now;  // give it a fresh timeout
    }
  }
}
