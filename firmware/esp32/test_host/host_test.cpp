// host_test.cpp
// Runs the firmware's JSON, battery, charge contact and AHT20 code on a laptop
// (no ESP32 needed).
//
//   1. Asserts command parsing, battery math, charge contact and AHT20 frames behave.
//   2. Writes sample telemetry/event JSON to out/ so check_contract.mjs can
//      validate it against the real TypeScript types in @farm/shared.
//
// Build + run everything with ./run.sh

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <string>

#include "comms/comms_json.h"
#include "config.h"
#include "drivers/battery.h"
#include "drivers/charge_contact.h"
#include "drivers/env_sensor.h"

static int failures = 0;
#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);        \
      failures++;                                                     \
    }                                                                 \
  } while (0)

static void write_file(const std::string& path, const char* text) {
  FILE* f = fopen(path.c_str(), "w");
  if (!f) {
    printf("cannot write %s\n", path.c_str());
    failures++;
    return;
  }
  fputs(text, f);
  fclose(f);
}

static CommandParseResult parse(const char* json, Command& c) {
  return parse_command_json(json, strlen(json), c);
}

static void test_outbound(const std::string& out_dir) {
  char buf[1024];
  const int64_t ts = 123456;  // robot uptime (millis())

  // Typical robot telemetry: on a task, no environment sensors, obstacle in view.
  TelemetryMsg t = {};
  t.status = RobotStatus::EnRoute;
  strcpy(t.current_node, "cp-01");
  strcpy(t.task_id, "3f2b8c1e-9a4d-4e6f-b1c2-7d8e9f0a1b2c");
  strcpy(t.last_completed_task_id, "9a1b");
  t.battery_pct = 87.46f;
  t.heading_known = true;
  t.heading = Heading::East;
  t.obstacle_cm = 42.37f;
  t.temperature_c = NAN;
  t.humidity_pct = NAN;
  t.light_lux = NAN;
  size_t n = build_telemetry_json(t, "robot-1", ts, buf, sizeof(buf));
  CHECK(n > 0);
  CHECK(strstr(buf, "\"status\":\"en_route\""));
  CHECK(strstr(buf, "\"battery_pct\":87.5"));
  CHECK(strstr(buf, "\"current_node\":\"cp-01\""));
  CHECK(strstr(buf, "\"task_id\":\"3f2b8c1e"));
  CHECK(strstr(buf, "\"timestamp\":123456"));
  CHECK(!strstr(buf, "temperature_c"));
  CHECK(strstr(buf, "\"controller_connected\":false"));
  CHECK(!strstr(buf, "controller_battery_pct"));
  printf("  telemetry: %s\n", buf);
  write_file(out_dir + "/telemetry_basic.json", buf);

  // No obstacle -> obstacle_cm: null. With environment readings present.
  t.status = RobotStatus::ReturningToDock;
  t.obstacle_cm = NAN;
  t.temperature_c = 23.44f;
  t.humidity_pct = 61.0f;
  t.light_lux = 412.6f;
  t.controller_connected = true;
  t.controller_battery_pct = 82;
  n = build_telemetry_json(t, "robot-1", ts, buf, sizeof(buf));
  CHECK(n > 0);
  CHECK(strstr(buf, "\"obstacle_cm\":null"));
  CHECK(strstr(buf, "\"controller_connected\":true"));
  CHECK(strstr(buf, "\"controller_battery_pct\":82"));
  CHECK(strstr(buf, "\"light_lux\":413"));
  printf("  telemetry: %s\n", buf);
  write_file(out_dir + "/telemetry_full.json", buf);

  // Before the first tag: no node, no heading, no task -> nulls.
  TelemetryMsg boot = {};
  boot.status = RobotStatus::Initializing;
  boot.battery_pct = 91.0f;
  boot.obstacle_cm = NAN;
  boot.temperature_c = boot.humidity_pct = boot.light_lux = NAN;
  n = build_telemetry_json(boot, "robot-1", ts, buf, sizeof(buf));
  CHECK(n > 0);
  CHECK(strstr(buf, "\"current_node\":null"));
  CHECK(strstr(buf, "\"heading\":null"));
  CHECK(strstr(buf, "\"task_id\":null"));
  CHECK(strstr(buf, "\"last_completed_task_id\":null"));
  printf("  telemetry: %s\n", buf);
  write_file(out_dir + "/telemetry_boot.json", buf);

  // No battery reading yet -> not built (battery_pct is required).
  boot.battery_pct = NAN;
  CHECK(build_telemetry_json(boot, "robot-1", ts, buf, sizeof(buf)) == 0);

  // Buffer too small -> 0, never a truncated payload.
  CHECK(build_telemetry_json(t, "robot-1", ts, buf, 20) == 0);

  // Event with every optional field.
  RobotEventMsg ev = {};
  ev.event = RobotEventType::ObstacleDetected;
  strcpy(ev.task_id, "3f2b8c1e-9a4d-4e6f-b1c2-7d8e9f0a1b2c");
  strcpy(ev.node_id, "cp-02");
  strcpy(ev.details, "12.5 cm");
  n = build_event_json(ev, "robot-1", ts, buf, sizeof(buf));
  CHECK(n > 0);
  CHECK(strstr(buf, "\"event\":\"obstacle_detected\""));
  printf("  event:     %s\n", buf);
  write_file(out_dir + "/event_full.json", buf);

  // Event with no optional fields -> keys omitted, not "".
  RobotEventMsg ev2 = {};
  ev2.event = RobotEventType::ChargeComplete;
  n = build_event_json(ev2, "robot-1", ts, buf, sizeof(buf));
  CHECK(n > 0);
  CHECK(!strstr(buf, "task_id") && !strstr(buf, "node_id") && !strstr(buf, "details"));
  printf("  event:     %s\n", buf);
  write_file(out_dir + "/event_minimal.json", buf);

  // Every enum value must serialise (the checker validates each one).
  std::string all = "[";
  for (int s = 0; s <= (int)RobotStatus::Initializing; s++) {
    t.status = (RobotStatus)s;
    t.heading = (Heading)(s % 4);
    build_telemetry_json(t, "robot-1", ts, buf, sizeof(buf));
    all += (s ? "," : "") + std::string(buf);
  }
  write_file(out_dir + "/telemetry_all_statuses.json", (all + "]").c_str());

  all = "[";
  for (int e = 0; e <= (int)RobotEventType::Recovery; e++) {
    ev2.event = (RobotEventType)e;
    build_event_json(ev2, "robot-1", ts, buf, sizeof(buf));
    all += (e ? "," : "") + std::string(buf);
  }
  write_file(out_dir + "/event_all_types.json", (all + "]").c_str());
}

static void test_inbound(const std::string& in_dir) {
  Command c;

  // Commands generated by check_contract.mjs from the TypeScript types.
  for (int i = 0;; i++) {
    std::string path = in_dir + "/command_" + std::to_string(i) + ".json";
    FILE* f = fopen(path.c_str(), "r");
    if (!f) break;
    char json[2048];
    size_t len = fread(json, 1, sizeof(json) - 1, f);
    fclose(f);
    json[len] = '\0';
    CommandParseResult r = parse_command_json(json, len, c);
    printf("  %s -> %s (%s, %u waypoints)\n", path.c_str(), to_string(r), to_wire(c.type), c.path_len);
    CHECK(r == CommandParseResult::Ok);
  }

  // Full navigate command with a path of node ids.
  CHECK(parse(R"({"command":"navigate","task_id":"t-1","path":["dock-1","cp-01","water-01"],
                  "target_node":"water-01","action_at_target":"water","duration_ms":900000,
                  "priority":"high","source":"scheduler"})", c) == CommandParseResult::Ok);
  CHECK(c.type == CommandType::Navigate);
  CHECK(c.path_len == 3);
  CHECK(strcmp(c.path[1], "cp-01") == 0);
  CHECK(strcmp(c.target_node, "water-01") == 0);
  CHECK(c.action_at_target == TargetAction::Water);
  CHECK(c.has_duration && c.duration_ms == 900000);
  CHECK(c.priority == TaskPriority::High);
  CHECK(c.source == CommandSource::Scheduler);

  // Minimal stop, priority/source defaulted.
  CHECK(parse(R"({"command":"stop"})", c) == CommandParseResult::Ok);
  CHECK(c.type == CommandType::Stop && c.priority == TaskPriority::Normal);
  CHECK(c.action_at_target == TargetAction::None && !c.has_duration);

  // navigate without a path: the robot plans its own route.
  CHECK(parse(R"({"command":"navigate","task_id":"t-2","target_node":"cp-12"})", c) == CommandParseResult::Ok);
  CHECK(c.path_len == 0);

  // cancel carries a task_id; jog a direction. immediate is ignored.
  CHECK(parse(R"({"command":"cancel","task_id":"t-2","immediate":true})", c) == CommandParseResult::Ok);
  CHECK(c.type == CommandType::Cancel && strcmp(c.task_id, "t-2") == 0);
  CHECK(parse(R"({"command":"jog","direction":"forward"})", c) == CommandParseResult::Ok);
  CHECK(c.type == CommandType::Jog && c.direction == JogDirection::Forward);
  CHECK(parse(R"({"command":"connect_controller"})", c) == CommandParseResult::Ok);
  CHECK(c.type == CommandType::ConnectController);
  CHECK(parse(R"({"command":"disconnect_controller"})", c) == CommandParseResult::Ok);
  CHECK(c.type == CommandType::DisconnectController);
  CHECK(parse(R"({"command":"elevator_arrived"})", c) == CommandParseResult::Ok);
  CHECK(c.type == CommandType::ElevatorArrived);
  CHECK(parse(R"({"command":"drive"})", c) == CommandParseResult::UnknownCommand);

  // null optional fields are treated as absent.
  CHECK(parse(R"({"command":"return_to_dock","task_id":null,"priority":"critical","source":"alert"})", c) ==
        CommandParseResult::Ok);

  // Rejections
  CHECK(parse("not json", c) == CommandParseResult::BadJson);
  CHECK(parse("[1,2]", c) == CommandParseResult::NotAnObject);
  CHECK(parse(R"({"path":["0x1"]})", c) == CommandParseResult::MissingCommand);
  CHECK(parse(R"({"command":"dance"})", c) == CommandParseResult::UnknownCommand);
  CHECK(parse(R"({"command":"cancel"})", c) == CommandParseResult::MissingTaskId);
  CHECK(parse(R"({"command":"jog"})", c) == CommandParseResult::BadDirection);
  CHECK(parse(R"({"command":"jog","direction":"sideways"})", c) == CommandParseResult::BadDirection);
  CHECK(parse(R"({"command":"navigate","path":[42]})", c) == CommandParseResult::BadPathEntry);
  CHECK(parse(R"({"command":"navigate","path":[""]})", c) == CommandParseResult::BadPathEntry);
  CHECK(parse(R"({"command":"navigate","path":["a-node-id-much-too-long-to-fit"]})", c) ==
        CommandParseResult::BadPathEntry);
  CHECK(parse(R"({"command":"stop","priority":"urgent"})", c) == CommandParseResult::BadPriority);
  CHECK(parse(R"({"command":"stop","source":"martians"})", c) == CommandParseResult::BadSource);
  CHECK(parse(R"({"command":"navigate","path":["cp-01"],"action_at_target":"dance"})", c) ==
        CommandParseResult::BadAction);
  CHECK(parse(R"({"command":"stop","duration_ms":-5})", c) == CommandParseResult::BadDuration);

  std::string big = R"({"command":"navigate","path":[)";
  for (int i = 0; i < 25; i++) big += std::string(i ? "," : "") + "\"cp-01\"";
  big += "]}";
  CHECK(parse(big.c_str(), c) == CommandParseResult::PathTooLong);
}

static void test_tags_and_battery() {
  char tag[TAG_ID_LEN];
  const uint8_t uid4[] = {0x04, 0xA1, 0xB2, 0xC3};
  CHECK(format_tag_uid(uid4, 4, tag, sizeof(tag)) && strcmp(tag, "0x04A1B2C3") == 0);
  const uint8_t uid10[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  CHECK(format_tag_uid(uid10, 10, tag, sizeof(tag)));  // longest UID fits
  CHECK(!format_tag_uid(uid10, 10, tag, 8));

  const float FULL = BATTERY_FULL_V;
  auto pct = [&](float v) { return battery_pct_from_voltage(v, 3, FULL); };
  CHECK(pct(FULL) == 100.0f);
  CHECK(pct(13.0f) == 100.0f);
  CHECK(pct(9.6f) == 0.0f);
  CHECK(pct(8.0f) == 0.0f);
  // The curve's points move with full: 3.79 V a cell (50%) on a 4.20 V pack
  CHECK(fabsf(pct(9.6f + (3.79f * 3 - 9.6f) * (FULL - 9.6f) / (12.6f - 9.6f)) - 50.0f) < 0.01f);
  // A 12.6 V full pack reads the typical curve unchanged
  CHECK(fabsf(battery_pct_from_voltage(3.79f * 3, 3, 12.6f) - 50.0f) < 0.01f);
  CHECK(battery_pct_from_voltage(12.6f, 3, 12.6f) == 100.0f);
  CHECK(pct(12.6f) < 100.0f);  // short of this pack's full
  CHECK(isnan(pct(NAN)));
  CHECK(isnan(battery_pct_from_voltage(11.0f, 3, 9.6f)));  // full at empty: no curve
  float prev = -1;  // monotonic from empty to full
  for (float v = 9.6f; v <= FULL; v += 0.05f) {
    float p = pct(v);
    CHECK(p >= prev);
    prev = p;
  }
  // Reported percentage: noise around 95.5 never flips it, a real drop does
  const float H = 0.5f;
  CHECK(isnan(battery_pct_steady(NAN, NAN, H)));
  CHECK(battery_pct_steady(95.6f, NAN, H) == 96.0f);
  float shown = 96.0f;
  for (float p : {95.4f, 95.6f, 95.2f, 95.8f, 95.1f, 96.4f}) {
    shown = battery_pct_steady(p, shown, H);
    CHECK(shown == 96.0f);
  }
  shown = battery_pct_steady(94.9f, shown, H);
  CHECK(shown == 95.0f);
  for (float p : {95.6f, 95.9f, 94.2f}) {
    shown = battery_pct_steady(p, shown, H);
    CHECK(shown == 95.0f);
  }
  CHECK(battery_pct_steady(96.0f, 95.0f, H) == 96.0f);    // charging: a full point up
  CHECK(battery_pct_steady(40.0f, 95.0f, H) == 40.0f);    // a jump moves at once
  CHECK(battery_pct_steady(NAN, 95.0f, H) == 95.0f);      // no reading: keep it
  CHECK(battery_pct_steady(100.0f, 99.0f, H) == 100.0f);  // full shows 100
  printf("  battery (full %.2fV): 12.73V=%.0f%%  12.6V=%.0f%%  12.3V=%.0f%%  12.2V=%.0f%%  11.4V=%.0f%%  10.5V=%.0f%%  9.6V=%.0f%%\n",
         FULL, pct(12.73f), pct(12.6f), pct(12.3f), pct(12.2f), pct(11.4f), pct(10.5f), pct(9.6f));
}

static void test_env() {
  float t = NAN, rh = NAN;
  // Humidity raw 0x80000 (50 %), temperature raw 0x60000 (25 C), valid CRC.
  uint8_t frame[7] = {0x1C, 0x80, 0x00, 0x06, 0x00, 0x00, 0x4E};
  CHECK(aht20_parse(frame, &t, &rh));
  CHECK(fabsf(t - 25.0f) < 0.01f && fabsf(rh - 50.0f) < 0.01f);

  uint8_t busy[7] = {0x9C, 0x80, 0x00, 0x06, 0x00, 0x00, 0x4E};
  CHECK(!aht20_parse(busy, &t, &rh));
  uint8_t corrupt[7] = {0x1C, 0x80, 0x00, 0x07, 0x00, 0x00, 0x4E};  // one bit flipped
  CHECK(!aht20_parse(corrupt, &t, &rh));
  CHECK(t == 25.0f && rh == 50.0f);  // a rejected frame leaves the last reading alone
  printf("  aht20: %.1f C, %.1f %%RH\n", t, rh);
}

static void test_charge_contact() {
  ChargeContact c;
  CHECK(!c.known() && !c.closed() && isnan(c.volts()));
  // Known after CHARGE_CONTACT_COUNT readings in a row on one side.
  for (uint8_t i = 1; i < CHARGE_CONTACT_COUNT; i++) c.update(0.4f);
  CHECK(!c.known());
  c.update(0.4f);
  CHECK(c.known() && !c.closed() && c.volts() == 0.4f);
  // Closes only after as many at the threshold; a bounce starts the count again.
  for (uint8_t i = 1; i < CHARGE_CONTACT_COUNT; i++) c.update(CHARGE_CONTACT_V);
  c.update(0.3f);
  for (uint8_t i = 1; i < CHARGE_CONTACT_COUNT; i++) c.update(2.0f);
  CHECK(!c.closed());
  c.update(2.0f);
  CHECK(c.closed());
  // Stays closed through a short dropout, opens on a real one.
  for (uint8_t i = 1; i < CHARGE_CONTACT_COUNT; i++) c.update(0.4f);
  c.update(2.1f);
  for (uint8_t i = 1; i < CHARGE_CONTACT_COUNT; i++) c.update(0.4f);
  CHECK(c.closed());
  c.update(0.4f);
  CHECK(c.known() && !c.closed());
  // After reset() it isn't known until the readings agree again, closed included.
  c.reset();
  CHECK(!c.known() && !c.closed() && isnan(c.volts()));
  for (uint8_t i = 1; i < CHARGE_CONTACT_COUNT; i++) c.update(2.0f);
  CHECK(!c.known());
  c.update(2.0f);
  CHECK(c.known() && c.closed());
}

int main(int argc, char** argv) {
  std::string out_dir = argc > 1 ? argv[1] : "out";
  std::string in_dir = argc > 2 ? argv[2] : "in";

  printf("outbound (robot -> Pi)\n");
  test_outbound(out_dir);
  printf("inbound (Pi -> robot)\n");
  test_inbound(in_dir);
  printf("tags + battery\n");
  test_tags_and_battery();
  printf("aht20\n");
  test_env();
  printf("charge contact\n");
  test_charge_contact();

  printf(failures ? "\n%d FAILURE(S)\n" : "\nall C++ checks passed\n", failures);
  return failures ? 1 : 0;
}
