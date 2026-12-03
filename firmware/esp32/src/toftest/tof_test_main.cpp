// tof_test_main.cpp
// Distance sensor diagnostic. Built by the `toftest` env; nothing else runs.
//
//   pio run -e toftest -t upload && pio device monitor -e toftest
//
// Shows both VL53L4CX sensors exactly as the robot judges them: the sensor
// task's own logic (drivers/obstacle), at its own pace (SENSOR_PERIOD_MS),
// against OBSTACLE_STOP_CM. For tuning the stop distances in config.h
// (DOCK_STOP_CM, ELEVATOR_STOP_CM, OBSTACLE_STOP_CM, SLOW_ZONE_CM). Move the
// robot by hand: no WiFi, no motors. Each side prints:
//   12.3 cm       the distance the robot uses; a brief untrusted gap keeps
//                 the last good one for TOF_HOLD_MS, as on the robot
//   none          nothing trusted in range; "(untrusted: status S at N mm)"
//                 is a target the sensor saw but didn't trust
//   FAULT         not answering, or silent for TOF_TIMEOUT_MS; retried every
//                 TOF_REINIT_MS
//   STOP / go     its obstacle flag: set under OBSTACLE_STOP_CM, cleared after
//                 OBSTACLE_CLEAR_COUNT readings over OBSTACLE_CLEAR_CM
//   (N ms)        age of the sensor's last measurement, to tell live from stuck
// Flag changes and faults are also logged as they happen, as on the robot.

#include <Arduino.h>
#include <math.h>
#include <Wire.h>

#include "../config.h"
#include "../drivers/obstacle.h"
#include "../drivers/tof_sensor.h"
#include "../log.h"

namespace {

constexpr uint32_t TOFTEST_PRINT_MS = 200;

TofSensor s_tof_front("front", Wire, PIN_I2C_FRONT_SDA, PIN_I2C_FRONT_SCL, I2C_FRONT_HZ,
                      PIN_TOF_FRONT_XSHUT);
TofSensor s_tof_rear("rear", Wire1, PIN_I2C_REAR_SDA, PIN_I2C_REAR_SCL, I2C_REAR_HZ,
                     PIN_TOF_REAR_XSHUT);
// The robot's flags and stop distances live in globals.cpp; these stand in
volatile bool s_front_flag = false;
volatile bool s_rear_flag = false;
volatile float s_front_stop_cm = OBSTACLE_STOP_CM;
volatile float s_rear_stop_cm = OBSTACLE_STOP_CM;
ObstacleState s_front{&s_tof_front, &s_front_flag, &s_front_stop_cm};
ObstacleState s_rear{&s_tof_rear, &s_rear_flag, &s_rear_stop_cm};

uint32_t s_last_print_ms = 0;

void describe(const ObstacleState& obs, uint32_t now, char* out, size_t len) {
  const char* flag = *obs.flag ? "STOP" : "go";
  unsigned long age = (unsigned long)(now - obs.last_data_ms);
  if (obs.faulted) {
    snprintf(out, len, "FAULT %s (%lu ms)", flag, age);
  } else if (!isnan(obs.cm)) {
    snprintf(out, len, "%.1f cm %s (%lu ms)", obs.cm, flag, age);
  } else if (obs.tof->rejected_status() != VL53L4CX_RANGESTATUS_NONE) {
    snprintf(out, len, "none %s (%lu ms) (untrusted: status %u at %d mm)", flag, age,
             obs.tof->rejected_status(), obs.tof->rejected_mm());
  } else {
    snprintf(out, len, "none %s (%lu ms)", flag, age);
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1000);  // the USB serial port reconnecting after a reset
  LOG("toftest", "=== distance sensors as the robot sees them: front | rear ===");
  s_tof_front.begin();
  s_tof_rear.begin();
  uint32_t start = millis();
  for (ObstacleState* s : {&s_front, &s_rear}) {
    s->last_data_ms = start;
    s->last_reinit_ms = start;
  }
}

void loop() {
  uint32_t now = millis();
  update_obstacle(s_front, now);
  update_obstacle(s_rear, now);
  if (now - s_last_print_ms >= TOFTEST_PRINT_MS) {
    s_last_print_ms = now;
    char front[72];
    char rear[72];
    describe(s_front, now, front, sizeof(front));
    describe(s_rear, now, rear, sizeof(rear));
    LOG("toftest", "front %-40s | rear %s", front, rear);
  }
  delay(SENSOR_PERIOD_MS);
}
