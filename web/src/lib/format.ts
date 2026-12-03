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

const NODE_TYPE_NAMES: Record<string, string> = { cp: "CP", water: "Water", elev: "Elevator", dock: "Dock" };

/**
 * A node by name for the operator: "cp-01" is "CP-1-L1", "water-12"
 * "Water-2-L2", "elev-1-L1" "Elevator-1-L2", "dock-1" "Dock-1". The topology's
 * ids give the level as the first digit (cp, water) or the L suffix
 * (elevators), counted from 0; names count from 1, as levelName() does. Only
 * what's shown changes: the wire and the topology keep the ids. An id that
 * isn't named this way is shown as it is.
 */
export function nodeName(id: string) {
  let m = /^(cp|water)-(\d)(\d+)$/.exec(id);
  if (m) return `${NODE_TYPE_NAMES[m[1]]}-${Number(m[3])}-L${Number(m[2]) + 1}`;
  m = /^elev-(\d+)-L(\d+)$/.exec(id);
  if (m) return `Elevator-${Number(m[1])}-L${Number(m[2]) + 1}`;
  m = /^dock-(\d+)$/.exec(id);
  if (m) return `Dock-${Number(m[1])}`;
  return id;
}

/** Text from the farm (an alert, a robot's error) with its node ids named (nodeName) */
export function withNodeNames(text: string) {
  return text.replace(/\b(?:cp|water|elev|dock)-[0-9A-Za-z-]*[0-9A-Za-z]\b/g, nodeName);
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
