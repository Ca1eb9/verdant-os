"use client";

import Link from "next/link";
import { useMemo } from "react";
import { usePreferences } from "@/components/preferences/PreferencesProvider";
import { listAlerts, useFarmAlerts } from "@/hooks/useFarmAlerts";
import { useFarmTopology } from "@/hooks/useFarmLive";
import { withNodeNames } from "@/lib/format";
import styles from "@/components/dashboard/DashboardView.module.css";

const SHOWN_ALERTS = 4;

interface AlertRow {
  key: string;
  title: string;
  severity: "info" | "warning" | "critical";
  source: string;
  at: number;
}

/**
 * The newest open alerts from the farm's services (orchestrator, alert
 * engine): resolved ones, greyed out on the Alerts page, are left off.
 */
export function AlertsCard() {
  const { fmt } = usePreferences();
  const farmAlerts = useFarmAlerts();
  const { graph } = useFarmTopology();

  const rows = useMemo<AlertRow[]>(
    () =>
      listAlerts(farmAlerts ?? [])
        .filter(({ resolvedAt }) => resolvedAt === null)
        .slice(0, SHOWN_ALERTS)
        .map(({ alert }) => ({
          key: alert.alert_id,
          title: withNodeNames(alert.message, graph),
          severity: alert.severity,
          source: alert.source,
          at: alert.timestamp,
        })),
    [farmAlerts, graph],
  );

  return (
    <article className={`glassPanel ${styles.sensorCard} ${styles.alertsCard}`}>
      <div className={styles.sensorTop}>
        <h2 className={styles.sensorTitle}>Alerts</h2>
        <Link href="/alerts" className={styles.cardLink}>
          Open alerts →
        </Link>
      </div>

      {rows.length ? (
        <ul className={styles.robotList}>
          {rows.map((row) => (
            <li key={row.key} className={styles.metricTile}>
              <strong>{row.title}</strong>
              {/* the severity under the message, so the message gets the card's full width */}
              <div className={styles.metricLabelRow}>
                <span className={styles.metricLabel} suppressHydrationWarning>
                  {row.source} · {fmt.time(row.at)}
                </span>
                <span className={`${styles.robotState} ${styles[row.severity]}`}>{row.severity}</span>
              </div>
            </li>
          ))}
        </ul>
      ) : (
        <p className={styles.emptyNote}>
          {farmAlerts === null ? "Alerts aren't available here yet." : "No open alerts right now."}
        </p>
      )}
    </article>
  );
}
