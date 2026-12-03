// tof_test_main.cpp
// Distance sensor diagnostic. Built by the `toftest` env; nothing else runs.
//
//   pio run -e toftest -t upload && pio device monitor -e toftest
//
// Prints both VL53L4CX readings TOFTEST_PRINT_MS apart, with the robot's own
// driver and settings, for tuning the stop distances in config.h
// (DOCK_STOP_CM, ELEVATOR_STOP_CM, OBSTACLE_STOP_CM, SLOW_ZONE_CM). Move the
// robot by hand: no WiFi, no motors.
//   12.3 cm   a trusted distance
//   clear     nothing trusted in range; "(status S at N mm)" is a target the
//             sensor reported but didn't trust
//   FAULT     not answering; retried every TOF_REINIT_MS

#include <Arduino.h>
#include <Wire.h>
#include "../config.h"
#include "../drivers/tof_sensor.h"
#include "../log.h"

namespace {

constexpr uint32_t TOFTEST_PRINT_MS = 200;

struct Side {
  TofSensor tof;
  char text[48] = "waiting";
  uint32_t last_reinit_ms = 0;

  Side(const char* name, TwoWire& bus, int sda, int scl, uint32_t hz, int xshut)
      : tof(name, bus, sda, scl, hz, xshut) {}

  void update(uint32_t now) {
    float cm = NAN;
    switch (tof.poll(&cm)) {
      case TofReading::Pending:
        break;
      case TofReading::Target:
        snprintf(text, sizeof(text), "%.1f cm", cm);
        break;
      case TofReading::Clear:
        if (tof.rejected_status() == VL53L4CX_RANGESTATUS_NONE) {
          snprintf(text, sizeof(text), "clear");
        } else {
          snprintf(text, sizeof(text), "clear (status %u at %d mm)", tof.rejected_status(),
                   tof.rejected_mm());
        }
        break;
      case TofReading::Error:
        snprintf(text, sizeof(text), "FAULT");
        if (now - last_reinit_ms >= TOF_REINIT_MS) {
          last_reinit_ms = now;
          tof.begin();
        }
        break;
    }
  }
};

Side s_front("front", Wire, PIN_I2C_FRONT_SDA, PIN_I2C_FRONT_SCL, I2C_FRONT_HZ, PIN_TOF_FRONT_XSHUT);
Side s_rear("rear", Wire1, PIN_I2C_REAR_SDA, PIN_I2C_REAR_SCL, I2C_REAR_HZ, PIN_TOF_REAR_XSHUT);
uint32_t s_last_print_ms = 0;

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1000);  // the USB serial port reconnecting after a reset
  LOG("toftest", "=== distance sensors: front | rear ===");
  s_front.tof.begin();
  s_rear.tof.begin();
}

void loop() {
  uint32_t now = millis();
  s_front.update(now);
  s_rear.update(now);
  if (now - s_last_print_ms >= TOFTEST_PRINT_MS) {
    s_last_print_ms = now;
    LOG("toftest", "front %-28s | rear %s", s_front.text, s_rear.text);
  }
  delay(5);
}
