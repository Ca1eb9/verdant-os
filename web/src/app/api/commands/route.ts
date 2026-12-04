import { randomUUID, timingSafeEqual } from "node:crypto";
import { NextResponse } from "next/server";
import { createClient } from "@supabase/supabase-js";
import { getSession, refuse } from "@/lib/auth";
import { FARM_ID_PATTERN } from "@/lib/farms";
import { getSupabaseReadConfig } from "@/lib/supabase-config";
import type { CommandRecord } from "@/lib/farm/data-source";
import type { ActionAtTarget, CommandType, RemoteCommand, RobotCommand, TaskPriority } from "@/lib/farm/types";

export const dynamic = "force-dynamic";

const TABLE = "remote_commands";
const COLUMNS = "id,robot_id,command,issued_by,issued_at,status,error";
const COMMANDS: CommandType[] = ["navigate", "return_to_dock", "stop", "resume", "cancel", "charge_complete"];
const PRIORITIES: TaskPriority[] = ["low", "normal", "high", "critical"];
const ACTIONS: ActionAtTarget[] = ["water", "grow", "harvest", "charge", "idle"];
const ID_PATTERN = /^[A-Za-z0-9._:-]{1,64}$/;
const MAX_DURATION_MS = 24 * 60 * 60 * 1000;
// Postgres foreign_key_violation: farm_id isn't in the farms table
const UNKNOWN_FARM = "23503";

function client(key: string, url: string) {
  return createClient(url, key, {
    auth: { persistSession: false, autoRefreshToken: false },
  });
}

function error(message: string, status: number) {
  return NextResponse.json({ error: message }, { status });
}

function operatorKeyMatches(provided: string | null) {
  const expected = process.env.OPERATOR_KEY;
  if (!expected || !provided) return false;
  const a = Buffer.from(provided);
  const b = Buffer.from(expected);
  return a.length === b.length && timingSafeEqual(a, b);
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null;
}

/** Validate the operator's request and build the RobotCommand the farm will receive */
function parseCommand(body: unknown): { farmId: string; robotId: string; command: RobotCommand } | string {
  if (!isRecord(body) || !isRecord(body.command)) return "Request body must include farm_id, robot_id and command.";
  const { farm_id: farmId, robot_id: robotId } = body;
  const raw = body.command;

  if (typeof farmId !== "string" || !FARM_ID_PATTERN.test(farmId)) return "farm_id is missing or invalid.";
  if (typeof robotId !== "string" || !ID_PATTERN.test(robotId)) return "robot_id is missing or invalid.";
  // too slow and lossy over Supabase; the local data source sends jogs on the farm network
  if (raw.command === "jog") return "Manual driving is only available on the farm network.";
  // for an operator at the robot; the orchestrator refuses it from Supabase too
  if (raw.command === "connect_controller") return "Connecting a controller is only available on the farm network.";
  if (raw.command === "disconnect_controller") return "Disconnecting a controller is only available on the farm network.";
  // for an operator who can see the elevator; the orchestrator refuses it from Supabase too
  if (raw.command === "elevator_arrived") return "Releasing a robot from the elevator is only available on the farm network.";
  if (!COMMANDS.includes(raw.command as CommandType)) {
    return "command must be navigate, return_to_dock, stop, resume, cancel or charge_complete.";
  }

  const type = raw.command as CommandType;
  const priority = PRIORITIES.includes(raw.priority as TaskPriority) ? (raw.priority as TaskPriority) : "normal";
  const command: RobotCommand = { command: type, priority, source: "remote" };

  if (typeof raw.immediate === "boolean") command.immediate = raw.immediate;
  // resume, cancel and charge_complete always take effect right away
  if (type === "resume" || type === "cancel" || type === "charge_complete") command.immediate = true;

  // cancel names the task, so a task that changed meanwhile isn't cancelled by mistake
  if (type === "cancel") {
    if (typeof raw.task_id !== "string" || !ID_PATTERN.test(raw.task_id)) return "cancel needs a task_id.";
    command.task_id = raw.task_id;
  }

  if (type === "navigate") {
    if (typeof raw.target_node !== "string" || !ID_PATTERN.test(raw.target_node)) {
      return "navigate needs a target_node.";
    }
    command.target_node = raw.target_node;
    if (raw.action_at_target !== undefined) {
      if (!ACTIONS.includes(raw.action_at_target as ActionAtTarget)) return "action_at_target is not a known action.";
      command.action_at_target = raw.action_at_target as ActionAtTarget;
    }
    if (raw.duration_ms !== undefined) {
      const ms = raw.duration_ms;
      if (typeof ms !== "number" || !Number.isInteger(ms) || ms <= 0 || ms > MAX_DURATION_MS) {
        return "duration_ms must be a whole number of milliseconds up to 24 hours.";
      }
      command.duration_ms = ms;
    }
  }

  return { farmId, robotId, command };
}

export async function GET(request: Request) {
  const refused = refuse(await getSession());
  if (refused) return refused;

  const config = getSupabaseReadConfig();
  if (!config.url || !config.key) {
    return NextResponse.json({ commands: [], error: "Supabase is not configured." });
  }

  const params = new URL(request.url).searchParams;
  const farmId = params.get("farm_id");
  if (!farmId || !FARM_ID_PATTERN.test(farmId)) {
    return NextResponse.json({ commands: [], error: "farm_id is missing or invalid." }, { status: 400 });
  }

  const robotId = params.get("robot_id");
  let query = client(config.key, config.url)
    .from(TABLE)
    .select(COLUMNS)
    .eq("farm_id", farmId)
    .order("issued_at", { ascending: false })
    .limit(10);
  if (robotId && ID_PATTERN.test(robotId)) query = query.eq("robot_id", robotId);

  const { data, error: readError } = await query;
  if (readError) return NextResponse.json({ commands: [], error: readError.message });
  return NextResponse.json({ commands: (data ?? []) as CommandRecord[] });
}

export async function POST(request: Request) {
  // a signed-in operator sends as themselves; with sign-in off, the operator key guards commands
  const session = await getSession();
  const refused = refuse(session);
  if (refused) return refused;
  if (!session) {
    if (!process.env.OPERATOR_KEY) {
      return error("Remote commands are turned off. Set OPERATOR_KEY on the server to enable them.", 503);
    }
    if (!operatorKeyMatches(request.headers.get("x-operator-key"))) {
      return error("Operator key is missing or wrong.", 401);
    }
  }

  const parsed = parseCommand(await request.json().catch(() => null));
  if (typeof parsed === "string") return error(parsed, 400);

  const config = getSupabaseReadConfig();
  if (!config.url || !config.key || !config.hasServiceRoleKey) {
    return error("Commands need SUPABASE_URL and SUPABASE_SERVICE_ROLE_KEY on the server.", 503);
  }

  const remote: RemoteCommand = {
    id: randomUUID(),
    robot_id: parsed.robotId,
    command: parsed.command,
    issued_by: session?.state === "signed-in" ? session.email : "dashboard",
    issued_at: Date.now(),
  };

  const { data, error: insertError } = await client(config.key, config.url)
    .from(TABLE)
    .insert({ ...remote, farm_id: parsed.farmId, status: "pending" })
    .select(COLUMNS)
    .single<CommandRecord>();

  if (insertError?.code === UNKNOWN_FARM) return error(`No farm "${parsed.farmId}" in Supabase's farms table.`, 400);
  if (insertError) return error(insertError.message, 502);
  return NextResponse.json({ command: data }, { status: 201 });
}
