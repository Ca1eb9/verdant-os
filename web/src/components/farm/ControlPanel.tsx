"use client";

import {
  useCallback,
  useEffect,
  useMemo,
  useRef,
  useState,
  type KeyboardEvent,
  type PointerEvent,
  type ReactNode,
} from "react";
import { CommandError, type CommandRecord, type CommandRequest, type FarmDataSource } from "@/lib/farm/data-source";
import type { Scene } from "@/lib/farm/map/layout";
import { dijkstra, isPassiveElevator, needsActiveElevator, resolveNode, type NavGraph } from "@/lib/farm/navigation";
import { describeSchedule, describeTask, isStale, plantLabel, statusLabel, type RobotView } from "@/lib/farm/robots";
import type {
  ActionAtTarget,
  FarmTopology,
  GraphNode,
  JogDirection,
  NodeType,
  RobotCommand,
  RobotStatus,
} from "@/lib/farm/types";
import { useSignInRequired } from "@/components/auth/SignInContext";
import { usePreferences } from "@/components/preferences/PreferencesProvider";
import { nodeName, withNodeNames } from "@/lib/format";
import styles from "@/components/farm/ControlPanel.module.css";

const KEY_STORAGE = "verdantos:operator-key";
/** The section a reply shows in: the one whose button sent the command, so it's in view */
type MessageAt = "quick" | "task" | "manual" | "send" | "key";
const MESSAGE_AT: Partial<Record<RobotCommand["command"], MessageAt>> = {
  cancel: "task",
  clear_queue: "task",
  navigate: "send",
  jog: "manual",
  connect_controller: "manual",
  disconnect_controller: "manual",
};
const POLL_MS = 5_000;
/**
 * After a command goes out, the buttons stay disabled until the robot's state
 * shows a change (status, task, queue, controller) or this long has passed:
 * remotely that news comes through Supabase, slower than on FarmNet.
 */
const COMMAND_SETTLE_MS = 2_000;
/**
 * Resend while a jog button is held, well under the robot's 500 ms pulse: its
 * WiFi power saving (needed alongside Bluetooth) can hold a message back for
 * 100-300 ms, and a late one lets the pulse run out mid-drive.
 */
const JOG_REPEAT_MS = 150;
/** Same as MANUAL_TIMEOUT_MS on the robot: a session ends after this long without a jog */
const MANUAL_TIMEOUT_S = 5;
/** Same as PAD_CONNECT_WINDOW_MS on the robot: how long it looks for its controller */
const RC_WINDOW_S = 10;
/**
 * Also offer jog before the robot's first tag (initializing, or stopped or in
 * manual with no node), e.g. to drive it onto one. The robot accepts it
 * either way. Fixed at build time (dashboard.env, web/.env.local).
 */
const JOG_WHILE_INITIALIZING = process.env.NEXT_PUBLIC_JOG_WHILE_INITIALIZING === "true";
/**
 * The robots are built with MANUAL_ELEVATOR (firmware config.h, on by
 * default): they stay on the elevator until the operator says it has arrived.
 * Offers that button unless built with NEXT_PUBLIC_MANUAL_ELEVATOR=false.
 */
const MANUAL_ELEVATOR = process.env.NEXT_PUBLIC_MANUAL_ELEVATOR !== "false";
/** States the robot accepts a jog in */
const JOGGABLE: RobotStatus[] = [
  "idle", "en_route", "working", "stopped", "error", "manual", "returning_to_dock", "docking", "charging",
];
const SHOWN_JOGGABLE: RobotStatus[] = JOG_WHILE_INITIALIZING ? [...JOGGABLE, "initializing"] : JOGGABLE;

const ACTIONS: Record<NodeType, ActionAtTarget[]> = {
  water: ["water", "idle"],
  checkpoint: ["grow", "harvest", "idle"],
  dock: ["charge"],
  elevator: [],
};

/**
 * Same as the robot's DEFAULT_*_MS (firmware config.h): how long an action
 * lasts when the Duration field is left empty. Charge ends when charged.
 */
const DEFAULT_DURATION_MIN: Partial<Record<ActionAtTarget, number>> = {
  water: 1,
  grow: 10,
  harvest: 0,
  idle: 0,
};

/** The Duration field's hint: what an empty one means, e.g. "Default (1 min)" */
function durationHint(action: ActionAtTarget | "") {
  const minutes = action ? DEFAULT_DURATION_MIN[action] : undefined;
  if (minutes === undefined) return "Default";
  return minutes ? `Default (${minutes} min)` : "Default (none)";
}

const ACTION_LABEL: Record<ActionAtTarget, string> = {
  water: "Water",
  grow: "Grow (lights)",
  harvest: "Harvest",
  charge: "Charge",
  idle: "Wait",
};

const COMMAND_LABEL: Record<RobotCommand["command"], string> = {
  navigate: "Go to",
  return_to_dock: "Return to dock",
  stop: "Stop",
  resume: "Resume",
  cancel: "Cancel task",
  jog: "Jog",
  connect_controller: "Connect to RC",
  disconnect_controller: "Disconnect RC",
  elevator_arrived: "Elevator arrived",
  charge_complete: "Charge complete",
  clear_queue: "Clear queue",
};

function readKey() {
  try {
    return window.localStorage.getItem(KEY_STORAGE) ?? "";
  } catch {
    return "";
  }
}

function storeKey(value: string) {
  try {
    if (value) window.localStorage.setItem(KEY_STORAGE, value);
    else window.localStorage.removeItem(KEY_STORAGE);
  } catch {
    // storage blocked: the key lasts for this page view only
  }
}

export interface ControlPanelProps {
  source: FarmDataSource;
  topology: FarmTopology;
  graph: NavGraph;
  scene: Scene;
  robots: RobotView[];
  now: number;
  selectedRobotId: string | null;
  onSelectRobot: (robotId: string) => void;
  targetNodeId: string | null;
  onTargetChange: (nodeId: string | null) => void;
  /** Called after a command that moves the robot is accepted */
  onRouteStart: (robot: RobotView, targetNodeId: string) => void;
  onRouteClear: (robotId: string) => void;
  /** The farm map's card: the panel's sections are grouped around it */
  map: ReactNode;
}

export function ControlPanel({
  source,
  topology,
  graph,
  scene,
  robots,
  now,
  selectedRobotId,
  onSelectRobot,
  targetNodeId,
  onTargetChange,
  onRouteStart,
  onRouteClear,
  map,
}: ControlPanelProps) {
  const { fmt } = usePreferences();
  const robot = robots.find((r) => r.id === selectedRobotId);
  const online = Boolean(robot && !isStale(robot, now));
  const node = robot ? resolveNode(graph, robot.currentNode) : undefined;
  const target = targetNodeId ? graph.nodes.get(targetNodeId) : undefined;

  const [operatorKey, setOperatorKey] = useState("");
  const [keyDraft, setKeyDraft] = useState("");
  const [showKey, setShowKey] = useState(false);
  const [quickImmediate, setQuickImmediate] = useState(true);
  const [action, setAction] = useState<ActionAtTarget | "">("");
  const [durationMin, setDurationMin] = useState("");
  const [goImmediate, setGoImmediate] = useState(false);
  const [confirming, setConfirming] = useState(false);
  const [confirmingCancel, setConfirmingCancel] = useState(false);
  const [confirmingClear, setConfirmingClear] = useState(false);
  const [confirmingManual, setConfirmingManual] = useState(false);
  const [manualArmed, setManualArmed] = useState(false);
  const [jogging, setJogging] = useState<JogDirection | null>(null);
  const jogTimer = useRef<number | null>(null);
  const [busy, setBusy] = useState(false);
  // After a command: the robot's state it went out against, until that changes or COMMAND_SETTLE_MS
  const [settling, setSettling] = useState<{ robotId: string; state: string } | null>(null);
  const [clearingStations, setClearingStations] = useState(false);
  // Shown in the section the operator acted in
  const [message, setMessage] = useState<{ tone: "ok" | "error"; text: string; at: MessageAt } | null>(null);
  // After Connect to RC: the robot and when its search window ends, until it confirms
  const [rcWait, setRcWait] = useState<{ robotId: string; until: number } | null>(null);
  const [recent, setRecent] = useState<CommandRecord[]>([]);
  // Recent commands scroll in a window of fixed size, newest at the top: a
  // new command (or another robot's list) brings the top back into view
  const logRef = useRef<HTMLDivElement>(null);
  const newestCommandId = recent[0]?.id;
  useEffect(() => {
    logRef.current?.scrollTo({ top: 0, behavior: "smooth" });
  }, [newestCommandId]);
  // On FarmNet commands go straight to the broker, which only the farm network reaches
  const localMode = source.mode === "local";
  // Where operators sign in, their session authorizes commands instead of the key
  const signInRequired = useSignInRequired();
  const usesKey = !localMode && !signInRequired;
  const needsKey = usesKey && !operatorKey;

  useEffect(() => setOperatorKey(readKey()), []);

  // action list follows the target's node type
  const actions = target ? ACTIONS[target.type] : [];
  useEffect(() => {
    setAction(actions[0] ?? "");
    setConfirming(false);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [targetNodeId]);

  const task = robot?.task ?? null;
  const robotState = robot
    ? [robot.status, task?.id ?? "", robot.queuedTasks ?? "", robot.controllerConnected ?? ""].join("|")
    : "";
  useEffect(() => {
    if (!settling) return;
    const id = window.setTimeout(() => setSettling(null), COMMAND_SETTLE_MS);
    return () => window.clearTimeout(id);
  }, [settling]);
  useEffect(() => {
    if (settling && (settling.robotId !== selectedRobotId || settling.state !== robotState)) setSettling(null);
  }, [settling, selectedRobotId, robotState]);
  // Stop is never held back, not even while another command is being sent
  const locked = busy || settling !== null;
  const taskText = task ? robot?.taskLabel ?? describeTask(task, graph) : null;
  // a new robot or task needs a fresh confirmation
  useEffect(() => setConfirmingCancel(false), [selectedRobotId, task?.id]);
  // Only the orchestrator's state says what's queued (FarmNet; remotely it's
  // missing). A new robot or count needs a fresh confirmation, so the operator
  // confirms the number they see.
  const queued = robot?.queuedTasks;
  useEffect(() => setConfirmingClear(false), [selectedRobotId, queued]);

  const refreshRecent = useCallback(async () => {
    try {
      // jogs repeat while held; they'd flood the log
      const commands = await source.listRecentCommands(selectedRobotId ?? undefined);
      setRecent(commands.filter((cmd) => cmd.command.command !== "jog"));
    } catch {
      setRecent([]);
    }
  }, [selectedRobotId, source]);

  useEffect(() => {
    void refreshRecent();
    const id = window.setInterval(refreshRecent, POLL_MS);
    return () => window.clearInterval(id);
  }, [refreshRecent]);

  // targets grouped by aisle and level, in rail order
  const targetGroups = useMemo(() => {
    const groups: { label: string; nodes: GraphNode[] }[] = [];
    for (const aisle of scene.aisles) {
      scene.levels.forEach((level) => {
        const nodes = topology.nodes
          .filter((n) => n.y === aisle.y && n.z === level.z && ACTIONS[n.type].length)
          .sort((a, b) => a.x - b.x);
        if (nodes.length) groups.push({ label: `Aisle ${aisle.name} · L${level.id}`, nodes });
      });
    }
    return groups;
  }, [scene, topology]);

  const dockNode = useMemo(() => topology.nodes.find((n) => n.type === "dock"), [topology]);

  const send = async (request: CommandRequest, after?: () => void) => {
    if (!robot) return;
    const at = MESSAGE_AT[request.command.command] ?? "quick";
    if (needsKey) {
      setShowKey(true);
      setMessage({ tone: "error", text: "Enter the operator key (Robot control) to send commands.", at });
      return;
    }
    setBusy(true);
    setMessage(null);
    try {
      await source.sendCommand(request, operatorKey);
      setSettling({ robotId: robot.id, state: robotState });
      const target = request.command.target_node;
      setMessage({
        tone: "ok",
        text: target
          ? `Sent ${robot.id} to ${nodeName(target, graph)}.`
          : `${COMMAND_LABEL[request.command.command]} sent to ${robot.id}.`,
        at,
      });
      after?.();
      void refreshRecent();
    } catch (err) {
      const text = err instanceof Error ? withNodeNames(err.message, graph) : "Could not send the command.";
      if (usesKey && err instanceof CommandError && err.status === 401) setShowKey(true);
      setMessage({ tone: "error", text, at });
    } finally {
      setBusy(false);
    }
  };

  const status = robot?.status;
  // Before its first tag the robot can't plan a route; it can only be driven
  // by hand, which is offered here when JOG_WHILE_INITIALIZING is on
  const placed = Boolean(robot?.currentNode);
  const canStop = online;
  // queued unplaced, it would set off for the dock as soon as the robot read a tag
  const canDock = online && placed && status !== "docking" && status !== "charging" && Boolean(dockNode);
  const canResume = online && (status === "stopped" || status === "manual" || status === "idle");
  // Ends a dock trip as if it had charged: the robot carries on, or goes idle
  const canEndCharge = online && (status === "returning_to_dock" || status === "docking" || status === "charging");
  // Cancel works offline too: the orchestrator resends it when the robot reconnects.
  // A stop can't be cancelled; Resume releases the robot instead.
  const stopActive = task?.type === "stop";
  const canCancel = Boolean(task) && !stopActive;
  const cancelTitle = !task
    ? "This robot has no task to cancel."
    : stopActive
      ? "A stop is in progress and can't be cancelled. Use Resume to release the robot."
      : online
        ? `Cancels "${taskText}". The robot drops it right away.`
        : `Cancels "${taskText}". The robot is offline and drops it when it reconnects.`;
  // A passive elevator (topology passive_elevator) only carries robots down
  // from its top level: a target the robot would reach by riding it up can't
  // be sent. Judged from the robot's node, or the dock before its first tag,
  // as the orchestrator does; it refuses these too.
  const passiveElevator = isPassiveElevator(topology);
  const routeFrom = node?.id ?? dockNode?.id;
  // Out to the target, and back to the dock from it (to charge)
  const needsRideUp = (n: GraphNode) => {
    if (!passiveElevator || !routeFrom) return false;
    const routes = [dijkstra(graph, routeFrom, n.id), dockNode ? dijkstra(graph, n.id, dockNode.id) : null];
    return routes.some((route) => route && needsActiveElevator(graph, route));
  };
  const targetBlocked = target ? needsRideUp(target) : false;
  const blockedText = target
    ? `Not possible in this farm's setup: ${nodeName(target.id, graph)} needs the elevator to take the robot up, and it only carries robots down from its top level.`
    : "";
  const canGo = online && Boolean(target) && target?.id !== node?.id && Boolean(action) && !targetBlocked;

  const sendStop = () =>
    robot &&
    send({ robot_id: robot.id, command: { command: "stop", priority: "critical", immediate: quickImmediate } }, () =>
      onRouteClear(robot.id),
    );

  const sendDock = () =>
    robot &&
    send(
      { robot_id: robot.id, command: { command: "return_to_dock", priority: "critical", immediate: quickImmediate } },
      () => dockNode && onRouteStart(robot, dockNode.id),
    );

  // On the elevator: following a route whose next node from the elevator tag
  // it last read is the elevator on another level. Once it drives off it
  // reads that level's tag, and the next node is no longer an elevator.
  const rideTo = status === "en_route" ? robot?.task?.targetNode : status === "returning_to_dock" ? dockNode?.id : undefined;
  const nextHop = node?.type === "elevator" && rideTo ? dijkstra(graph, node.id, rideTo)?.[1] : undefined;
  const onElevator = localMode && online && graph.nodes.get(nextHop ?? "")?.type === "elevator";

  const sendElevatorArrived = () =>
    robot && send({ robot_id: robot.id, command: { command: "elevator_arrived", priority: "critical", immediate: true } });

  const sendResume = () =>
    robot && send({ robot_id: robot.id, command: { command: "resume", priority: "critical", immediate: true } });

  const sendEndCharge = () =>
    robot && send({ robot_id: robot.id, command: { command: "charge_complete", priority: "critical", immediate: true } });

  // The robot only looks for its Bluetooth controller when asked (or when it
  // can't reach the farm). Its telemetry says when one connects.
  const sendConnectRc = () =>
    robot &&
    send({ robot_id: robot.id, command: { command: "connect_controller", priority: "critical", immediate: true } }, () => {
      setMessage({
        tone: "ok",
        text: `${robot.id} is looking for its controller for ${RC_WINDOW_S} s: press the controller's Xbox button.`,
        at: "manual",
      });
      setRcWait({ robotId: robot.id, until: Date.now() + RC_WINDOW_S * 1000 });
    });

  // Telemetry's controller_connected turns false once it's dropped
  const sendDisconnectRc = () =>
    robot &&
    send({ robot_id: robot.id, command: { command: "disconnect_controller", priority: "critical", immediate: true } });

  // Asks the Pi to drop the FarmNet stations that no longer answer, which a
  // robot can't rejoin past until the access point ages them out by itself
  const clearStations = async () => {
    setClearingStations(true);
    setMessage(null);
    try {
      const dropped = await source.clearStaleStations();
      setMessage({
        tone: "ok",
        text: dropped
          ? `Cleared ${dropped} stale WiFi connection${dropped === 1 ? "" : "s"}. Robots can rejoin now.`
          : "No stale WiFi connections found.",
        at: "manual",
      });
    } catch (err) {
      const text = err instanceof Error ? err.message : "Could not clear stale WiFi.";
      setMessage({ tone: "error", text, at: "manual" });
    } finally {
      setClearingStations(false);
    }
  };

  // The search ends when the controller connects, or with the robot's window
  useEffect(() => {
    if (!rcWait) return;
    const waiting = robots.find((r) => r.id === rcWait.robotId);
    if (waiting?.controllerConnected) {
      setMessage({ tone: "ok", text: `Controller connected to ${rcWait.robotId}.`, at: "manual" });
      setRcWait(null);
    } else if (now >= rcWait.until) {
      setMessage({
        tone: "error",
        text: `${rcWait.robotId} didn't find its controller. Turn the controller on, press Connect to RC, then its Xbox button.`,
        at: "manual",
      });
      setRcWait(null);
    }
  }, [rcWait, robots, now]);
  // another robot: its own search, if any, isn't this panel's to report
  useEffect(() => setRcWait(null), [selectedRobotId]);

  // --- Manual control (farm network only) ---
  const inManual = status === "manual";
  const canJog =
    localMode && online && (placed || JOG_WHILE_INITIALIZING) && Boolean(status && SHOWN_JOGGABLE.includes(status));
  const manualTitle = !online
    ? "The robot is offline."
    : !placed && !JOG_WHILE_INITIALIZING
      ? "Not available until the robot has read a tag. Its Bluetooth controller can drive it."
      : canJog
      ? "Drive the robot with Forward and Back until you press Resume."
      : `Not available while the robot is ${statusLabel(status ?? "idle").toLowerCase()}.`;

  const stopJog = useCallback(() => {
    if (jogTimer.current !== null) {
      window.clearInterval(jogTimer.current);
      jogTimer.current = null;
    }
    setJogging(null);
  }, []);

  const sendJog = (robotId: string, direction: JogDirection) =>
    source
      .sendCommand({ robot_id: robotId, command: { command: "jog", direction, priority: "critical", immediate: true } }, operatorKey)
      .catch((err) => {
        stopJog();
        setMessage({
          tone: "error",
          text: err instanceof Error ? withNodeNames(err.message, graph) : "Could not send the command.",
          at: "manual",
        });
      });

  const startJog = (direction: JogDirection) => {
    if (!robot || !canJog || jogTimer.current !== null) return;
    setMessage(null);
    const robotId = robot.id;
    void sendJog(robotId, direction);
    jogTimer.current = window.setInterval(() => void sendJog(robotId, direction), JOG_REPEAT_MS);
    setJogging(direction);
  };

  // stop sending when the robot changes, can't be jogged, or the window loses focus
  useEffect(() => {
    stopJog();
    setManualArmed(false);
    setConfirmingManual(false);
  }, [selectedRobotId, stopJog]);
  useEffect(() => {
    if (!canJog) stopJog();
  }, [canJog, stopJog]);
  useEffect(() => {
    window.addEventListener("blur", stopJog);
    return () => {
      window.removeEventListener("blur", stopJog);
      stopJog();
    };
  }, [stopJog]);

  // once the robot leaves manual, the next session needs a fresh confirmation
  const wasManual = useRef(false);
  useEffect(() => {
    if (wasManual.current && !inManual) setManualArmed(false);
    wasManual.current = inManual;
  }, [inManual]);

  const holdProps = (direction: JogDirection) => ({
    onPointerDown: (event: PointerEvent<HTMLButtonElement>) => {
      if (event.button !== 0) return;
      event.currentTarget.setPointerCapture(event.pointerId);
      startJog(direction);
    },
    onPointerUp: stopJog,
    onPointerCancel: stopJog,
    onLostPointerCapture: stopJog,
    onKeyDown: (event: KeyboardEvent<HTMLButtonElement>) => {
      if ((event.key === " " || event.key === "Enter") && !event.repeat) {
        event.preventDefault();
        startJog(direction);
      }
    },
    onKeyUp: (event: KeyboardEvent<HTMLButtonElement>) => {
      if (event.key === " " || event.key === "Enter") stopJog();
    },
    onBlur: stopJog,
    onContextMenu: (event: { preventDefault: () => void }) => event.preventDefault(),
  });

  const sendCancel = () => {
    if (!robot || !task || !canCancel) return;
    if (!confirmingCancel) {
      setConfirmingCancel(true);
      return;
    }
    setConfirmingCancel(false);
    void send(
      { robot_id: robot.id, command: { command: "cancel", task_id: task.id, priority: "critical", immediate: true } },
      () => onRouteClear(robot.id),
    );
  };

  // Only the orchestrator acts on it, so it works with the robot offline too
  const canClear = localMode && queued !== undefined && queued > 0;
  const clearTitle = !canClear
    ? "No tasks are queued for this robot."
    : `Cancels the ${queued === 1 ? "task" : `${queued} tasks`} waiting for this robot. The current task and a pending stop stay. Cleared plant care counts as given, and the plant scheduler still queues what the plant needs next.`;

  const sendClear = () => {
    if (!robot || !canClear) return;
    if (!confirmingClear) {
      setConfirmingClear(true);
      return;
    }
    setConfirmingClear(false);
    void send({ robot_id: robot.id, command: { command: "clear_queue", priority: "critical", immediate: true } });
  };

  const sendGo = () => {
    if (!robot || !target || !action) return;
    // The Send card already says why
    if (targetBlocked) return;
    if (goImmediate && !confirming) {
      setConfirming(true);
      return;
    }
    const minutes = Number(durationMin);
    const command: CommandRequest["command"] = {
      command: "navigate",
      target_node: target.id,
      action_at_target: action,
      priority: goImmediate ? "high" : "normal",
      immediate: goImmediate,
    };
    if (durationMin && Number.isFinite(minutes) && minutes > 0) command.duration_ms = Math.round(minutes * 60_000);
    setConfirming(false);
    void send({ robot_id: robot.id, command }, () => {
      onRouteStart(robot, target.id);
      onTargetChange(null);
    });
  };

  const saveKey = () => {
    const value = keyDraft.trim();
    storeKey(value);
    setOperatorKey(value);
    setKeyDraft("");
    setShowKey(false);
    setMessage(value ? { tone: "ok", text: "Operator key saved on this device.", at: "key" } : null);
  };

  // A command's reply, in the card it came from
  const note = (at: MessageAt) =>
    message?.at === at ? (
      <p className={`${styles.message} ${message.tone === "error" ? styles.messageError : ""}`} role="status">
        {message.text}
      </p>
    ) : null;

  const aisleOf = (n: GraphNode | undefined) => (n ? scene.aisles.find((a) => a.y === n.y)?.name : undefined);

  const robotSection = (
    <section className={styles.section}>
      <div className={styles.sectionHead}>
        <span className="eyebrow">Robot</span>
        <span className={styles.count}>{robots.length} connected</span>
      </div>
      <select
        id="robot-select"
        className="controlSelect"
        value={robot?.id ?? ""}
        disabled={!robots.length}
        onChange={(event) => event.target.value && onSelectRobot(event.target.value)}
        aria-label="Robot"
      >
        {robots.length ? (
          robots.map((r) => (
            <option key={r.id} value={r.id}>
              {r.id} · {isStale(r, now) ? "Offline" : statusLabel(r.status)}
            </option>
          ))
        ) : (
          <option value="">No robots online</option>
        )}
      </select>

      <dl className={styles.facts}>
        <div>
          <dt>Status</dt>
          <dd>
            <span className={`${styles.pill} ${online ? styles[`st_${status}`] ?? "" : styles.offline}`}>
              {robot ? (online ? statusLabel(robot.status) : "Offline") : "—"}
            </span>
          </dd>
        </div>
        <div>
          <dt>Battery</dt>
          <dd>{robot ? `${Math.round(robot.batteryPct)}%` : "—"}</dd>
        </div>
        <div>
          <dt>Position</dt>
          <dd>{node ? `${nodeName(node.id, graph)} · Aisle ${aisleOf(node)}` : robot ? "Unknown" : "—"}</dd>
        </div>
        <div>
          <dt>Last seen</dt>
          <dd>{robot ? fmt.time(robot.lastSeen) : "—"}</dd>
        </div>
        <div>
          <dt>Air temperature</dt>
          <dd>{robot?.temperatureC !== undefined ? fmt.temp(robot.temperatureC) : "—"}</dd>
        </div>
        <div>
          <dt>Air humidity</dt>
          <dd>{robot?.humidityPct !== undefined ? `${Math.round(robot.humidityPct)}%` : "—"}</dd>
        </div>
        <div>
          <dt>Controller</dt>
          <dd>
            {robot?.controllerConnected === undefined ? "—" : robot.controllerConnected ? "Connected" : "Not connected"}
            {robot?.controllerConnected && robot.controllerBatteryPct !== undefined ? (
              <ControllerBattery pct={robot.controllerBatteryPct} />
            ) : null}
          </dd>
        </div>
        <div className={styles.wide}>
          <dt>Plant schedule</dt>
          <dd>
            {robot?.schedule ? (
              <>
                {plantLabel(robot.schedule)}
                {describeSchedule(robot.schedule, graph).map((line) => (
                  <small key={line} className={styles.factNote}>{line}</small>
                ))}
              </>
            ) : robot?.schedule === null ? "None" : "—"}
          </dd>
        </div>
      </dl>
    </section>
  );

  const quickSection = (
    <section className={styles.section}>
      <span className="eyebrow">Quick actions</span>
      <button type="button" className={`${styles.btn} ${styles.stop}`} disabled={!canStop} onClick={sendStop}>
        Stop
      </button>
      <div className={styles.pair}>
        <button type="button" className={styles.btn} disabled={!canResume || locked} onClick={sendResume}>
          Resume
        </button>
        <button type="button" className={styles.btn} disabled={!canDock || locked} onClick={sendDock}>
          Return to dock
        </button>
      </div>
      <span
        className={styles.tip}
        title={
          canEndCharge
            ? "Ends charging now: the robot carries on with its task, or goes idle."
            : "Only while the robot is going to the dock, docking or charging."
        }
      >
        <button type="button" className={styles.btn} disabled={!canEndCharge || locked} onClick={sendEndCharge}>
          Charge complete
        </button>
      </span>
      {MANUAL_ELEVATOR && onElevator ? (
        <span
          className={styles.tip}
          title="Press once the elevator has stopped at the robot's next level and it is safe to drive off. The robot waits on the elevator until then."
        >
          <button type="button" className={styles.btn} disabled={locked} onClick={sendElevatorArrived}>
            Elevator arrived
          </button>
        </span>
      ) : null}
      {/* right under the buttons, so it shows where the operator is looking */}
      {note("quick")}
      <label className={styles.check}>
        <input
          id="quick-immediate"
          type="checkbox"
          checked={quickImmediate}
          onChange={(event) => setQuickImmediate(event.target.checked)}
        />
        <span>
          Send Stop and Return to dock as <strong>immediate</strong>
          <small>Off: added to the robot&apos;s task queue at critical priority. Resume is always immediate.</small>
        </span>
      </label>
    </section>
  );

  const taskSection = (
    <section className={styles.section}>
      <div className={styles.sectionHead}>
        <span className="eyebrow">Current task</span>
        {task ? <span className={styles.count}>{task.id.slice(0, 8)}</span> : null}
      </div>
      <p className={task ? styles.taskText : styles.muted}>{robot ? taskText ?? "No task" : "—"}</p>
      {/* the wrapper carries the tooltip, since disabled buttons don't get hover events everywhere */}
      <span className={styles.tip} title={cancelTitle}>
        <button
          type="button"
          className={`${styles.btn} ${confirmingCancel ? styles.confirm : styles.caution}`}
          disabled={!canCancel || locked}
          onClick={sendCancel}
        >
          {confirmingCancel ? "Confirm: cancel current task" : "Cancel task"}
        </button>
      </span>
      {stopActive ? <p className={styles.muted}>Stop in progress. Use Resume to release the robot.</p> : null}
      {confirmingCancel ? (
        <button type="button" className={styles.linkBtn} onClick={() => setConfirmingCancel(false)}>
          Keep task
        </button>
      ) : null}
      {localMode && queued !== undefined ? (
        <>
          <span className={styles.tip} title={clearTitle}>
            <button
              type="button"
              className={`${styles.btn} ${confirmingClear ? styles.confirm : styles.caution}`}
              disabled={!canClear || locked}
              onClick={sendClear}
            >
              {confirmingClear
                ? `Confirm: cancel ${queued === 1 ? "1 queued task" : `${queued} queued tasks`}`
                : `Clear queue (${queued})`}
            </button>
          </span>
          {confirmingClear ? (
            <button type="button" className={styles.linkBtn} onClick={() => setConfirmingClear(false)}>
              Keep queue
            </button>
          ) : null}
        </>
      ) : null}
      {note("task")}
    </section>
  );

  const keySection = usesKey ? (
    <section className={styles.section}>
      {showKey ? (
        <form
          className={styles.keyForm}
          onSubmit={(event) => {
            event.preventDefault();
            saveKey();
          }}
        >
          <input
            id="operator-key"
            className="controlSelect"
            type="password"
            autoComplete="off"
            placeholder="Operator key"
            value={keyDraft}
            onChange={(event) => setKeyDraft(event.target.value)}
          />
          <button type="submit" className={styles.btn}>
            Save
          </button>
        </form>
      ) : (
        <button type="button" className={styles.linkBtn} onClick={() => setShowKey(true)}>
          {operatorKey ? "Change operator key" : "Set operator key"}
        </button>
      )}
      {note("key")}
    </section>
  ) : null;

  const manualSection = localMode ? (
    <section className={styles.section}>
      <div className={styles.sectionHead}>
        <span className="eyebrow">Manual control</span>
        {inManual ? <span className={`${styles.pill} ${styles.st_manual}`}>Manual</span> : null}
      </div>
      {inManual || manualArmed ? (
        <>
          <div className={styles.pair}>
            <button
              type="button"
              className={`${styles.btn} ${styles.jog} ${jogging === "backward" ? styles.jogActive : ""}`}
              disabled={!canJog}
              aria-pressed={jogging === "backward"}
              {...holdProps("backward")}
            >
              ◀ Back
            </button>
            <button
              type="button"
              className={`${styles.btn} ${styles.jog} ${jogging === "forward" ? styles.jogActive : ""}`}
              disabled={!canJog}
              aria-pressed={jogging === "forward"}
              {...holdProps("forward")}
            >
              Forward ▶
            </button>
          </div>
          <p className={styles.muted}>
            {canJog
              ? `Hold to drive; the robot stops within half a second of letting go. After ${MANUAL_TIMEOUT_S} s without input, or on Resume, it takes back control${task ? ` and continues ${taskText}` : ""}.`
              : manualTitle}
          </p>
        </>
      ) : confirmingManual ? (
        <>
          <button
            type="button"
            className={`${styles.btn} ${styles.confirm}`}
            disabled={!canJog}
            onClick={() => {
              setManualArmed(true);
              setConfirmingManual(false);
            }}
          >
            Confirm: take manual control
          </button>
          <p className={styles.muted}>
            {task
              ? `Pauses ${taskText} while you drive. It continues ${MANUAL_TIMEOUT_S} s after your last input, or on Resume.`
              : `The robot stays in manual until ${MANUAL_TIMEOUT_S} s after your last input, or until Resume.`}
          </p>
          <button type="button" className={styles.linkBtn} onClick={() => setConfirmingManual(false)}>
            Not now
          </button>
        </>
      ) : (
        <span className={styles.tip} title={manualTitle}>
          <button
            type="button"
            className={`${styles.btn} ${styles.caution}`}
            disabled={!canJog}
            onClick={() => setConfirmingManual(true)}
          >
            Take manual control
          </button>
        </span>
      )}
      {robot?.controllerConnected ? (
        <span className={styles.tip} title={!online ? "The robot is offline." : "The robot drops its controller."}>
          <button type="button" className={styles.btn} disabled={!online || locked} onClick={sendDisconnectRc}>
            Disconnect RC
          </button>
        </span>
      ) : (
        <span
          className={styles.tip}
          title={!online ? "The robot is offline." : `The robot looks for its controller for ${RC_WINDOW_S} s.`}
        >
          <button
            type="button"
            className={styles.btn}
            disabled={!online || locked || rcWait !== null}
            onClick={sendConnectRc}
          >
            {rcWait ? "Looking for controller…" : "Connect to RC"}
          </button>
        </span>
      )}
      <span className={styles.tip} title="For a robot that can't rejoin the farm's Wi-Fi after losing it.">
        <button type="button" className={styles.btn} disabled={clearingStations} onClick={clearStations}>
          {clearingStations ? "Clearing stale WiFi…" : "Clear stale WiFi"}
        </button>
      </span>
      {note("manual")}
    </section>
  ) : null;

  const sendSection = (
    <section className={styles.section}>
      <span className="eyebrow">Send to node</span>
      <label className={styles.field}>
        <span>Target</span>
        <select
          id="target-node"
          className="controlSelect"
          value={targetNodeId ?? ""}
          onChange={(event) => onTargetChange(event.target.value || null)}
        >
          <option value="">Pick on the map or choose…</option>
          {targetGroups.map((group) => (
            <optgroup key={group.label} label={group.label}>
              {group.nodes.map((n) => (
                <option key={n.id} value={n.id}>
                  {nodeName(n.id, graph)}{needsRideUp(n) ? " · elevator only goes down" : ""}
                </option>
              ))}
            </optgroup>
          ))}
        </select>
      </label>

      <div className={styles.pair}>
        <label className={styles.field}>
          <span>Action at target</span>
          <select
            id="target-action"
            className="controlSelect"
            value={action}
            disabled={!actions.length}
            onChange={(event) => setAction(event.target.value as ActionAtTarget)}
          >
            {actions.length ? (
              actions.map((a) => (
                <option key={a} value={a}>
                  {ACTION_LABEL[a]}
                </option>
              ))
            ) : (
              <option value="">—</option>
            )}
          </select>
        </label>
        <label className={styles.field}>
          <span>Duration (min)</span>
          <input
            id="target-duration"
            className="controlSelect"
            type="number"
            min={1}
            max={1440}
            step={1}
            inputMode="numeric"
            placeholder={durationHint(action)}
            value={durationMin}
            onChange={(event) => setDurationMin(event.target.value)}
          />
        </label>
      </div>

      <label className={styles.check}>
        <input
          id="go-immediate"
          type="checkbox"
          checked={goImmediate}
          onChange={(event) => {
            setGoImmediate(event.target.checked);
            setConfirming(false);
          }}
        />
        <span>
          Immediate
          <small>Interrupts the robot&apos;s current task instead of queueing behind it.</small>
        </span>
      </label>

      <button
        type="button"
        className={`${styles.btn} ${confirming ? styles.confirm : styles.primary}`}
        disabled={!canGo || locked}
        onClick={sendGo}
      >
        {confirming ? "Confirm: interrupt current task" : target ? `Send ${robot?.id ?? "robot"} to ${nodeName(target.id, graph)}` : "Send to node"}
      </button>
      {confirming ? (
        <button type="button" className={styles.linkBtn} onClick={() => setConfirming(false)}>
          Cancel
        </button>
      ) : null}
      {targetBlocked ? (
        <p className={`${styles.message} ${styles.messageError}`} role="status">
          {blockedText}
        </p>
      ) : null}
      {note("send")}
    </section>
  );

  const recentSection = (
    <section className={styles.section}>
      <div className={styles.sectionHead}>
        <span className="eyebrow" id="recent-commands-heading">
          Recent commands
        </span>
      </div>
      <div
        ref={logRef}
        className={styles.logWindow}
        role="region"
        aria-labelledby="recent-commands-heading"
        tabIndex={0}
      >
        {recent.length ? (
          <ol className={styles.log}>
            {recent.map((cmd) => (
              <li key={cmd.id}>
                <span className={`${styles.pill} ${styles[`cmd_${cmd.status}`]}`}>{cmd.status}</span>
                <span className={styles.logText}>
                  {COMMAND_LABEL[cmd.command.command] ?? cmd.command.command}
                  {cmd.command.target_node ? ` ${nodeName(cmd.command.target_node, graph)}` : ""}
                  {cmd.command.command === "cancel" && cmd.command.task_id ? ` ${cmd.command.task_id.slice(0, 8)}` : ""}
                  {cmd.command.immediate ? " · immediate" : ""}
                </span>
                <time>{fmt.time(cmd.issued_at, { date: false })}</time>
              </li>
            ))}
          </ol>
        ) : (
          <p className={styles.muted}>No commands yet.</p>
        )}
      </div>
    </section>
  );

  // The map first, so the reading and Tab order match the narrow layout; grid
  // areas put the rail left of it on wide pages
  return (
    <div className={styles.frame}>
      <div className={styles.layout}>
        <div className={styles.mapArea}>{map}</div>
        <aside className={`glassPanel ${styles.group} ${styles.side}`} aria-label="Robot control" data-keep-target>
          {robotSection}
          {quickSection}
          {taskSection}
          {keySection}
        </aside>
        <section
          className={`glassPanel ${styles.group} ${styles.console}`}
          aria-label="Robot commands"
          data-keep-target
        >
          {sendSection}
          <div className={styles.stack}>
            {manualSection}
            {recentSection}
          </div>
        </section>
      </div>
    </div>
  );
}

// The controller's battery after "Connected": an outline whose fill follows
// the level, in the text colour so it suits both themes, then the number
function ControllerBattery({ pct }: { pct: number }) {
  const level = Math.round(pct);
  return (
    <span className={styles.padBattery} title={`Controller battery ${level}%`}>
      <svg viewBox="0 0 24 12" aria-hidden="true">
        <rect x="0.75" y="0.75" width="20" height="10.5" rx="2" fill="none" stroke="currentColor" strokeWidth="1.5" />
        <rect x="21.5" y="3.5" width="2" height="5" rx="0.75" fill="currentColor" />
        <rect x="2.5" y="2.5" width={(16.5 * level) / 100} height="7" rx="1" fill="currentColor" />
      </svg>
      {level}%
    </span>
  );
}
