import type { NavGraph } from "@/lib/farm/navigation";
import type { GraphNode, NodeType } from "@/lib/farm/types";

export function formatMetric(value: number, unit: string, precision = 1) {
  return `${new Intl.NumberFormat("en-US", {
    minimumFractionDigits: precision,
    maximumFractionDigits: precision,
  }).format(value)}${unit ? ` ${unit}` : ""}`;
}

/**
 * A level by name for the operator, counted from 1 as the farm map's L1 ("Level
 * 1" is z 0). The topology and the configs count from 0.
 */
export function levelName(level: number) {
  return `Level ${level + 1}`;
}

const NODE_TYPE_NAMES: Record<NodeType, string> = { checkpoint: "CP", water: "Water", elevator: "Elevator", dock: "Dock" };

/** A node's number in its id, as the topology names them (levels from 0), or null for an id named otherwise */
function nodeNumber(node: GraphNode) {
  const pattern = {
    checkpoint: `^cp-${node.z}([1-9]\\d*)$`,
    water: `^water-${node.z}([1-9]\\d*)$`,
    elevator: `^elev-([1-9]\\d*)-L${node.z}$`,
    dock: "^dock-([1-9]\\d*)$",
  }[node.type];
  const m = pattern ? new RegExp(pattern).exec(node.id) : null;
  return m ? Number(m[1]) : null;
}

/**
 * A node by name for the operator: "cp-01" is "CP-1-L1", "water-12"
 * "Water-2-L2", "elev-1-L1" "Elevator-1-L2", "dock-1" "Dock-1". The level is
 * the farm map's (z), counted from 1 like levelName(). An id the topology
 * names some other way keeps it, with its type and level ("cp-a01 (CP, L1)"),
 * and one that isn't in the map is shown as it is. Only what's shown changes:
 * the wire and the topology keep the ids.
 */
export function nodeName(id: string, graph: NavGraph) {
  const node = graph.nodes.get(id);
  if (!node) return id;
  const type = NODE_TYPE_NAMES[node.type] ?? node.type;
  const level = node.type === "dock" ? "" : `L${node.z + 1}`;
  const n = nodeNumber(node);
  if (n !== null) return level ? `${type}-${n}-${level}` : `${type}-${n}`;
  return level ? `${id} (${type}, ${level})` : `${id} (${type})`;
}

/**
 * Text from the farm (an alert, a command's error) with the map's node ids
 * named (nodeName). Ids that aren't in the map stay as they are, so an
 * unknown node's alert still shows the id to look for.
 */
export function withNodeNames(text: string, graph: NavGraph) {
  return text.replace(/\w(?:[\w-]*\w)?/g, (word) => (graph.nodes.has(word) ? nodeName(word, graph) : word));
}

export function average(values: number[]) {
  return values.reduce((sum, value) => sum + value, 0) / values.length;
}

/** How long ago, coarsely: "just now", "12s ago", "4m ago", "3h ago", "2d ago" */
export function formatAgo(ms: number) {
  const s = Math.max(0, Math.round(ms / 1000));
  if (s < 5) return "just now";
  if (s < 60) return `${s}s ago`;
  if (s < 3600) return `${Math.floor(s / 60)}m ago`;
  if (s < 86_400) return `${Math.floor(s / 3600)}h ago`;
  return `${Math.floor(s / 86_400)}d ago`;
}
