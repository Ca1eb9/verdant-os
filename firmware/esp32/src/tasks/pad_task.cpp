// pad_task.cpp
// See pad_task.h.

#include "pad_task.h"

#include <Arduino.h>
#include <WiFi.h>
#include <XboxSeriesXControllerESP32_asukiaaa.hpp>

#include "../config.h"
#include "../log.h"
#include "../pad/pad_core.h"
#include "../types.h"

namespace {

// Bluetooth's Battery Service and its Battery Level characteristic.
const NimBLEUUID BATTERY_SERVICE((uint16_t)0x180f);
const NimBLEUUID BATTERY_LEVEL((uint16_t)0x2a19);

// True when the controller answered: the link is alive right now. Blocks
// until it answers, or (a dead controller) until the link is given up on.
// The answer is its battery level, kept for telemetry.
bool probe_link() {
  NimBLEClient* client = XboxSeriesXControllerESP32_asukiaaa::pConnectedClient;
  if (!client || !client->isConnected()) return false;
  NimBLERemoteService* service = client->getService(BATTERY_SERVICE);
  NimBLERemoteCharacteristic* level = service ? service->getCharacteristic(BATTERY_LEVEL) : nullptr;
  if (!level) return false;
  NimBLEAttValue value = level->readValue();
  if (value.size() == 0) return false;
  // Battery Level is a percentage; anything over 100 isn't one
  if (value[0] <= 100) g_pad_battery_pct = value[0];
  return true;
}

// While looking, keeps one scan running so the library's onLoop() never
// starts its own. Each scan lasts PAD_SCAN_CHUNK_MS: a restart clears the
// scan's results, which otherwise grow with every device nearby. Never while
// the library holds a found controller (advDevice) it hasn't connected to
// yet: that points into those results.
void keep_scanning(XboxSeriesXControllerESP32_asukiaaa::Core& pad) {
  if (XboxSeriesXControllerESP32_asukiaaa::advDevice != nullptr) return;
  NimBLEScan* scan = NimBLEDevice::getScan();
  if (scan->isScanning()) return;
  scan->setDuplicateFilter(false);
  scan->setScanCallbacks(pad.scanCBs);
  scan->setInterval(PAD_SCAN_MS);
  scan->setWindow(PAD_SCAN_MS);
  scan->start(PAD_SCAN_CHUNK_MS);  // if it fails, tried again next cycle
}

// One short buzz of the centre motor: connected, for the operator at the robot.
void rumble(XboxSeriesXControllerESP32_asukiaaa::Core& pad) {
  XboxSeriesXHIDReportBuilder_asukiaaa::ReportBase report;
  report.v.select.center = true;
  report.v.select.left = false;
  report.v.select.right = false;
  report.v.select.shake = false;
  report.v.power.center = PAD_RUMBLE_PCT;
  report.v.timeActive = PAD_RUMBLE_MS / 10;
  report.v.timeSilent = 0;
  report.v.countRepeat = 0;
  pad.writeHIDReport(report);
}

// Stopping keeps the results, so a found controller can still be connected.
void stop_scanning() {
  NimBLEScan* scan = NimBLEDevice::getScan();
  if (scan->isScanning()) scan->stop();
}

// WiFi power saving has to be on before Bluetooth starts: the ESP32 won't
// run both with it off. This task is the only one that sets it.
void start_bluetooth(XboxSeriesXControllerESP32_asukiaaa::Core& pad) {
  WiFi.setSleep(true);
  pad.begin();
  LOG("pad", "Bluetooth on (WiFi power saving on)");
}

bool s_stop_failed_logged = false;  // a failed stop is retried every loop

// Only with no controller connected or found: that frees what the library
// points into. False if Bluetooth is still running.
bool stop_bluetooth() {
  stop_scanning();
  // The library hands each client its one callbacks object to delete with
  // the client; detach it first, or the next connection uses freed memory.
  for (NimBLEClient* client; (client = NimBLEDevice::getDisconnectedClient()) != nullptr;) {
    client->setClientCallbacks(nullptr);
    if (!NimBLEDevice::deleteClient(client)) break;
  }
  XboxSeriesXControllerESP32_asukiaaa::pConnectedClient = nullptr;
  if (!NimBLEDevice::deinit(true)) {
    if (!s_stop_failed_logged) LOG("pad", "Bluetooth didn't stop: WiFi power saving stays on (retrying quietly)");
    s_stop_failed_logged = true;
    return false;
  }
  s_stop_failed_logged = false;
  if (WIFI_POWER_SAVE == WifiPowerSave::Auto) WiFi.setSleep(false);
  LOG("pad", "Bluetooth off%s", WIFI_POWER_SAVE == WifiPowerSave::Auto ? " (WiFi power saving off)" : "");
  return true;
}

void send(CommandType type, int16_t speed = 0) {
  Command cmd = {};
  cmd.type = type;
  cmd.speed = speed;
  cmd.priority = TaskPriority::Critical;
  cmd.source = CommandSource::Controller;
  if (xQueueSend(g_command_queue, &cmd, 0) != pdTRUE) {
    LOG("pad", "command queue full, dropped an input");
  }
}

}  // namespace

void pad_task(void* /*param*/) {
  XboxSeriesXControllerESP32_asukiaaa::Core pad(PAD_ADDRESS);
  const bool bluetooth = WIFI_POWER_SAVE != WifiPowerSave::Off;
  // Auto: on until Bluetooth has run and stopped (it starts at boot, as the
  // broker isn't connected yet)
  WiFi.setSleep(bluetooth);
  if (!bluetooth) {
    LOG("pad", "WIFI_POWER_SAVE is Off: no Bluetooth, so no controller");
  } else if (PAD_ADDRESS[0]) {
    LOG("pad", "accepting only controller %s", PAD_ADDRESS);
  } else {
    LOG("pad", "accepting any Xbox controller: set PAD_ADDRESS in secrets.h");
  }

  PadCore core;
  bool connected = false;
  bool rumble_pending = false;
  uint32_t connected_ms = 0;
  bool link_ok = false;
  uint32_t last_probe_ms = 0;
  bool probed_in_use = false;  // the last check was made with the stick or a button in use
  PadAction last_logged = PadAction::None;
  uint32_t seen_requests = g_pad_connect_requests;
  uint32_t seen_drops = g_pad_disconnect_requests;
  bool window_open = false;
  uint32_t window_opened_ms = 0;
  bool looking = false;
  PadRadio radio;
  bool radio_on = false;
  bool dropped_for_join = false;
  // After disconnect_controller: no looking on its own, so a broker blip or a
  // WiFi join doesn't undo it, until connect_controller or the broker has been
  // gone PAD_DISCONNECT_HOLD_MS (the controller is then the only way to drive)
  bool held_off = false;
  uint32_t broker_lost_ms = 0;

  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(PAD_LOOP_MS));
    uint32_t loop_ms = millis();

    // connect_controller from the dashboard: look for PAD_CONNECT_WINDOW_MS.
    uint32_t requests = g_pad_connect_requests;
    if (requests != seen_requests) {
      seen_requests = requests;
      if (!bluetooth) {
        LOG("pad", "connect_controller: WIFI_POWER_SAVE is Off, so no Bluetooth");
      } else if (pad.isConnected()) {
        LOG("pad", "connect_controller: a controller is already connected");
      } else {
        window_open = true;
        window_opened_ms = loop_ms;
      }
      held_off = false;
    }
    // disconnect_controller from the dashboard: drop it, and stop looking.
    uint32_t drops = g_pad_disconnect_requests;
    if (drops != seen_drops) {
      seen_drops = drops;
      window_open = false;
      dropped_for_join = false;
      held_off = true;
      if (radio_on) {
        // A found controller would be connected next: forget it too
        stop_scanning();
        XboxSeriesXControllerESP32_asukiaaa::advDevice = nullptr;
      }
      if (pad.isConnected()) {
        LOG("pad", "disconnect_controller: disconnecting the controller");
        for (NimBLEClient* client : NimBLEDevice::getConnectedClients()) client->disconnect();
      } else {
        LOG("pad", "disconnect_controller: no controller connected");
      }
    }
    if (window_open && (pad.isConnected() || loop_ms - window_opened_ms >= PAD_CONNECT_WINDOW_MS)) {
      window_open = false;
      if (!pad.isConnected()) LOG("pad", "no controller found");
    }

    // A WiFi join fails sharing the radio, so Bluetooth stops for it, a
    // connected controller included, and looks for that controller again after.
    bool joining = g_wifi_joining;
    if (joining && pad.isConnected() && !dropped_for_join) {
      LOG("pad", "WiFi joining: disconnecting the controller");
      dropped_for_join = true;
      // The default reason (user terminated) is what a console sends when it
      // shuts down, so the controller powers off. This one keeps it searching
      // for the robot (about 30 s), and it reconnects once the join is done.
      for (NimBLEClient* client : NimBLEDevice::getConnectedClients()) client->disconnect(BLE_ERR_CONN_PARMS);
    }
    if (joining && radio_on) {
      // A found controller isn't connected now: the scan results it points
      // into go with Bluetooth. The scan stops first, or it finds it again.
      stop_scanning();
      XboxSeriesXControllerESP32_asukiaaa::advDevice = nullptr;
    }
    if (!joining && dropped_for_join) {
      dropped_for_join = false;
      window_open = true;  // looks for it even once the broker is back
      window_opened_ms = loop_ms;
    }

    bool broker = g_mqtt_connected;
    if (broker) broker_lost_ms = loop_ms;
    if (held_off && loop_ms - broker_lost_ms >= PAD_DISCONNECT_HOLD_MS) {
      held_off = false;
      LOG("pad", "no broker for %lu s: looking for the controller again", (unsigned long)(PAD_DISCONNECT_HOLD_MS / 1000));
    }

    // Only look while the robot is on its own (no broker: there's no
    // heartbeat to tell otherwise) or during a connect_controller window.
    bool look = bluetooth && !joining && !pad.isConnected() && ((!broker && !held_off) || window_open);
    if (look != looking) {
      looking = look;
      if (look) {
        LOG("pad", "looking for a controller (%s)", window_open ? "connect_controller or a WiFi join" : "no broker");
      } else if (!pad.isConnected()) {
        LOG("pad", "stopped looking for a controller");
      }
    }
    // Bluetooth runs only while in use: off, WiFi answers without the delays
    // its power saving adds.
    bool in_use = look || pad.isConnected() || XboxSeriesXControllerESP32_asukiaaa::advDevice != nullptr;
    bool want_radio = radio.update(in_use, loop_ms) && !joining;
    if (want_radio && !radio_on) {
      // Said before it starts, and checked again after: comms sets
      // g_wifi_joining before it reads g_pad_radio_on, so a join can't begin
      // while Bluetooth is coming up
      g_pad_radio_on = true;
      if (!g_wifi_joining) {
        start_bluetooth(pad);
        radio_on = true;
      }
    } else if (!want_radio && radio_on && !pad.isConnected()) {
      radio_on = !stop_bluetooth();  // tried again next loop
    }
    g_pad_radio_on = radio_on;
    if (radio_on) {
      if (look) {
        keep_scanning(pad);
      } else {
        stop_scanning();
      }
      // onLoop() connects to a controller a scan found, but with none it
      // starts a scan of its own: only while looking, or to finish connecting.
      if (in_use) pad.onLoop();
    }

    // Connected once the controller answers, not at its first input report:
    // it sends none until it's touched. onLoop() has already found its
    // services and subscribed by the time pConnectedClient is set.
    bool linked = pad.isConnected() && XboxSeriesXControllerESP32_asukiaaa::pConnectedClient != nullptr;
    bool ready = linked && (connected || probe_link());
    if (ready != connected) {
      connected = ready;
      link_ok = false;
      core.reset();
      g_pad_connected = connected;
      g_pad_link_changed_ms = millis();
      if (!connected) g_pad_battery_pct = -1;  // never the last controller's level
      if (connected) {
        // The address to pin as PAD_ADDRESS. The library pins public
        // addresses only, so say when it's a random one.
        NimBLEClient* client = XboxSeriesXControllerESP32_asukiaaa::pConnectedClient;
        bool is_public = !client || client->getPeerAddress().getType() == BLE_ADDR_PUBLIC;
        LOG("pad", "controller connected (%s%s)", pad.buildDeviceAddressStr().c_str(),
            is_public ? "" : ", a random address: PAD_ADDRESS can't pin it");
        // Not at once: the rumble is written without a reply, and a
        // controller still settling the connection drops it
        rumble_pending = true;
        connected_ms = millis();
      } else {
        rumble_pending = false;
        LOG("pad", "controller disconnected");
      }
    }
    if (!connected) continue;
    if (rumble_pending && millis() - connected_ms >= PAD_RUMBLE_DELAY_MS) {
      rumble_pending = false;
      rumble(pad);
    }

    // Until its first report the stick and buttons hold the last
    // connection's values, which PadCore must never see as just sent.
    bool reported = !pad.isWaitingForFirstNotification();
    // 0 = stick fully up, maxJoy = fully down.
    float stick = 1.0f - 2.0f * (float)pad.xboxNotif.joyLVert /
                             (float)XboxControllerNotificationParser::maxJoy;
    bool stop = pad.xboxNotif.btnB;
    bool resume = pad.xboxNotif.btnA;
    bool centred = stick <= PAD_DEADZONE && stick >= -PAD_DEADZONE;
    // In use (stick pushed, a button held), the link is checked as soon as
    // that starts, then every PAD_ACTIVE_PROBE_MS, and a slow answer counts
    // as lost: what the stick last said is too old. Idle, nothing it says can
    // drive, so a check every PAD_IDLE_PROBE_MS will do. Each check takes the
    // shared radio from WiFi and keeps the controller's own radio awake,
    // draining its batteries.
    bool active = reported && (!centred || stop || resume);
    if (active) g_pad_input_ms = millis();
    uint32_t since_probe_ms = millis() - last_probe_ms;
    bool due = active ? !probed_in_use || since_probe_ms >= PAD_ACTIVE_PROBE_MS
                      : since_probe_ms >= PAD_IDLE_PROBE_MS;
    if (due || !link_ok) {
      uint32_t asked_ms = millis();
      bool ok = probe_link();
      last_probe_ms = millis();
      probed_in_use = active;
      if (!ok || (active && last_probe_ms - asked_ms >= PAD_LINK_LOST_MS)) {
        if (link_ok) LOG("pad", "controller link lost");
        link_ok = false;
        core.reset();
        continue;
      }
      if (!link_ok) {
        link_ok = true;
        LOG("pad", "controller link ok");
      }
    }
    if (!reported) continue;

    uint32_t now = millis();
    PadAction action = core.update(stick, stop, resume, now);
    switch (action) {
      case PadAction::None: break;
      case PadAction::Drive: send(CommandType::Drive, core.speed()); break;
      case PadAction::Stop: send(CommandType::Stop); break;
      case PadAction::Resume: send(CommandType::Resume); break;
    }
    // Drives repeat while held: log the first of a run only.
    if (action != PadAction::None && action != last_logged) {
      if (action == PadAction::Drive) {
        LOG("pad", "drive %s at %d", core.speed() < 0 ? "backward" : "forward", abs(core.speed()));
      } else {
        LOG("pad", "%s", action == PadAction::Stop ? "stop" : "resume");
      }
    }
    if (action != PadAction::None || centred) last_logged = action;
  }
}
