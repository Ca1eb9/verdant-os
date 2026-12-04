# Firmware Architecture (ESP32)

Specification for the robot firmware in `firmware/esp32`: how it is structured
and the contract it keeps with the orchestrator on the Pi. Open questions are
listed under [TBD](#tbd). How the firmware implements it, and how to build and
test it, is in [firmware/esp32/README.md](../firmware/esp32/README.md).

The simulator (`farm-controller/simulator/src/index.ts`, run with
`AUTONOMOUS=false`) is the reference implementation of the robot-side state
machine and command handling described here. When this document and the
simulator disagree, fix one of them.

State machine diagrams: [robot](../firmware/esp32/docs/state-machine.md) and
[orchestrator](../farm-controller/orchestrator/docs/state-machine.md).

## Guiding principle: the robot is the source of truth

The orchestrator treats the robot's telemetry as truth, including its status and
which task it is on. It does not predict what the robot is doing. The firmware
must therefore always report its real state, and must be able to keep working
without the Pi.

The robot never decides what work to do. It carries out commands, keeps its task
through interruptions, and reports honestly. (The simulator's autonomous mode,
where it picks its own targets, is for testing only.)

## Tasks

Five FreeRTOS tasks. `loop()` deletes itself; all the work happens in tasks.

| Task | Priority | Core | Responsibility |
|---|---|---|---|
| Motor | Highest | 1 | Drives the motor from the drive queue. Checks safety flags every cycle and stops while one is set. Every stop slows to 0 over `STOP_RAMP_MS` rather than braking at once, and reversing slows to 0 first (`REVERSE_RAMP_MS`). |
| Sensor | High | 1 | RFID reads, battery voltage, front and rear obstacle distance, the charge contact and the AHT20. Writes the sensor queue and sets safety flags. |
| Navigation | Medium | 1 | Robot state machine, survival overrides, path following, turn decisions. Produces telemetry and events. |
| Comms | Lowest | 0 | WiFi and MQTT. Publishes outbound messages and pushes received commands onto the command queue. |
| Controller | Lowest | 0 | The Bluetooth controller. Pushes its jogs, stop and resume onto the command queue. |

Networking runs on its own core so WiFi never blocks motor control.

## Queues and shared flags

| Queue | Producer | Consumer | Contents |
|---|---|---|---|
| Sensor | Sensor | Navigation | Latest tag UID, battery %, front and rear obstacle distance |
| Drive | Navigation | Motor | Speed and direction for the one motor |
| Command | Comms, Controller | Navigation | Parsed orchestrator commands and the controller's inputs |
| Telemetry | Navigation | Comms | Telemetry snapshots |
| Event | Navigation | Comms | Events (see below) |

Shared `volatile` flags (front obstacle, rear obstacle, battery kill) carry safety signals
that must be checked every cycle without queue overhead.

### Events before telemetry

A telemetry message must never overtake the event that caused the change (for
example, telemetry reporting `idle` before the `task_complete` event), or the
orchestrator acts on the wrong order. So:

- The navigation task pushes the event **before** changing the status that
  telemetry will report.
- The comms task publishes **every queued event before any queued telemetry**
  on each loop. While offline, events wait in their queue (in order) and stale
  telemetry is discarded.

## Reported states

`status` in telemetry is one of these. The robot never reports `lost`; only the
orchestrator uses it, for a robot that has gone silent.

| Status | Meaning | `task_id` |
|---|---|---|
| `initializing` | Booted, position unknown: looking for a tag, or halted (search gave up, or after it was driven by hand) | always `null` |
| `idle` | Stopped with no task | always `null` |
| `en_route` | Driving to its task's target | the task |
| `working` | Doing the action at the target | the task |
| `returning_to_dock` | Driving to the dock | the kept task, the dock task, or `null` |
| `docking` | Alignment sequence at the dock | same as above |
| `charging` | Connected to the charger | kept task or `null` (a dock task is complete by now) |
| `stopped` | Paused by `stop` until `resume` | the paused task, or `null` |
| `error` | Can't continue (e.g. missed tag, position lost) | kept |
| `manual` | Driven by the dashboard (`jog`) or the Bluetooth controller | kept |

The orchestrator only assigns work to `idle` robots with a known node, and never
sends `stopped`, `manual`, `error` or `initializing` robots to the dock.

## Task context

The navigation task holds:

- **Current task:** `task_id`, `target_node`, `action_at_target`, `duration_ms`,
  the path (node ids) and the index along it, the time the action started, and
  whether the task is a **dock task** (a `task_id` adopted from `return_to_dock`).
- **Kept task:** the task interrupted by a trip to the dock (target, action,
  duration, `task_id`). While it is kept, telemetry keeps reporting its `task_id`.
  After charging, the robot re-plans from the dock and resumes it.
- **Paused status:** the status `stop` interrupted, restored by `resume`.
- **Stop latch:** set by `stop`, cleared by `resume` or a new `navigate`. It
  survives a trip to the dock: after charging, a latched robot reports `stopped`
  instead of resuming.
- **`last_completed_task_id`:** see below.

The task context lives in RAM only: the robot writes nothing to flash. It
survives a lost network or a Pi outage, but not a reboot. A rebooted robot
starts with no task, and the orchestrator requeues the task it had assigned
(see [Telemetry `task_id`](#telemetry-task_id)).

## Transitions and events

Events carry the current `task_id` and `node_id`. In each row the event(s) are
pushed first, then the status changes.

| From | Trigger | Events | To |
|---|---|---|---|
| `initializing` | First known tag read | — | `idle` |
| `initializing` | `stop` | — | `stopped` (resume: search again, or `idle` if a tag was read meanwhile) |
| `idle` | `navigate` accepted | — | `en_route` |
| `en_route` | Tag read (not the target) | — | `en_route` (update `current_node`) |
| `en_route` | Target reached (including already there) | `arrived`, `task_started` | `working` |
| `working` | `duration_ms` elapsed | `task_complete` | `idle` (clear `task_id`, set `last_completed_task_id`; a task without a `task_id` leaves it unchanged) |
| `manual`, `stopped` | Its task's target read, the task having no duration (see [Manual control](#manual-control)) | `task_complete` | unchanged (`task_id` cleared, `last_completed_task_id` set) |
| any moving state | Target unreachable / path can't be followed | `task_failed` | `idle` (clear `task_id`) |
| any | `return_to_dock`, survival return (not while `stopped` or `manual`) | `battery_critical` if survival | `returning_to_dock` |
| `returning_to_dock` | Dock node reached | `arrived` | `docking` |
| `docking` | Charge contact detected | `dock_connected`, then `task_complete` if on a dock task | `charging` |
| `idle`, `stopped`, `initializing` (bench only: `CHARGE_SENSE_ALWAYS`) | Charge contact closes | `dock_connected` | `charging` where it is; any way the charge ends, back to `idle` / `stopped`, or from `initializing` halted there (`idle` if a tag was read meanwhile) |
| `charging` | Battery ≥ `CHARGE_COMPLETE_PCT` (80, a few points under the dock's ceiling) | `charge_complete` | `stopped` if latched; else `en_route` for a kept task; else `idle` |
| `charging` | Charge contact lost (knocked off the charger), battery ≥ 40% (`CHARGE_RESUME_PCT`) | `charge_complete` | as at 80% |
| `charging` | Battery rose less than 1 point in 30 min (`CHARGE_STALL_RISE_PCT`, `CHARGE_STALL_MS`) | `charge_stalled` (once per charge), then `charge_complete` if ≥ 40% | as at 80% if ≥ 40%; else stays `charging` and keeps watching |
| `returning_to_dock`, `docking`, `charging` | `charge_complete` command | `task_complete` if on a dock task, then `charge_complete` | as at 80% |
| `charging` | Charge contact lost, battery under 40% or not read yet | — | `docking` (backs on again); with `CHARGE_SENSE_ALWAYS`, `charge_complete` and as at 80% |
| any | `stop` | — | `stopped` |
| `stopped` | `resume` | — | paused status, or `en_route` for a kept task after charging |
| any | Unrecoverable fault | `error` | `error` |
| `error` | Fault cleared (e.g. known tag read again) | `recovery` | re-plan and continue the task, else `idle` |
| `error` (also stopped or in `manual` from it) | `navigate` or `return_to_dock` accepted | `recovery` | `en_route` / `returning_to_dock` |
| `idle`, `en_route`, `working`, `stopped`, `error` | `jog` | — | `manual` |
| any | Bluetooth controller input (`initializing` included: no tag needed) | — | `manual` |
| `initializing` | `jog` (no tag needed) | — | `manual` |
| `manual` | `resume`, or manual timeout | `recovery` if it was in `error` | continue from `current_node` (see [Manual control](#manual-control)); from `initializing` with no tag read, back to `initializing` (search again on `resume`, halted after a timeout) |

Battery events (`battery_low`, `battery_critical`) are published once per
discharge and re-armed after any `charge_complete`, however full the battery
got (full, knocked off the charger, stalled, or ended by the operator).

## MQTT contract

Payload types are defined in `farm-controller/shared/src/types.ts`. JSON field
names must match exactly. Unknown fields must be ignored.

- Publish telemetry to `farm/robot/{id}/telemetry` every 1 s, and also right
  away when `status` or `current_node` changes. The interval must stay well
  below the orchestrator's `command_ack_timeout_ms` (5 s).
- Publish events to `farm/robot/{id}/events`.
- Subscribe to `farm/robot/{id}/command`, using QoS 1 for the subscription.
- `robot_id` in every payload must match the `{id}` in the topic. Pi services
  identify the robot by the topic.
- The robot does not subscribe to anything else. `farm/robot/{id}/state` is the
  orchestrator's view for dashboards, not for the robot.

Telemetry:

```json
{
  "robot_id": "robot-1", "status": "en_route", "current_node": "cp-01",
  "task_id": "3f2c…", "last_completed_task_id": "9a1b…",
  "battery_pct": 82, "heading": 1, "obstacle_cm": null,
  "temperature_c": 24.1, "humidity_pct": 61.0, "controller_connected": false,
  "timestamp": 123456
}
```

`heading` is 0 N, 1 E, 2 S, 3 W, or `null` if unknown: the way the robot
faces. It never changes (see "Driving" below). `battery_pct` is a whole number, 0–100: it only moves once the smoothed reading is a full point past it (`BATTERY_PCT_HYSTERESIS`), so noise on a boundary doesn't flip it back and forth. The robot's own battery thresholds use the smoothed reading.
`temperature_c` and `humidity_pct` come from the robot's AHT20 and are left
out when it has no recent reading. They are for the dashboard: neither the
robot nor the orchestrator acts on them. The robot has no light sensor, so it
never sends `light_lux`. `controller_connected` says whether its Bluetooth
controller is connected; telemetry goes out at once when it changes, so the
dashboard can confirm **Connect to RC**. It's optional in the contract, for
firmware that doesn't send it. `controller_battery_pct` (0–100) is the
controller's battery level, from the reads the pad task already makes to check
the link; it's only sent while a controller is connected and has answered one.
The dashboard shows it after **Connected**.

Event:

```json
{ "robot_id": "robot-1", "event": "task_complete", "task_id": "3f2c…",
  "node_id": "water-01", "details": "water at water-01", "timestamp": 123999 }
```

### Node ids, not tag ids

The robot stores the full topology graph in flash, so it converts every RFID
tag UID to its node id on board. All positions sent to the Pi (`current_node`,
`node_id` on events) and all paths received from the Pi are **node ids**.
Telemetry whose `current_node` is not a node in the topology is dropped.
`current_node` is `null` only until the first tag has been read after boot.

Generate the flash graph from `farm-controller/topology.json` so node ids, tag
ids, coordinates and **node and edge order** match the Pi exactly. The dock is
the node with `type: "dock"`.

### Boot and localization

After boot the robot reports `initializing` until it knows its node. It must
find a tag on its own: it creeps forward slowly until one is read, or it can
be placed on a tag. If no tag turns up within a timeout, it stops, publishes
`error` and stays `initializing` until a tag is read. The orchestrator never
assigns work to a robot without a node, and the robot can't plan a path to the
dock without one, so a robot that reported `idle` with a `null` node would
never move again.

### Telemetry `task_id`

Telemetry carries `task_id`: the task the robot is carrying out, or `null` if
it has none. Events can be lost (PubSubClient publishes at QoS 0); telemetry
repeats, so the orchestrator uses it to correct itself:

- The robot **keeps** its `task_id` through anything that interrupts a task:
  a survival-override return to dock, charging, an orchestrator low-battery
  return, an immediate `stop`, `error` or `manual`. Afterwards it continues the
  task.
- The robot clears `task_id` only when the task is finished, failed or
  cancelled, after publishing the matching `task_complete` or `task_failed`
  event with that `task_id` (no event for `cancel`).
- `idle` always means no task: never report `idle` with a `task_id` set. The
  orchestrator neither requeues nor replaces a task the robot still reports,
  so an `idle` robot holding its assigned `task_id` would sit idle forever.
- If the orchestrator has a task assigned and the robot reports a `null`
  `task_id` for longer than the grace period (`command_ack_timeout_ms`), the
  orchestrator requeues the task.

### Telemetry `last_completed_task_id`

The id of the last task the robot **completed successfully**, or `null` if none
since boot. It is set at the same moment `task_id` is cleared and the
`task_complete` event is pushed. If that event is lost, the orchestrator still
marks the task complete instead of requeuing it. A failed or cancelled task does
not set it, so a lost `task_failed` results in a retry.

It is not kept across a reboot, so a reboot right after a lost `task_complete`
makes the orchestrator redo that task. This is accepted to keep the robot from
writing to flash.

## Commands

The robot never queues commands: each one acts on the current state right away.
`priority`, `source` and `immediate` are for the orchestrator and can be ignored.

| Command | Behaviour |
|---|---|
| `navigate` | Replaces the current task (and clears the stop latch, paused status and kept task). If `path` is included, follow it from the robot's current node; if it doesn't lead from there to `target_node` along graph edges, or there is no `path`, compute the shortest path on board. Target already reached: `arrived` straight away. Unknown or unreachable target, or an elevator node (the robot only passes through elevators): publish `task_failed` with the command's `task_id` and stay as you were. **Ignore** a `navigate` whose `task_id` equals the current `task_id` or `last_completed_task_id` (a redelivered duplicate). |
| `stop` | Accepted in every status, `initializing` included (it halts the tag search). Pause in place: halt motors, hold the action timer, report `stopped`, keep `task_id`, set the stop latch. Ignored if already stopped. |
| `resume` | In `manual`: leave manual control (see [Manual control](#manual-control)) and clear the stop latch. In `initializing`, halted after a manual timeout or a search that gave up: look for a tag again. Otherwise only acts if the stop latch is set: clear it and restore the paused status (the action timer continues with the remaining time). If it was on a task, re-plan from the current node first, since manual control may have moved it while stopped; a robot still at its target keeps working. If the robot is stopped at the dock with a kept task, re-plan and continue it. |
| `return_to_dock` | Ignored if already returning, docking or charging. Otherwise head to the dock. A task in progress or paused is kept and resumed after charging. With no task and a `task_id` on the command, adopt it as a dock task and publish `task_complete` for it once connected to the charger. If already at the dock but not charging, run the dock sequence again (straight to `docking`, no `arrived`). No path to the dock: publish `task_failed` for a dock task's `task_id`, else ignore it. A latched stop stays latched. |
| `jog` | Manual driving from the dashboard; `direction` is `forward` or `backward`. Accepted in `idle`, `en_route`, `working`, `stopped`, `error`, `manual`, on dock trips (`returning_to_dock`, `docking`, `charging`; leaving manual picks the trip back up) and `initializing` (no tag needed: e.g. to drive it onto one); ignored below the motor cutoff. The dashboard only offers it before the first tag when `NEXT_PUBLIC_JOG_WHILE_INITIALIZING` is on. The Bluetooth controller's jogs (robot-only) are also accepted on a dock trip. The first jog enters `manual`. Each jog drives for a fixed **500 ms** from when it is received (`JOG_PULSE_MS` in `config.h`); a jog arriving while driving restarts the 500 ms. When the window runs out, the motors stop by themselves. `backward` reverses without turning; the heading doesn't change. |
| `connect_controller` | Look for the Bluetooth controller for `PAD_CONNECT_WINDOW_MS` (10 s), in any status, `initializing` included. Otherwise the robot only looks while it can't reach the broker. Bluetooth (and the WiFi power saving it needs) only runs while it's looking or connected, so commands aren't delayed the rest of the time (`WIFI_POWER_SAVE` in `config.h`). No reply: `controller_connected` in telemetry turns `true` when one connects, and the controller rumbles once. Farm network only, like `jog`. |
| `disconnect_controller` | Drop a connected Bluetooth controller and end a `connect_controller` window, in any status. It doesn't look again until the next `connect_controller`, not even after a broker blip or a WiFi join, unless the broker has been gone `PAD_DISCONNECT_HOLD_MS` (30 s). No reply: `controller_connected` in telemetry turns `false`. Farm network only, like `jog`. |
| `charge_complete` | End a dock trip (on the way, docking or charging) as if the charge had completed: `charge_complete` and on with a kept task, or `idle` (`stopped` if latched). A dock task is completed first. Ignored otherwise. From the dashboard, locally or remotely. Below 15% the forced return sends it straight back. |
| `elevator_arrived` | Only with `MANUAL_ELEVATOR` on in `config.h`, and only while the robot is stopped on the elevator waiting for it: drive off (see [Driving](#driving)). Ignored otherwise, with the flag off included, and while it is still creeping onto the platform. Farm network only, like `jog`: the operator has to see the elevator. |
| `cancel` | Drop the task with this `task_id` if it is the current, paused or kept task: clear it without setting `last_completed_task_id` and without an event. A cancelled task that was moving or working goes to `idle` (or stays `stopped`). Cancelling a dock task stops the trip to the dock. Cancelling a kept task leaves the dock trip running, so the robot still charges. Ignore it if the id doesn't match. The orchestrator resends it whenever telemetry still shows the cancelled task, e.g. after the robot was offline. |

The orchestrator sends a queued `stop` only when the robot is idle, so it acts as
"pause after the current task". An immediate `stop` pauses mid-task.

### Actions at the target

| `action_at_target` | Meaning |
|---|---|
| `water` | Water the plant for `duration_ms` |
| `grow` | Stay under the grow lights for `duration_ms` |
| `harvest` | TBD |
| `idle` | Wait at the target for `duration_ms` (the dashboard's "Wait"); with no duration, `task_complete` right after `task_started` |

If `duration_ms` is missing, use a per-action default from `config.h`.

## Path planning

When `navigate` has no `path`, and when returning to or leaving the dock, the
robot computes its own shortest path. The orchestrator computes the same path to
check for deviations, so the firmware must produce **exactly** the same route,
including on ties between equal-cost routes. Mirror `dijkstra()` in
`farm-controller/shared/src/navigation.ts`:

1. If the start or target isn't a node in the graph, there is no path.
2. Build adjacency lists in topology edge order. For each edge, append
   `from → to`, then (unless `bidirectional` is `false`) `to → from`.
3. Each round, pick the unvisited node with the smallest distance by scanning
   nodes in topology order, replacing the current pick only on a **strictly
   smaller** distance (the first node in order wins a tie).
4. Stop as soon as the picked node is the target (or nothing reachable is left).
5. Relax neighbours in adjacency order, updating distance and previous node
   only on a **strictly smaller** distance.
6. Rebuild the path by following previous nodes back from the target.

Any different tie-break (e.g. a priority queue, `<=`, or a different node order)
can pick a different equal-cost route and trigger false deviation alerts.

Heading and turns follow `computeHeading()` / `computeTurn()` in the same file:
+y is north, +x is east, and a move with no x/y change (elevator) keeps the
current heading.

### Driving

The robot has a single drive motor, so it never turns. It is set down facing
away from the dock (`ROBOT_HEADING` in `config.h`, east on our farm), so it can
back onto the charger, and `heading` stays that way. To go the other way it drives
backward (`computeTurn()` gives a U-turn). An edge to the side (a left or
right turn) can't be driven yet: see Faults.

An elevator ride (edges with no x/y change): the robot stays put while the
elevator moves, for `ELEVATOR_WAIT_MS` (in `config.h`) per level, then drives
off the opposite way to how it drove onto the elevator, until it reads the
elevator's tag on the new level. Before the wait it creeps onto the platform
to its end wall (see "ToF approach"). A path through several levels (e.g.
`elev-1-L0` to `elev-1-L2`) is one ride: it only drives off at the last level.
"How it drove on" is the drive direction when the robot read the elevator tag
it's leaving from. The tag it drives off onto after a ride doesn't count: the
elevator is behind it there, so sent straight back it drives on the way it
came off.

**Manual elevator (the default).** With `MANUAL_ELEVATOR` on in `config.h` the
ride isn't timed: the robot stays on the platform, for as long as it takes,
until an operator sends `elevator_arrived`, then drives off as above. The
dashboard shows its **Elevator arrived** button on the farm network while the
robot is on the elevator, unless built with `NEXT_PUBLIC_MANUAL_ELEVATOR=false`.
Change both together: a robot with the flag and a dashboard without it leaves
the robot on the elevator with no button to release it. With both off, the
ride is timed by `ELEVATOR_WAIT_MS`.

### Hand elevator

With `HAND_ELEVATOR` on in `config.h` (for while the elevator can't be
trusted) the robot never drives onto or off the elevator itself. A route that
rides it stops on the tag before it (cp-11, logging `waiting at cp-11: drive
it onto the elevator by hand`) and keeps its status and task. An operator
takes manual control (the controller, or the dashboard's jog, on a dock trip
too), drives it onto the platform, rides down and drives it
off. The elevator tags only update its position, and on one the manual
timeout waits, so letting go during the ride doesn't hand it back. Once off
(cp-02), resume or the manual timeout continues the route from there. Resumed
on the elevator, it stops again (`drive it off the elevator by hand`). With it
on, `MANUAL_ELEVATOR` never applies; build the dashboard with
`NEXT_PUBLIC_MANUAL_ELEVATOR=false` so it doesn't offer **Elevator arrived**.
With the robot never driving toward an elevator tag, `END_WALL_ASSIST` only
covers the dock. The simulator doesn't model it: it times the ride.

### Passive elevator

With `"passive_elevator": true` in `topology.json` (`GRAPH_PASSIVE_ELEVATOR` in
the generated flash graph), the elevator rests on its top level and only
carries a robot down, returning up once it gets off. The robot never drives a
route that rides it any other way: up, or boarding below the top of its shaft
(`needs_active_elevator()` in `utils/nav_helpers`, mirroring
`needsActiveElevator()` in `navigation.ts`). The orchestrator refuses such
tasks too, but the robot re-plans on its own, so it checks every route it
plans:

- `navigate` (its own route or the orchestrator's path): `task_failed`, and
  it stays as it was.
- Re-planning a task it holds: leaving `manual` (resume or the timeout),
  `resume` after a stop, recovering from an error, carrying on after charging,
  or a tag off its path. It may have been carried to another level meanwhile.
  `task_failed` and `idle` (for a kept task too), without moving.
- `return_to_dock` and the forced return to the dock: ignored (or
  `task_failed` for a dock task), so it stays put rather than drive at an
  empty shaft. Riding down to the dock is allowed, so this only happens on a
  level below the top that isn't the dock's.

The event's detail names what was refused: `cp-11 needs the elevator to go up
(passive elevator)` for a `navigate`, `the dock needs the elevator to go up
(passive elevator)` for a dock trip, and `needs the elevator to go up (passive
elevator)` for a task it re-plans.

### ToF approach

The robot slows to `APPROACH_SPEED` once the obstacle sensor on the side it's
driving toward reads inside `SLOW_ZONE_CM`, and stays slow until the next edge.
That's for anything ahead, so it also stops more accurately at
`OBSTACLE_STOP_CM` for a real obstruction.

The elevator needs it much closer: about 2 cm from the end wall. Only **after
reading its tag**, the nav task lowers the stop distance for that side
(`ELEVATOR_STOP_CM`) and creeps in at `APPROACH_SPEED` until the sensor reads
it. The dock is closer still, under the sensor's range, so docking ignores the
rear sensor and backs on at `DOCK_SPEED` until the charge contact. Before the tag, anything inside
`OBSTACLE_STOP_CM` is a real obstruction, so a person standing at the elevator
isn't driven up to. That means each elevator and dock tag must be read while
the end wall is still more than `OBSTACLE_STOP_CM` away; otherwise the robot
stops short of the tag.

- **Elevator:** it creeps onto the platform the way it drove on, then rides.
- **Dock:** it backs on (it faces away from the dock) until the charger
  contact, which stops the motors. The robot only reads the contact while
  docking or charging.
- If the end wall or the contact isn't reached within `APPROACH_TIMEOUT_MS`
  of driving, the robot faults (see Faults). So does a creep onto the
  elevator on a distance sensor that has stopped working for that long: its
  held obstacle flag would otherwise keep the robot there for good.

The sensor task owns the obstacle flags; the nav task only sets each side's
stop distance (`g_obstacle_front_stop_cm`, `g_obstacle_rear_stop_cm`). When it
changes, the sensor task judges the next reading against it straight away, so
a robot stopped a few cm from the wall can creep the rest of the way in.

## Survival overrides

Checked at the top of every navigation loop, before any other logic. They
override orchestrator commands except `stop`: an operator stopped the robot on
purpose, so a stopped robot stays stopped and only the motor cutoff applies.

- **Battery:** three levels, at or below the value. The forced return is set
  **below** the orchestrator's `battery_low_pct` (20%) so the orchestrator
  handles normal charging (in `stopped` and `manual`, only the motor cutoff
  applies):
  - warn at 20%: publish `battery_low`, once until the next charge completes (at any level)
    (not while docking or charging);
  - force return to dock at 15%: publish `battery_critical` and go to the dock,
    keeping the task. Once per drop: again only after reaching the charger
    or rising above 20%, so a robot that faults on the way (e.g. a dock that
    can't charge) stays in `error` instead of retrying every loop;
  - kill motors at about 5%, in every status. They stay off until the battery
    is back above 15%, so noise near the cutoff can't toggle them.
    `BATTERY_FAILSAFE = false` in `config.h` turns this cutoff off, for bench
    tests only;
  - a reading under 6 V (`BATTERY_UNPLUGGED_V`) isn't the pack but a loose
    divider wire (or a bench with the pack off): these checks and the charge
    logic pause until a real reading is back, rather than cutting the motor,
    and telemetry keeps the last good `battery_pct`.
- **Obstacle:** two VL53L4CX sensors, front and rear, each on its own I2C bus
  (they share one fixed address). The sensor task sets a front and a rear
  obstacle flag, and the motor task stops (easing off over `STOP_RAMP_MS`)
  only on the flag for the side it's driving toward, so the robot can still
  back away from an obstacle in
  front. Telemetry `obstacle_cm` comes from the sensor on the side of the last
  drive direction: front, or rear after reversing (kept while stopped). Note
  this is the drive direction, not `heading`, which doesn't change when the
  robot reverses. It's `null` when nothing in range has given a distance the
  sensor trusts for `TOF_HOLD_MS` (3 s); in a shorter gap (a near target
  just left, or a weak far one) it keeps the last good distance, judged
  like a reading: a near obstacle keeps its flag. The robot keeps its status (e.g. `en_route`) and publishes
  `obstacle_detected` once, also when a jog runs into it in `manual`. If it is
  still blocked after a timeout, it publishes `path_blocked` and keeps waiting.
  The orchestrator only raises alerts for these.

### Faults

- **Missed tag:** if the next tag isn't read within a timeout, stop, publish
  `error` and report `error`, keeping `task_id` and the last known node. When a
  known tag is read again, publish `recovery`, re-plan from that node and
  continue. Toward an end of the track (a tag with no node beyond it that
  way, or just before an elevator that is: cp-02 and cp-11 heading east,
  water-12 heading west, the dock) it's `MISSED_TAG_END_TIMEOUT_MS` instead,
  measured on the track, where there may be no track for the full run. With `END_WALL_ASSIST` on, the dock or
  end-of-track elevator wall read where it should be from its tag stands in for that tag.
- **Target passed twice:** a tag off the path re-plans the trip (past a missed
  target, it drives back to it). A second re-plan in one trip, the target
  missed on the way back too, faults the same way (`missed tag: passed
  <node> again`) rather than drive back and forth past it. A tag read
  doesn't recover this one (it would only send the robot back past the
  target): `navigate`, `return_to_dock` or manual control does. Each
  `navigate` starts a new trip.
- **Approach not finished:** the elevator or dock end wall isn't reached
  within a timeout, or the distance sensor it creeps in on isn't working
  (`rear distance sensor not working`). The robot faults the same way.
- **Can't dock:** no charger contact within `APPROACH_TIMEOUT_MS` of backing
  on: the charger is off or the pads don't touch, which the robot can't fix
  (`couldn't get onto the dock`). It faults the same way, and the
  orchestrator raises a critical alert for the `error`.
- **Turn needed:** turns are a placeholder: an edge whose next node is to
  the side (neither ahead nor behind) faults the same way.
- **Motor cutoff:** whenever the robot is driving itself with the motors cut
  off (battery at or below about 5%), it faults the same way, rather than
  waiting forever. Not while charging.

### No Pi heartbeat watchdog

The firmware does **not** expect heartbeats from the Pi, and losing the Pi is
not a reason to return to dock. The robot keeps working on its current task
until the battery thresholds send it to charge. When the connection returns, it
reports its real state and the orchestrator adopts it.

## Manual control

Two sources can drive the robot by hand. Both put it in `manual`, where it
reports `manual`, keeps `task_id` (and any kept task), and stops following its
path. The orchestrator gives a `manual` robot no work, never sends it to the
dock, and drops its planned route so the tags it passes aren't reported as
deviations.

Passing over its task's target by hand (in `manual`, or pushed while
`stopped`) doesn't start the action. But a task with no duration (nothing
to do at the target, such as the dashboard's "Go to") is done once the robot
is on that tag, however it got there: it publishes `task_complete` there and
then, so leaving manual or the stop doesn't drive it back. A task with work
to do there is picked back up as below.

- **Dashboard (`jog`):** each held button sends a `jog` every 150 ms, well
  under the 500 ms pulse, so the robot drives smoothly while the button is held
  even when WiFi power saving delays a message by a few hundred ms, and stops
  within 500 ms of release, or of the messages stopping. Jogging is only
  offered on the farm network (the orchestrator rejects jogs that come through
  Supabase).
- **Bluetooth controller:** the strongest override, since its operator is at
  the robot. Any drive input from the paired controller puts the robot in
  `manual` from any state: a dock trip (as the dashboard's `jog` can), and
  `initializing` too, creeping for its first tag or after giving up,
  so an operator can drive a robot that rebooted off the farm with no tag to
  find. Until it reads a tag the robot accepts only `stop`, `resume` and
  driving by hand. The stick drives at a speed from how far it's pushed
  (`PAD_MIN_SPEED` to `PAD_MAX_SPEED`), each input for only `PAD_PULSE_MS`
  (250 ms), so letting go or losing the controller stops the robot quickly.
  The obstacle stop and the motor cutoff still apply.
- **Both:** anything ahead inside `SLOW_ZONE_CM` slows a jog or drive to
  `APPROACH_SPEED` for the rest of its pulse, as when following an edge.

**Timeout:** a manual session from either source ends by itself after
`MANUAL_TIMEOUT_MS` (5 s, in `config.h`) without a `jog` or controller input;
each input restarts the timer. `resume` ends it early. A dashboard operator who
lets go for longer than the timeout hands the robot back automatically, and the
dashboard asks for confirmation again before the next session.

**Leaving manual** (`resume` or the timeout):

1. Take `current_node`, the last tag read, as the robot's position, even if
   the operator left it a little past that tag. It doesn't look for a tag
   first. If it was in `error`, publish `recovery`.
2. Go back to what it was doing:
   - a task (`task_id`, or a kept task): re-plan from `current_node` and
     continue (`en_route`). If it was `working`, the action restarts on arrival.
     If the target can't be reached any more, publish `task_failed` and go
     `idle`, since `idle` never holds a task.
   - a dock trip: re-plan to the dock and continue.
   - `stopped` before the session: on a timeout, back to `stopped` (the stop
     latch is kept); `resume` clears the latch and continues the task instead.
   - nothing: `idle`.

**Safety in manual:** the obstacle flag still stops the motors, and a jog
that runs into an obstacle publishes `obstacle_detected` (then `path_blocked`),
so an operator who didn't see it knows why the robot stopped. Battery
survival is limited to the motor cutoff (about 5%): there is no forced return to
dock while an operator is driving, but `battery_critical` is still published.
The forced return applies again once the robot leaves manual.

## Time

The robot does not need clock sync. The Pi timestamps messages when it
receives them and ignores the robot's `timestamp` for liveness. The firmware only
measures elapsed time (`millis()`) for durations such as `duration_ms` and
missed-tag timeouts. `timestamp` in payloads may be `millis()`.

## TBD

- Missed-tag and path-blocked timeout values
- ToF approach distances and speeds, and where the elevator and dock tags go
- Battery ADC calibration curve
- Turns (single drive motor: an edge to the side faults for now)
- `harvest` action
- Graph updates from the orchestrator (the only case where the robot would
  write to flash)
