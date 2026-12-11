#!/usr/bin/env bash
# Drops FarmNet stations that stopped answering (farmnet-stations.service,
# docs/WIFI-SETUP.md). An ESP32 that resets or is reflashed leaves without
# saying so, and the Pi's WiFi chip keeps it listed as connected. Its join
# attempts then go unanswered (AUTH_EXPIRE on the robot), and they count as
# activity, so the stale entry never times out. This pings each station's IP,
# and asks it over ARP if that fails, every CHECK_S, and removes one that hasn't answered (or has had no
# DHCP lease) MISSES_TO_DROP checks in a row, so its next join works. A robot
# driven by its Bluetooth controller can miss one: its WiFi gets the radio less.
# After a miss the next check comes RECHECK_S later, so a robot that reset is
# still dropped within about 20 s and back before the orchestrator gives it up.
# A station that joined under JOIN_GRACE_S ago is left alone: it may not have
# its lease yet. The ping comes first: ARP's broadcasts are easily missed by a
# robot in WiFi power saving (on while its Bluetooth runs), a unicast ping
# waits at the access point until it wakes. ARP still covers laptops that
# block pings.
#
# AUTO_DROP=0 (in the unit) turns the timed checks off: stations are then
# only dropped when the dashboard asks.
#
# The local dashboard's "Clear stale WiFi" asks for a check now, which drops
# a station at its first miss: a request on
# REQUEST_TOPIC ({"id": "..."}) cuts the wait short, and the result goes out
# on RESULT_TOPIC ({"id": "...", "dropped": N}). That needs mosquitto-clients;
# without it, or with the broker down, it only checks every CHECK_S.
#
#   sudo bash scripts/farmnet-stations.sh              # runs until stopped
#   sudo bash scripts/farmnet-stations.sh --rounds 3   # three checks, then exit
#
# Needs iw and arping (sudo apt install iw iputils-arping), and for the
# dashboard's button mosquitto_sub and mosquitto_pub (mosquitto-clients).

set -uo pipefail

IFACE=wlan0
CHECK_S=10
MISSES_TO_DROP=3
RECHECK_S=3
JOIN_GRACE_S=15
LEASES=${LEASES:-/var/lib/misc/dnsmasq.leases}
IW=${IW:-iw}
ARPING=${ARPING:-arping}
PING=${PING:-ping}
AUTO_DROP=${AUTO_DROP:-1}
SLEEP=${SLEEP:-sleep}
MQTT_SUB=${MQTT_SUB:-mosquitto_sub}
MQTT_PUB=${MQTT_PUB:-mosquitto_pub}
REQUEST_TOPIC=farm/wifi/clear-stations
RESULT_TOPIC=farm/wifi/stations-cleared

log() { echo "[farmnet-stations] $*"; }

# The stations the access point lists, past JOIN_GRACE_S: one MAC per line
stations() {
  "$IW" dev "$IFACE" station dump 2>/dev/null | awk -v grace="$JOIN_GRACE_S" '
    $1 == "Station" { if (mac != "" && up >= grace) print mac; mac = tolower($2); up = grace }
    $1 == "connected" && $2 == "time:" { up = $3 + 0 }
    END { if (mac != "" && up >= grace) print mac }'
}

# The IP dnsmasq leased to a MAC, if any
lease_ip() { awk -v mac="$1" 'tolower($2) == mac { print $3; exit }' "$LEASES" 2>/dev/null; }

answers() {
  local ip
  ip=$(lease_ip "$1")
  [[ -n $ip ]] || return 1
  "$PING" -q -c 2 -w 3 -I "$IFACE" "$ip" >/dev/null 2>&1 ||
    "$ARPING" -q -c 2 -w 3 -I "$IFACE" "$ip" >/dev/null 2>&1
}

# Checks in a row each listed station hasn't answered, for those that missed
# the last one
declare -A misses=()

# Sets dropped: how many went this time. $1: misses that drop a station.
check() {
  local mac
  local -A seen=()
  dropped=0
  for mac in $(stations); do
    answers "$mac" && continue
    seen[$mac]=$(( ${misses[$mac]:-0} + 1 ))
    (( ${seen[$mac]} >= $1 )) || continue
    if "$IW" dev "$IFACE" station del "$mac" >/dev/null 2>&1; then
      unset 'seen[$mac]'
      log "dropped $mac: no answer"
      dropped=$((dropped + 1))
    else
      log "couldn't drop $mac ($IW dev $IFACE station del)"
    fi
  done
  # Only stations still listed and still missing: an answer, or leaving and
  # rejoining, starts the count again
  misses=()
  for mac in "${!seen[@]}"; do misses[$mac]=${seen[$mac]}; done
}

# Waits $1 seconds, or less when the dashboard asks; sets request to its id
# (empty when it didn't). mosquitto_sub exits 27 on its timeout.
wait_round() {
  local payload code
  request=
  if (( mqtt )); then
    # -R: a retained request (anyone on FarmNet can leave one) would otherwise
    # arrive at every subscribe and keep the checks running back to back
    payload=$("$MQTT_SUB" -h localhost -t "$REQUEST_TOPIC" -C 1 -R -W "$1" 2>/dev/null)
    code=$?
    if (( code == 0 )); then
      # Only an id of these characters is echoed back, so it can't break the JSON
      request=$(sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([A-Za-z0-9_-]\{1,64\}\)".*/\1/p' <<< "$payload")
      # A payload of several lines could give several ids
      [[ $request =~ ^[A-Za-z0-9_-]{1,64}$ ]] || request=
      [[ -n $request ]] || log "ignored a request without an id"
      return
    fi
    (( code == 27 )) && return
  fi
  "$SLEEP" "$1"  # no mosquitto_sub, or no broker: just wait
}

report() {
  "$MQTT_PUB" -h localhost -t "$RESULT_TOPIC" -m "{\"id\":\"$1\",\"dropped\":$2}" >/dev/null 2>&1 ||
    log "couldn't send the dashboard the result"
}

for cmd in "$IW" "$ARPING"; do
  if ! command -v "$cmd" >/dev/null; then
    log "$cmd not installed (sudo apt install iw iputils-arping): not checking stations"
    exit 1
  fi
done

mqtt=1
if ! command -v "$MQTT_SUB" >/dev/null || ! command -v "$MQTT_PUB" >/dev/null; then
  mqtt=0
  log "mosquitto-clients not installed: the dashboard's Clear stale WiFi won't work"
fi

rounds=-1
[[ ${1:-} == --rounds ]] && rounds=${2:-1}
if [[ $AUTO_DROP == 0 ]]; then
  log "AUTO_DROP=0: dropping $IFACE stations only when the dashboard asks"
else
  log "checking $IFACE stations every ${CHECK_S} s, dropping one after $MISSES_TO_DROP misses in a row"
fi
request=
while (( rounds != 0 )); do
  if [[ -n $request ]]; then
    check 1  # the dashboard asked: no waiting
  elif [[ $AUTO_DROP != 0 ]]; then
    check "$MISSES_TO_DROP"
  fi
  if [[ -n $request ]]; then
    log "checked for the dashboard: dropped $dropped"
    report "$request" "$dropped"
  fi
  (( rounds > 0 )) && rounds=$((rounds - 1))
  (( rounds != 0 )) && wait_round "$(( ${#misses[@]} ? RECHECK_S : CHECK_S ))"
done
exit 0
