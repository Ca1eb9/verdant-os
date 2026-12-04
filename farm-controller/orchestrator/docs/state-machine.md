# Orchestrator state machine

How the orchestrator tracks each robot and its tasks, as implemented in
`src/state-machine.ts` and `src/index.ts`. The robot's side of the contract is in
[docs/firmware-architecture.md](../../../docs/firmware-architecture.md).

The robot is the source of truth. The orchestrator does not advance a robot's
status on its own: every status comes from the robot's telemetry, except `lost`,
which the watchdog sets when a robot goes silent. What the orchestrator owns is
the **task lifecycle** and its **reactions** to what the robot reports.

Defaults below are from `orchestrator-config.json`:
`heartbeat_timeout_ms` 30 s, `command_ack_timeout_ms` 5 s, `battery_low_pct` 20,
`battery_assign_margin_pct` 10, `battery_critical_pct` 15, `max_task_retries` 2,
`task_retry_delay_ms` 60 s, `unknown_node_alert_count` 3, `battery_failsafe`
true. With `battery_failsafe` false (bench tests) the orchestrator never sends a
robot to the dock for low battery and assigns tasks at any charge; the critical
alert still goes, and the robot's own forced return at 15% still applies.

## 1. Robot status as tracked

```mermaid
stateDiagram-v2
    direction LR
    [*] --> Reported : first message from a new robot,<br/>or a task restored on startup<br/>(starts as initializing)

    state "Status reported by the robot" as Reported {
        direction LR
        initializing
        idle
        en_route
        working
        returning_to_dock
        docking
        charging
        stopped
        manual
        error
    }

    Reported --> lost : watchdog - no telemetry or event<br/>for heartbeat_timeout_ms<br/>[CRITICAL alert, task and path kept]
    lost --> Reported : any telemetry<br/>[INFO alert "Robot recovered", resolving the lost alert]
```

Inside the box the orchestrator copies `status` from every valid telemetry
message, so any status can follow any other; the robot decides. Events never
change the stored status. Telemetry and events both refresh `last_seen` (Pi
receive time).

### What the orchestrator does in each status

| Status | Assigns queued work | Low-battery `return_to_dock` | Path | Completes an assigned… |
|---|---|---|---|---|
| `idle` | Yes, every telemetry (needs a known node and no assigned task) | Battery ≤ low + margin (30%) | — | — |
| `en_route` | No | Battery ≤ low (20%) | Deviation alerts; entering `en_route` adds the route from the current node | — |
| `working` | No | Battery ≤ low (20%) | — | — |
| `returning_to_dock` | No | No (clears a pending dock request) | Kept | — |
| `docking`, `charging` | No | No (clears a pending dock request) | Kept | dock task |
| `stopped` | No | No | Kept | stop task |
| `manual` | No | No | Dropped (no deviation alerts) | — |
| `error`, `initializing` | No | No | Kept | — |
| `lost` (orchestrator only) | No | No | Kept | — |

The low-battery return is skipped while a stop task is queued or assigned for the
robot, and is sent once and only resent if the robot hasn't acted on it within
`command_ack_timeout_ms`.

A CRITICAL alert is raised once when the battery drops to `battery_critical_pct`,
in **every** status, including those with no low-battery return (`manual`,
`stopped`, …): "returning to dock" when the return is sent with it, otherwise
with the status. It's re-armed once the battery is back above `battery_low_pct`,
so voltage sag under load can't repeat it.

## 2. Task lifecycle

```mermaid
stateDiagram-v2
    [*] --> pending : queued remote command<br/>(navigate, stop, return_to_dock)
    [*] --> assigned : immediate navigate<br/>(dispatched at once)

    pending --> assigned : dispatched - robot idle, no task, node known,<br/>task pinned to it or unpinned, retry delay over,<br/>battery above low + margin (stop and dock exempt)
    pending --> completed : return_to_dock dispatched<br/>while the robot is at a dock node
    pending --> failed : navigate dispatched with no path to the target,<br/>or a route the passive elevator can't take
    pending --> cancelled : cancel with this task_id,<br/>or clear_queue for its robot (not a stop)

    state "Held by a robot" as Held {
        assigned --> in_progress : telemetry - robot working<br/>with this task_id
    }

    Held --> pending : dropped or replaced
    Held --> Finished : completed, failed<br/>or cancelled (see table)

    state "Finished" as Finished {
        completed
        failed
        cancelled
    }
    Finished --> [*]
```

Leaving "Held by a robot" (from `assigned` or `in_progress`):

| To | When |
|---|---|
| `completed` | `task_complete` event with this `task_id`; or telemetry `last_completed_task_id` equals it; or a stop task and the robot reports `stopped`; or a dock task and the robot reports `docking` / `charging` |
| `failed` | `task_failed` event with this `task_id`; or dropped more than `max_task_retries` times |
| `pending` | The robot reports `task_id: null` after `command_ack_timeout_ms` (retry counted; non stop/dock tasks wait `task_retry_delay_ms`); or replaced by an immediate navigate (not counted) |
| `cancelled` | `cancel` (not allowed for stop tasks). The robot is sent `cancel`, and again whenever it still reports the task |

Notes:

- A remote command whose id is already queued, assigned or among the last
  `completed_task_limit` finished tasks is ignored.
- Dispatch picks the first eligible task in priority order (critical, high,
  normal, low; oldest first). Tasks pinned to another robot don't block it.
- The robot keeps its `task_id` through dock trips, `stop`, `error` and `manual`,
  so none of those requeue a task by themselves; only a `null` `task_id` does.
- An immediate navigate goes through the same dispatch, so an immediate
  "charge" (a dock task) at a dock node completes straight away.
- A task becomes `in_progress` the first time the robot reports `working` on it,
  and stays `in_progress` through dock trips and pauses until it finishes. A
  requeue puts it back to `pending`.
- Queued, assigned and finished tasks are saved to `orchestrator-state.json` and
  restored on restart; restored assigned tasks are reconciled by the robot's
  next telemetry. Each robot's open lost, error and unexpected-path alerts are saved with them:
  a robot lost before a restart gets its "Robot recovered" alert on its first
  telemetry after it, resolving the saved one.

## 3. Telemetry handling

Runs for every telemetry message, in this order.

```mermaid
flowchart TD
    A[Telemetry on farm/robot/id/telemetry] --> B{Valid payload?}
    B -- no --> Z[Drop, log once per topic]
    B -- yes --> C[last_seen = receive time]
    C --> C1{current_node outside<br/>the topology?}
    C1 -- yes --> C2[Position unknown: no work.<br/>After unknown_node_alert_count in a row,<br/>WARNING alert: unexpected path, once]
    C1 -- known node --> C3[Resolve that alert if open]
    C3 --> D
    C2 --> D{Status becomes en_route<br/>and task has a target?}
    D -- yes --> E[Add route from current node<br/>to expected path]
    D -- no --> F
    E --> F[Copy status, node, battery, heading]
    F --> G{manual?}
    G -- yes --> H[Drop expected path]
    G -- no --> I
    H --> I{en_route with a path, on a new node<br/>that is not on the path?}
    I -- yes --> J[WARNING alert: deviated]
    I -- no --> K
    J --> K{Was lost?}
    K -- yes --> L[INFO alert: recovered,<br/>resolves the lost alert]
    K -- no --> M
    L --> M{Assigned task?}
    M -- no --> Q
    M -- yes --> M2{working on it and<br/>still assigned?}
    M2 -- yes --> M3[Mark in_progress]
    M2 -- no --> N
    M3 --> N{last_completed_task_id matches,<br/>or stop task and stopped,<br/>or dock task and docking/charging?}
    N -- yes --> O[Complete task]
    N -- no --> P{task_id null and<br/>grace period over?}
    P -- yes --> P2[Requeue, or fail after<br/>max_task_retries]
    P -- no --> Q
    O --> Q
    P2 --> Q
    Q{Returning, docking<br/>or charging?} -- yes --> Q2[Clear dock request]
    Q2 --> Q3[First drop to critical since above low?<br/>Arm the CRITICAL alert]
    Q -- no --> Q3
    Q3 --> R{battery_failsafe on, no stop pending,<br/>battery at threshold,<br/>idle / en_route / working?}
    R -- yes --> R1[Alert if armed: returning to dock]
    R1 --> S{Dock request sent<br/>within grace period?}
    S -- yes --> Y
    S -- no --> T[Send return_to_dock]
    T --> Y
    R -- no --> R2[Alert if armed, with the status]
    R2 --> U{idle?}
    U -- yes --> V[Assign next task]
    U -- no --> Y
    V --> Y{Robot still reports<br/>a cancelled task?}
    Y -- yes --> W[Resend cancel,<br/>at most once per grace period]
    Y -- no --> X[Save tasks, publish<br/>farm/robot/id/state if changed]
    W --> X
```

## 4. Events

Events are a fast path; telemetry corrects anything missed.

| Event | Effect |
|---|---|
| `task_complete` | Only if `task_id` matches the assigned task: complete it, request the next task |
| `task_failed` | Only if `task_id` matches: fail it, WARNING alert, request the next task |
| `error` | CRITICAL alert; task and path kept |
| `recovery` | INFO alert resolving the error alert; request the next task |
| `path_blocked` | WARNING alert (while stored status is `en_route`) |
| `charge_complete` | Re-arm the critical battery alert (any completed charge); request the next task (while stored status is `charging`) |
| `charge_stalled` | WARNING alert: the battery stopped rising while charging. The robot decides whether it leaves the charger |
| `arrived`, `task_started`, `dock_connected`, `battery_low`, `battery_critical`, `obstacle_detected` | No effect; status comes from telemetry |

"Request the next task" only assigns one if the stored status is `idle` and the
robot has no assigned task; otherwise the next `idle` telemetry does it.

## 5. Remote commands

From `farm/commands/local` (dashboard on the farm network) and
`farm/commands/remote` (Supabase bridge).

| Command | Handling |
|---|---|
| `navigate` | Unknown target or duplicate id: ignored. With a passive elevator, a target whose route rides it up or boards it below its top level, or from which the robot couldn't get back to the dock: refused, before an immediate one touches the current task. The route is judged from the robot's node; from the dock for a robot that hasn't read a tag, an unknown robot or a navigate with no `robot_id`, so an unpinned navigate to an upper level is always refused. Immediate: dispatched now, the current task goes back to the queue. Otherwise: queued, pinned to `robot_id` if given |
| `stop` | Immediate: sent to the robot(s). Otherwise: a stop task per robot (the dashboard sends it as critical), run when the robot is next idle ("pause after the current task"). A robot with no `current_node` yet (initializing) never takes queued work, so it gets the stop straight away |
| `return_to_dock` | Immediate: sent to the robot(s). Otherwise: a dock task per robot |
| `resume` | Always sent straight to the robot(s); also ends `manual` |
| `elevator_arrived` | Farm network only, like `jog`: sent straight to the named robot, never queued. |
| `charge_complete` | Always sent straight to the robot(s), like `resume`: ends a dock trip as if it had charged |
| `cancel` | Needs a `robot_id` or `task_id`. Cancels that queued or assigned task, or the robot's current task, including while `lost`. Refused for an assigned stop task (use `resume`) |
| `clear_queue` | Needs a `robot_id`. Cancels every task queued for that robot (pinned to it, not yet assigned), each as `cancel` would, so the plant scheduler counts cleared care as given. Keeps a queued stop (use `resume`) and the assigned task (use `cancel`). Never sent to the robot: queued tasks aren't on it, and if it ever reports one, telemetry sends it `cancel`. The dashboard offers it on FarmNet only; the Supabase bridge and the remote route don't accept it yet |
| `jog` | Only from `farm/commands/local` and for a known robot; sent straight to it, never queued |
| `connect_controller` | Same as `jog`: the robot looks for its Bluetooth controller for 10 s |
| `disconnect_controller` | Same as `jog`: the robot drops its Bluetooth controller |

`immediate` is read from the message or from inside `command`.

## 6. Plant scheduler

`src/scheduler.ts`. Each robot carries one plant, listed in `robot_plants`
(`robot_id`, `plant_type`, `water_node`, `grow_node`), with the care times
from `plant_schedules`. Every `scheduler_interval_ms` (60 s) it queues at most
one task per plant, pinned to its robot, with source `scheduler`:

| Order | Rule |
|---|---|
| 1 | A scheduler task for this robot is already queued or assigned: nothing |
| 2 | Its latest scheduler task failed less than `task_retry_delay_ms` ago (from when it failed): nothing |
| 3 | No `water` care within `water_interval_ms`: `water` at `water_node` for `water_duration_ms`, priority `normal` |
| 4 | `grow` care over the last `light_interval_ms` adds up to less than `light_duration_ms`: `grow` at `grow_node`, priority `low`, for the light still owed but never past the next watering |

**Care** is a task that completed on this robot (from any source, an
operator's included), or one of the scheduler's that an operator cancelled: a
cancel skips that care for one interval (a cancelled `grow` counts as its
duration of light). Light is credited when the task finishes.

It keeps no state of its own: rules 2 to 4 read the finished tasks and their
`completed_at` (when they completed, failed or were cancelled), which are
persisted, so a restart doesn't water twice. Finished tasks stamped after now
are ignored: the Pi has no clock battery and can start behind after a power
cut, and at worst that waters once extra. Charging still comes first: the
queue only assigns care to a charged robot.

At startup each `robot_plants` entry is checked (known plant type with a
schedule, `water_node` a water node, `grow_node` not an elevator or the dock,
both reachable from the dock, and with a passive elevator neither route
riding it up); a bad entry is logged and skipped. If
`scheduler_interval_ms` or `task_retry_delay_ms` isn't a positive number, the
scheduler doesn't run at all (logged as an error).
