// globals.cpp
// Definitions for the queue handles and shared flags declared in types.h.
// Kept out of main.cpp so the bench build (which has its own setup()) can
// reuse them.

#include "types.h"
#include "config.h"

QueueHandle_t g_sensor_queue = nullptr;
QueueHandle_t g_drive_queue = nullptr;
QueueHandle_t g_command_queue = nullptr;
QueueHandle_t g_telemetry_queue = nullptr;
QueueHandle_t g_event_queue = nullptr;

volatile bool g_obstacle_front_flag = false;
volatile bool g_obstacle_rear_flag = false;
volatile bool g_motor_kill_flag = false;
volatile float g_obstacle_front_stop_cm = OBSTACLE_STOP_CM;
volatile float g_obstacle_rear_stop_cm = OBSTACLE_STOP_CM;
volatile bool g_charge_sense_on = false;
volatile uint32_t g_drive_done_seq = 0;
volatile bool g_mqtt_connected = false;
volatile uint32_t g_last_command_ms = 0;
volatile uint32_t g_pad_connect_requests = 0;
volatile uint32_t g_pad_disconnect_requests = 0;
volatile bool g_pad_connected = false;
volatile uint32_t g_pad_link_changed_ms = 0;
volatile uint32_t g_pad_input_ms = 0;
volatile int8_t g_pad_battery_pct = -1;
volatile bool g_wifi_joining = false;
volatile bool g_pad_radio_on = false;

bool create_queues() {
  g_sensor_queue = xQueueCreate(SENSOR_QUEUE_LEN, sizeof(SensorData));
  g_drive_queue = xQueueCreate(DRIVE_QUEUE_LEN, sizeof(DriveCommand));
  g_command_queue = xQueueCreate(COMMAND_QUEUE_LEN, sizeof(Command));
  g_telemetry_queue = xQueueCreate(TELEMETRY_QUEUE_LEN, sizeof(TelemetryMsg));
  g_event_queue = xQueueCreate(EVENT_QUEUE_LEN, sizeof(RobotEventMsg));
  return g_sensor_queue && g_drive_queue && g_command_queue &&
         g_telemetry_queue && g_event_queue;
}
