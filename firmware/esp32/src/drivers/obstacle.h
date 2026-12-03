// obstacle.h
// The robot's judgment of one distance sensor: its distance (held through a
// brief gap), its obstacle flag and its faults. Used by the sensor task, and
// by the toftest env so the diagnostic shows exactly what the robot sees.

#pragma once

#include <math.h>
#include <stdint.h>

#include "../config.h"
#include "tof_sensor.h"

// One per sensor. Sets that side's flag on the FIRST reading under its stop
// distance (OBSTACLE_STOP_CM, or lower while nav approaches the elevator or
// dock). Clears it only after OBSTACLE_CLEAR_COUNT readings beyond the clear
// distance, so the robot doesn't stutter at the threshold. When nav changes
// the stop distance, the next reading is judged against it straight away:
// otherwise a robot stopped a few cm from the elevator wall would hold its
// flag and never creep the rest of the way in. A reading the sensor doesn't
// trust keeps the last good distance for up to TOF_HOLD_MS.

struct ObstacleState {
  TofSensor* tof;
  volatile bool* flag;
  volatile float* stop_cm;
  float judged_stop_cm = OBSTACLE_STOP_CM;  // the stop distance last applied
  float cm = NAN;
  uint32_t last_target_ms = 0;  // cm's reading, kept through gaps (TOF_HOLD_MS)
  bool gap_logged = false;
  uint8_t clear_count = 0;
  uint32_t last_data_ms = 0;
  uint32_t last_reinit_ms = 0;
  bool fault_logged = false;
  bool faulted = false;  // dead or silent (TOF_TIMEOUT_MS) at the last update

  // Needed because the toolchain builds as C++11, where default member
  // initializers stop this struct being brace-initializable as an aggregate.
  ObstacleState(TofSensor* t, volatile bool* f, volatile float* s)
      : tof(t), flag(f), stop_cm(s) {}
};

// Call every sensor cycle: reads the sensor and updates the distance and flag
void update_obstacle(ObstacleState& obs, uint32_t now);
