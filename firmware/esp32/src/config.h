// config.h
// Pin assignments, thresholds, timing constants.
// Nothing tunable should be hardcoded anywhere else.

#pragma once

#include <stdint.h>

#include "types.h"

// ---- Identity ----------------------------------------------------------------

#define ROBOT_ID "robot-1"

// ---- Network (see docs/WIFI-SETUP.md) ---------------------------------------
// Real credentials go in secrets.h (gitignored). Copy secrets.example.h to
// secrets.h and edit it. Never commit the password.

#if __has_include("secrets.h")
#include "secrets.h"
#else
#warning "src/secrets.h not found"
#endif

#ifndef MQTT_BROKER_IP
#define MQTT_BROKER_IP "192.168.4.1"  // use the IP, not "farmnet"
#endif
#ifndef MQTT_PORT
#define MQTT_PORT 1883
#endif
// The one Bluetooth controller this robot accepts, set in secrets.h. Empty:
// any Xbox controller in pairing mode can connect (README "Bluetooth controller").
#ifndef PAD_ADDRESS
#define PAD_ADDRESS "78:86:2e:ce:06:33"
#endif

// ---- Comms timing -------------------------------------------------------------

constexpr uint32_t COMMS_LOOP_MS = 10;          // comms task tick
constexpr uint32_t WIFI_RETRY_MS = 10000;       // look for the network again this long after a try ends
constexpr uint32_t WIFI_SCAN_CHANNEL_MS = 300;  // that scan's time on each channel
// Once a scan finds the network, Bluetooth gives up the radio for the join (a
// join sharing it fails, AUTH_EXPIRE): wait up to this for it to stop...
constexpr uint32_t WIFI_RADIO_FREE_MS = 2000;
// ...then give the join this long before handing it back.
constexpr uint32_t WIFI_JOIN_TIMEOUT_MS = 8000;
// A network that's found but keeps refusing the robot (wrong password, too
// many clients, weak signal) would drop the controller every try. After this
// many failed joins in a row, a controller in use is only dropped every
// WIFI_JOIN_BACKOFF_MS, so it can still drive the robot meanwhile. An idle one
// is dropped every try (it reconnects after the join), unless the network
// isn't found at all: then it's the backoff again, after WIFI_FIRST_MS.
constexpr uint8_t WIFI_JOIN_FAILS_BEFORE_BACKOFF = 3;
constexpr uint32_t WIFI_JOIN_BACKOFF_MS = 60000;
// That's only while the controller is in use: untouched this long (or none
// connected), WiFi comes first for WIFI_FIRST_MS after it's lost. No backoff,
// and a failed join is retried after WIFI_FIRST_RETRY_MS, not WIFI_RETRY_MS,
// so Bluetooth barely gets the radio back between tries. After that, the
// usual spacing lets the controller back in, in case the network is gone.
constexpr uint32_t WIFI_PAD_IDLE_MS = 10000;
constexpr uint32_t WIFI_FIRST_MS = 30000;
constexpr uint32_t WIFI_FIRST_RETRY_MS = 1000;
constexpr uint32_t MQTT_RETRY_MIN_MS = 1000;    // reconnect backoff, doubles...
constexpr uint32_t MQTT_RETRY_MAX_MS = 16000;   // ...up to this
constexpr uint16_t MQTT_KEEPALIVE_S = 15;
constexpr uint16_t MQTT_SOCKET_TIMEOUT_S = 2;
constexpr uint16_t MQTT_BUFFER_SIZE = 2048;     // a 24-waypoint command is ~900 B

// ---- Pins (ESP32-S3-WROOM-1 DevKitC) ----------------------------------------------
// Avoid: 0/3/45/46 (strapping), 19/20 (USB D-/D+), 26-32 (flash), 33-37
// (octal PSRAM on R8 modules), 43/44 (UART0). Only ADC1 pins (GPIO1-10) can
// read voltages while WiFi is on.

// SPI (FSPI default pins) - PN532 RFID reader
constexpr int PIN_SPI_SCK = 12;
constexpr int PIN_SPI_MISO = 13;
constexpr int PIN_SPI_MOSI = 11;
constexpr int PIN_RFID_SS = 10;

// I2C - VL53L4CX time-of-flight sensors. Both have the same fixed address,
// so each gets its own I2C bus. XSHUT: set a GPIO if wired, else -1.
constexpr int PIN_I2C_FRONT_SDA = 8;   // front sensor (Wire)
constexpr int PIN_I2C_FRONT_SCL = 9;
constexpr int PIN_TOF_FRONT_XSHUT = -1;
constexpr int PIN_I2C_REAR_SDA = 17;   // rear sensor (Wire1)
constexpr int PIN_I2C_REAR_SCL = 18;
constexpr int PIN_TOF_REAR_XSHUT = -1;
// The AHT20 (address 0x38) shares the rear sensor's bus.

// Battery voltage divider tap
constexpr int PIN_BATTERY_ADC = 4;

// DRV8871 motor driver (docs/wiring/robot.md). Its inputs have internal
// pull-downs, so the motor stays off while the ESP32 boots.
constexpr int PIN_MOTOR_IN1 = 5;
constexpr int PIN_MOTOR_IN2 = 6;

// Charge contact sense: the dock pad's voltage through a 100k/22k divider,
// with a 10k from the pad to ground for the charging diode's leakage,
// 1.8-2.3 V while docked (the charger's output follows the pack while it
// charges), under 0.5 V off the dock. ADC1, so it reads with WiFi on.
constexpr int PIN_CHARGE_SENSE = 1;

// Onboard NeoPixel (GPIO38 on DevKitC-1 v1.1 boards)
constexpr int PIN_STATUS_LED = 38;

// ---- RFID (PN532) ---------------------------------------------------------------

constexpr uint16_t RFID_READ_TIMEOUT_MS = 30;   // max time one poll may block
constexpr uint32_t RFID_TAG_GONE_MS = 300;      // no read for this long = tag left
constexpr uint32_t RFID_REINIT_MS = 5000;       // retry a dead reader this often

// ---- Obstacle sensor (VL53L4CX) --------------------------------------------------

constexpr float OBSTACLE_STOP_CM = 10.0f;       // set that side's obstacle flag below this
// Must read above this to clear. During a dock or elevator approach the stop
// distance is lower; the clear distance moves with it (same 5 cm gap).
constexpr float OBSTACLE_CLEAR_CM = 15.0f;
constexpr uint8_t OBSTACLE_CLEAR_COUNT = 3;     // consecutive clear readings needed
// No trusted distance (the sensor flags a reading it's unsure of, e.g. just
// after a near target leaves, or a weak far one): keep the last good distance
// this long, about 3 telemetry periods, before reporting none. Meanwhile it's
// judged like a reading: a near obstacle keeps its flag, a clear path clears.
constexpr uint32_t TOF_HOLD_MS = 3000;
constexpr uint32_t TOF_TIMING_BUDGET_US = 60000;
// I2C clock for each sensor's bus. Every signal edge must rise within the
// speed's limit, and longer wires slow the edges: the front sensor's 400 mm
// STEMMA QT cable is too long for 400 kHz. The rear bus (short cables) also
// carries the AHT20, which takes 400 kHz at most.
constexpr uint32_t I2C_FRONT_HZ = 400000;
constexpr uint32_t I2C_REAR_HZ = 400000; //400000
constexpr uint32_t TOF_TIMEOUT_MS = 500;        // no data this long = sensor fault
constexpr uint32_t TOF_REINIT_MS = 5000;
// A sensor that resets on its own (a dip in its supply) forgets its setup and
// stops measuring, but still answers, with empty results that read as a
// clear path. A real measurement always advances its stream count, so a
// count repeated this many times in a row is a fault: restart it. 2 rather
// than 1 rides out one odd repeat; it's still about 0.1 s at 60 ms a result.
constexpr uint8_t TOF_STUCK_REPEATS = 2;
// If the ToF sensor stops responding, hold the obstacle flag (motors stay
// stopped). Safer for the real robot; set false to bench-test without one:
// then a dead sensor's flag clears. Either way it's retried every
// TOF_REINIT_MS, restarting its I2C bus.
constexpr bool OBSTACLE_FAILSAFE = true;

// ---- Battery (3S Li-ion, docs/battery-monitoring.md) ------------------------------
// Measure the real resistors with a multimeter and put the values here.

constexpr float BATTERY_R1_OHMS = 100000.0f;
constexpr float BATTERY_R2_OHMS = 22000.0f;     // full pack: 2.30 V at the pin, inside the ADC's accurate range
constexpr int BATTERY_CELLS = 3;
// The pack's voltage when full, measured with a multimeter on the real pack:
// the 100% point of the charge curve (drivers/battery). Empty stays at 3.2 V
// a cell.
constexpr float BATTERY_FULL_V = 12.73f;
constexpr float BATTERY_CAL_FACTOR = 1.0f;      // tweak after multimeter check
constexpr uint8_t BATTERY_SAMPLES = 16;         // ADC reads averaged per sample
constexpr float BATTERY_EMA_ALPHA = 0.2f;       // smoothing, 0..1 (1 = none)
constexpr uint32_t BATTERY_PERIOD_MS = 500;
// A reading under this isn't the pack: its protection board cuts out well
// above it, and the converter can't run the ESP32 below it. It's the divider
// wire off, or a bench on USB with the pack switched off. The battery
// protections and charge logic pause until a real reading is back; telemetry
// keeps the last good one.
constexpr float BATTERY_UNPLUGGED_V = 6.0f;
// Telemetry's battery_pct is a whole number that moves only once the smoothed
// reading is this far past half-way to the next one (0.5: a full point from
// the reported value), so the Pi doesn't see it flip 95, 96, 95. The robot's
// own battery thresholds use the smoothed reading.
constexpr float BATTERY_PCT_HYSTERESIS = 0.5f;

// ---- Charge contact (PIN_CHARGE_SENSE, docs/wiring/robot.md) ----------------------
// Only read while docking or charging (g_charge_sense_on), or always with
// CHARGE_SENSE_ALWAYS, every sensor loop:
// the robot reaches the pads at DOCK_SPEED and brakes on the contact.

constexpr float CHARGE_CONTACT_V = 1.2f;        // at the pin: 1.8-2.3 V docked, under 0.5 V off
constexpr uint8_t CHARGE_SAMPLES = 4;           // ADC reads averaged per reading
// Readings in a row to change state: 1 brakes at the first touch of the pins
constexpr uint8_t CHARGE_CONTACT_COUNT = 1;
// Charging, the contact has to stay open this long before the robot counts as
// knocked off the charger: a bounce or a quick unplug and replug carries on.
constexpr uint32_t CHARGE_LOST_MS = 2500;
// Bench test: read the contact in every status and log each change with the
// pin's voltage ("charge contact closed (2.21 V)"). A contact closing while
// idle, stopped or initializing charges where the robot is: dock_connected,
// then the usual charge flow (charge_complete at CHARGE_COMPLETE_PCT, stall
// watch), back to that status after (initializing: halted, not searching). Losing the contact while charging never backs it
// onto the dock, at any battery level: the charge ends. Logged at boot when on.
constexpr bool CHARGE_SENSE_ALWAYS = false;

// ---- Air temperature + humidity (AHT20, drivers/env_sensor.h) ----------------------

// Measuring more often warms the chip and skews the temperature (datasheet).
constexpr uint32_t ENV_PERIOD_MS = 2000;
constexpr uint32_t ENV_MEASURE_MS = 80;         // a measurement takes this long
constexpr uint32_t ENV_MEASURE_TIMEOUT_MS = 500; // still busy after this: reset, re-init
// No good reading this long: report none rather than a frozen value.
constexpr uint32_t ENV_STALE_MS = 10000;
constexpr uint32_t ENV_REINIT_MS = 5000;

// ---- Sensor task timing -----------------------------------------------------------

constexpr uint32_t SENSOR_PERIOD_MS = 20;       // sensor loop (50 Hz)
constexpr uint32_t SENSOR_REPORT_MS = 100;      // push SensorData at least this often

// ---- Navigation task (docs/firmware-architecture.md) -------------------------------

constexpr uint32_t NAV_LOOP_MS = 20;            // nav task tick
// Also sent right away on a status or node change. Must stay well below the
// orchestrator's command_ack_timeout_ms (5000).
constexpr uint32_t TELEMETRY_PERIOD_MS = 1000;

// TBD: tune on the real farm.
constexpr uint32_t MISSED_TAG_TIMEOUT_MS = 5000;   // no next tag this long while driving: error
// Toward a tag at an end of the track (no node beyond it that way), or just
// before an elevator that is: there may not be track for a full
// MISSED_TAG_TIMEOUT_MS past a missed tag, so it stops sooner: cp-02 heading
// east, cp-11 heading east, water-12 heading west and the dock. Measure it: the
// time at CRUISE_SPEED from the tag before the end to the edge of the track,
// minus a margin; the dock edge ends in the slow zone, at APPROACH_SPEED.
// Until measured, the same as anywhere else. TBD: measure on the real farm.
constexpr uint32_t MISSED_TAG_END_TIMEOUT_MS = MISSED_TAG_TIMEOUT_MS;
// Re-plans allowed in one trip (a tag off the path, e.g. past a missed
// target). One more is the target missed again on the way back: a missed tag
// error instead of driving back and forth past it.
constexpr uint8_t TRIP_REPLANS_MAX = 1;
constexpr uint32_t PATH_BLOCKED_TIMEOUT_MS = 10000; // obstacle this long: path_blocked
// After boot (and on resume while initializing) the robot creeps forward to
// find its first tag. Set false to have it wait in place for a tag instead
// (bench tests): the Bluetooth controller can still drive it. Logged at boot.
constexpr bool BOOT_CREEP = false;
constexpr uint32_t CREEP_TIMEOUT_MS = 15000;        // no tag this long while creeping after boot
// Speeds are a share of the battery voltage (speed / 255, slow decay:
// drivers/motor_driver). TBD: tune on the robot, loaded, on the real track.
constexpr int16_t CRUISE_SPEED = 150;               // between tags (0..255)
constexpr int16_t CREEP_SPEED = 90;                 // looking for a tag after boot (0..255)
constexpr uint32_t ELEVATOR_WAIT_MS = 5000;         // per level ridden: stay put, then drive off
// For an elevator that can't be timed (the default): the robot stays on it until
// an operator sends elevator_arrived, however long that takes, and
// ELEVATOR_WAIT_MS isn't used. The dashboard shows the button unless built with
// NEXT_PUBLIC_MANUAL_ELEVATOR=false, so turn both off together. Logged at boot when on.
constexpr bool MANUAL_ELEVATOR = true;
// While the elevator can't be trusted: the robot never drives onto or off it
// itself. A route that rides it stops before it (at cp-11) and keeps its
// status and task; an operator drives it on, rides, and drives it off by hand
// (manual control), and the route goes on from the tag where manual ends
// (resume, or MANUAL_TIMEOUT_MS after the last input). On an elevator tag the
// manual timeout waits, so letting go during the ride doesn't hand it back.
// With this on MANUAL_ELEVATOR never applies. Logged at boot when on.
constexpr bool HAND_ELEVATOR = true;

// Approach (ToF): slow down near anything ahead. After reading the elevator
// tag, creep in until this close to the end wall instead of stopping at
// OBSTACLE_STOP_CM. Docking backs on until the charge contact instead (the
// rear sensor is ignored). TBD: tune on the real farm.
constexpr float SLOW_ZONE_CM = 30.0f;               // slow to APPROACH_SPEED inside this
constexpr int16_t APPROACH_SPEED = 60;              // (0..255)
// Backing onto the dock, from its tag until the charge contact (docking only;
// the elevator approach and the slow zone use APPROACH_SPEED). It brakes at
// once on the contact, so faster means a harder stop on the pads.
constexpr int16_t DOCK_SPEED = 55;                  // (0..255)
static_assert(DOCK_SPEED > 0 && DOCK_SPEED <= 255, "DOCK_SPEED must be 1..255");
constexpr float ELEVATOR_STOP_CM = 2.0f;            // stop this close to the elevator's end wall
constexpr uint32_t APPROACH_TIMEOUT_MS = 10000;     // not there after this long driving: error
// Driving toward the dock or an elevator tag, a missed tag can be made up for
// by the end wall: the sensor ahead reads it within END_WALL_TOLERANCE_CM of
// where it is from the tag, then closer, with no tag read. Then the robot
// counts as on that tag and docks or boards as usual. Off: a missed tag there
// stops it like any other (only with the dock and elevator in place).
constexpr bool END_WALL_ASSIST = false;
constexpr float DOCK_TAG_WALL_CM = 25.0f;           // TBD: rear reading on the dock tag
constexpr float ELEVATOR_TAG_WALL_CM = 25.0f;       // TBD: reading ahead on an elevator tag
constexpr float END_WALL_TOLERANCE_CM = 3.0f;
// Closer than the window, the obstacle flag would stop it before it's made up.
static_assert(DOCK_TAG_WALL_CM - END_WALL_TOLERANCE_CM > OBSTACLE_STOP_CM &&
                  ELEVATOR_TAG_WALL_CM - END_WALL_TOLERANCE_CM > OBSTACLE_STOP_CM,
              "END_WALL_ASSIST: the tags' wall distances must be beyond OBSTACLE_STOP_CM");

// The way the robot faces. It has a single drive motor, so it never turns:
// set it down facing away from the dock (so it backs onto the charger). It
// drives backward to go the other way. Matches the simulator.
constexpr Heading ROBOT_HEADING = Heading::East;

// Used when a navigate has no duration_ms. With no duration, idle completes
// right after task_started. The dashboard shows them as the Duration field's
// default (DEFAULT_DURATION_MIN in web ControlPanel.tsx), and the simulator
// copies them (DEFAULT_DURATION_MS): change all three.
constexpr uint32_t DEFAULT_WATER_MS = 60000;
constexpr uint32_t DEFAULT_GROW_MS = 600000;
constexpr uint32_t DEFAULT_HARVEST_MS = 0;       // TBD: harvest isn't specified yet
constexpr uint32_t DEFAULT_IDLE_MS = 0;

// ---- Survival overrides -------------------------------------------------------------
// Each level applies at or below its value. The forced return sits below the
// orchestrator's battery_low_pct (20), so the orchestrator handles normal
// charging. A stop beats the forced return; only the motor cutoff applies
// to a stopped robot.

constexpr float BATTERY_WARN_PCT = 20.0f;       // battery_low
constexpr float BATTERY_RETURN_PCT = 15.0f;     // battery_critical, go to dock
constexpr float BATTERY_CUTOFF_PCT = 5.0f;      // kill motors
// The motor cutoff protects the pack from over-discharge. Set false to
// bench-test without the battery divider wired (it then reads 0%): the
// warning and the forced return still apply. Logged at boot when off.
constexpr bool BATTERY_FAILSAFE = true;
// The charging diode (docs/wiring/robot.md) drops ~0.4 V, so the dock tops
// the pack out around 12.2-12.3 V, 83-86% of a full 12.73 V. Set a few
// points below the dock's measured ceiling, or charging never completes.
constexpr float CHARGE_COMPLETE_PCT = 83.0f;
// Knocked off the charger, or its charge stalled, at or above this: done
// charging, carry on as after charge_complete. Below it, back onto the dock
// again (knocked off) or stay on the charger (stalled).
constexpr float CHARGE_RESUME_PCT = 40.0f;
// Charging, but risen less than CHARGE_STALL_RISE_PCT in CHARGE_STALL_MS:
// charge_stalled. Charging at 2 A gains about 30 points an hour.
constexpr uint32_t CHARGE_STALL_MS = 30UL * 60 * 1000;
constexpr float CHARGE_STALL_RISE_PCT = 1.0f;

// ---- Manual control -----------------------------------------------------------------

constexpr uint32_t JOG_PULSE_MS = 400;          // each jog drives this long from receipt
constexpr int16_t JOG_SPEED = 120;              // TBD: tune on the robot (0..255)
constexpr uint32_t MANUAL_TIMEOUT_MS = 5000;    // leave manual after this long without input
constexpr uint32_t NOTE_REPEAT_MS = 2000;       // the same nav note again within this isn't logged

// ---- Bluetooth controller (tasks/pad_task.h) ----------------------------------------

constexpr float PAD_DEADZONE = 0.15f;           // fraction of full stick travel needed to drive
constexpr uint32_t PAD_LOOP_MS = 40;            // controller task tick
// The stick drives at a speed from how far it's pushed: PAD_MIN_SPEED just past
// the deadzone, up to PAD_MAX_SPEED fully pushed (0..255). TBD: tune on the robot.
constexpr int16_t PAD_MIN_SPEED = 60;
constexpr int16_t PAD_MAX_SPEED = 150;
// Each drive lasts this long from receipt, shorter than a dashboard jog's
// JOG_PULSE_MS, so the robot stops sooner when the stick is let go.
constexpr uint32_t PAD_PULSE_MS = 250;
// Held stick: drive again this often (with PAD_LOOP_MS, under PAD_PULSE_MS),
// or straight away when the speed changes by PAD_SPEED_STEP.
constexpr uint32_t PAD_DRIVE_INTERVAL_MS = 100;
constexpr int16_t PAD_SPEED_STEP = 15;
// A link check slower than this (they take about 20 ms) while the stick or a
// button is in use: the stick has to be centred again before it drives.
constexpr uint32_t PAD_LINK_LOST_MS = 400;
// How often the link is checked: in use (stick pushed or a button held, after
// a check as soon as that starts) and idle. Each check takes radio time from
// WiFi and the controller's batteries. In use it bounds how long a held stick
// keeps driving after the controller dies: up to PAD_ACTIVE_PROBE_MS, then
// the last drive's PAD_PULSE_MS.
constexpr uint32_t PAD_ACTIVE_PROBE_MS = 200;
constexpr uint32_t PAD_IDLE_PROBE_MS = 5000;
// Looking for a controller takes radio time from WiFi, so the robot only looks
// while it can't reach the Pi's broker (with no heartbeat, the only sign it's
// on its own), or for PAD_CONNECT_WINDOW_MS after a connect_controller command.
constexpr uint32_t PAD_CONNECT_WINDOW_MS = 10000;
// After disconnect_controller the robot doesn't look for the controller on its
// own (a broker blip would otherwise reconnect it) until connect_controller, or
// until the broker has been gone this long and the controller is the only way
// left to drive.
constexpr uint32_t PAD_DISCONNECT_HOLD_MS = 30000;
// Bluetooth only runs while it's in use (looking for the controller, or one
// connected), then turns off this long after, so a broker that drops for a
// moment doesn't start and stop it each time.
constexpr uint32_t PAD_RADIO_OFF_MS = 10000;
// WiFi power saving (modem sleep) delays messages to the robot, a stop
// included, by up to a few hundred ms. The ESP32 can't run Bluetooth without
// it. Auto: on only while Bluetooth runs. On: always. Off: never, and the
// controller can't be used at all.
enum class WifiPowerSave : uint8_t { Auto, On, Off };
constexpr WifiPowerSave WIFI_POWER_SAVE = WifiPowerSave::Auto;
constexpr uint16_t PAD_SCAN_MS = 97;            // scan interval = window: always listening
constexpr uint32_t PAD_SCAN_CHUNK_MS = 10000;   // each scan this long, then a fresh one
// On each connection the controller rumbles once, to confirm it at the robot.
constexpr uint8_t PAD_RUMBLE_PCT = 30;          // motor power, 0-100
constexpr uint32_t PAD_RUMBLE_MS = 300;         // in the controller's 10 ms steps
// TBD: how long after it connects. Raise it if a controller connects (its
// logo stops blinking, "controller connected" is logged) without buzzing.
constexpr uint32_t PAD_RUMBLE_DELAY_MS = 200;

// ---- Motor task (tasks/motor_task.h) ------------------------------------------------

constexpr uint32_t REVERSE_RAMP_MS = 150;       // TBD: slow to 0 over this before reversing
// TBD: every stop slows to 0 over this rather than braking at once (a stop
// command, a tag, an obstacle, the motor cutoff), so the robot doesn't jerk.
// It rolls on a little: allow for it in OBSTACLE_STOP_CM. Reaching the
// elevator wall (ELEVATOR_STOP_CM) and the charge contacts touching brake
// at once.
constexpr uint32_t STOP_RAMP_MS = 300;
constexpr uint32_t MOTOR_LOOP_MS = 5;           // safety flags are checked this often
constexpr uint32_t MOTOR_PWM_HZ = 20000;        // above hearing; the DRV8871 takes up to 200 kHz
constexpr uint8_t MOTOR_PWM_BITS = 8;           // speeds are 0..255
// LEDC channels for IN1 and IN2 (arduino-esp32 2.x only; 3.x picks its own).
constexpr uint8_t MOTOR_PWM_CHANNEL_IN1 = 0;
constexpr uint8_t MOTOR_PWM_CHANNEL_IN2 = 1;

// ---- Status LED (README "Status LED") ----------------------------------------------

constexpr uint8_t STATUS_LED_BRIGHTNESS = 20;   // 0-255 cap, so it isn't blinding on the bench
constexpr uint32_t LED_BREATHE_MS = 2000;       // one breath (initializing, charging)
constexpr uint32_t LED_BLINK_MS = 125;          // half a blink: 4 Hz (docking, error, obstacle)
constexpr uint32_t LED_FLASH_MS = 100;          // one blip (tag read, jog, ignored command)
constexpr uint32_t LED_OFFLINE_EVERY_MS = 2000; // MQTT down: dark gap this often
constexpr uint32_t LED_BATTERY_WARN_EVERY_MS = 5000;  // battery low: amber blip this often

// ---- Queue depths ------------------------------------------------------------------

constexpr uint8_t SENSOR_QUEUE_LEN = 8;
// The motor task only runs the newest command, so the drive queue is a
// one-slot mailbox (xQueueOverwrite): a halt can never be dropped as full.
constexpr uint8_t DRIVE_QUEUE_LEN = 1;
constexpr uint8_t COMMAND_QUEUE_LEN = 4;
constexpr uint8_t TELEMETRY_QUEUE_LEN = 5;
constexpr uint8_t EVENT_QUEUE_LEN = 16;         // events wait here while offline
constexpr uint32_t SERIAL_TX_BUFFER_BYTES = 4096;  // log lines waiting for the serial monitor

// ---- Tasks: priority / core / stack ----------------------------------------------
// Motor + sensor + nav on core 1 (APP_CPU); comms and the controller on core 0
// with the WiFi and Bluetooth stacks.

constexpr uint8_t PRIO_MOTOR = 4;
constexpr uint8_t PRIO_SENSOR = 3;
constexpr uint8_t PRIO_NAV = 2;
constexpr uint8_t PRIO_COMMS = 1;
constexpr uint8_t PRIO_PAD = 1;

constexpr int CORE_REALTIME = 1;
constexpr int CORE_NETWORK = 0;

constexpr uint32_t STACK_MOTOR = 4096;
constexpr uint32_t STACK_SENSOR = 6144;
constexpr uint32_t STACK_NAV = 8192;            // TaskContext + path planning scratch
constexpr uint32_t STACK_COMMS = 8192;
constexpr uint32_t STACK_PAD = 8192;
