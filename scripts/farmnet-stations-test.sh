#!/usr/bin/env bash
# Tests farmnet-stations.sh against a fake iw and arping. No Pi or WiFi needed.
#
#   bash scripts/farmnet-stations-test.sh

set -uo pipefail
cd "$(dirname "$0")"
SCRIPT="$PWD/farmnet-stations.sh"
failures=0
check() {
  if [[ $2 == "$3" ]]; then echo "  ok   $1"; else echo "  FAIL $1: got '$2', want '$3'"; failures=$((failures + 1)); fi
}

FAKE=$(mktemp -d)
trap 'rm -rf "$FAKE"' EXIT
mkdir -p "$FAKE/bin"
# Stations listed in $FAKE/stations; `station del` appends to $FAKE/deleted
cat > "$FAKE/bin/iw" <<'FAKEIW'
#!/usr/bin/env bash
if [[ $3 == station && $4 == dump ]]; then
  while read -r mac up; do printf 'Station %s (on wlan0)\n\tinactive time:\t10 ms\n\tconnected time:\t%s seconds\n' "$mac" "${up:-600}"; done < "$FAKE/stations"
elif [[ $3 == station && $4 == del ]]; then
  echo "$5" >> "$FAKE/deleted"
  grep -vi "^$5" "$FAKE/stations" > "$FAKE/s" ; mv "$FAKE/s" "$FAKE/stations"
fi
FAKEIW
# Answers for the IPs listed in $FAKE/up
cat > "$FAKE/bin/arping" <<'FAKEARP'
#!/usr/bin/env bash
grep -qx "${!#}" "$FAKE/up"
FAKEARP
# Pings answer for the IPs listed in $FAKE/pingup
cat > "$FAKE/bin/ping" <<'FAKEPING'
#!/usr/bin/env bash
grep -qx "${!#}" "$FAKE/pingup"
FAKEPING
: > "$FAKE/pingup"
chmod +x "$FAKE/bin/"*
export FAKE PATH="$FAKE/bin:$PATH" LEASES="$FAKE/leases" SLEEP=true

run() { : > "$FAKE/deleted"; bash "$SCRIPT" --rounds "$1" >/dev/null; sort "$FAKE/deleted" | tr '\n' ' '; }

printf '1 aa:aa:aa:aa:aa:01 192.168.4.10 robot-1 *\n1 AA:AA:AA:AA:AA:02 192.168.4.11 laptop *\n' > "$FAKE/leases"

echo "stations"
printf 'aa:aa:aa:aa:aa:01\naa:aa:aa:aa:aa:02\n' > "$FAKE/stations"; printf '192.168.4.10\n192.168.4.11\n' > "$FAKE/up"
check "answering stations stay" "$(run 5)" ""
: > "$FAKE/up"; printf '192.168.4.10\n192.168.4.11\n' > "$FAKE/pingup"
check "a ping answer is enough" "$(run 5)" ""
: > "$FAKE/pingup"
printf 'aa:aa:aa:aa:aa:01\naa:aa:aa:aa:aa:02\n' > "$FAKE/stations"; printf '192.168.4.11\n' > "$FAKE/up"
check "a silent station stays for two misses" "$(run 2)" ""
check "and goes at its third" "$(run 3)" "aa:aa:aa:aa:aa:01 "
printf 'aa:aa:aa:aa:aa:03\n' > "$FAKE/stations"
check "no lease counts as silent" "$(run 3)" "aa:aa:aa:aa:aa:03 "
# Between rounds the fake sleep sets the answering IPs to the next line of
# $FAKE/rounds: missed, answered, then missed twice, so no three in a row.
cat > "$FAKE/bin/nextround" <<'FAKESLEEP'
#!/usr/bin/env bash
head -n 1 "$FAKE/rounds" | tr ' ' '\n' > "$FAKE/up"; sed -i 1d "$FAKE/rounds"
FAKESLEEP
chmod +x "$FAKE/bin/nextround"
printf 'aa:aa:aa:aa:aa:01\n' > "$FAKE/stations"; : > "$FAKE/up"
printf '192.168.4.10\n\n\n' > "$FAKE/rounds"
check "an answer starts the count again" "$(SLEEP=nextround MQTT_SUB=none run 4)" ""
# The fake sleep notes how long each wait between checks was
cat > "$FAKE/bin/notewait" <<'FAKEWAIT'
#!/usr/bin/env bash
printf '%s ' "$1" >> "$FAKE/waits"
FAKEWAIT
chmod +x "$FAKE/bin/notewait"
waits() { : > "$FAKE/waits"; SLEEP=notewait MQTT_SUB=none run "$1" >/dev/null; cat "$FAKE/waits"; }
printf 'aa:aa:aa:aa:aa:02\n' > "$FAKE/stations"; printf '192.168.4.11\n' > "$FAKE/up"
check "all answering: the next check is 10 s later" "$(waits 3)" "10 10 "
printf 'aa:aa:aa:aa:aa:01\naa:aa:aa:aa:aa:02\n' > "$FAKE/stations"
check "after a miss 3 s, until it goes" "$(waits 5)" "3 3 10 10 "
printf 'aa:aa:aa:aa:aa:03 5\n' > "$FAKE/stations"
check "one still joining is left alone" "$(run 1)" ""

echo "the dashboard's request"
# Each fake mosquitto_sub call hands out the next line of $FAKE/requests (a
# request), or times out (27) once they've run out. A request also brings in
# the stations in $FAKE/late, so one goes stale between rounds. mosquitto_pub
# appends what it sends to $FAKE/sent.
cat > "$FAKE/bin/msub" <<'FAKESUB'
#!/usr/bin/env bash
line=$(head -n 1 "$FAKE/requests"); sed -i 1d "$FAKE/requests"
[[ -n $line ]] || exit 27
cat "$FAKE/late" >> "$FAKE/stations"
printf '%b\n' "$line"  # \n in a request: one payload of several lines
FAKESUB
cat > "$FAKE/bin/mpub" <<'FAKEPUB'
#!/usr/bin/env bash
while (( $# )); do [[ $1 == -m ]] && echo "$2" >> "$FAKE/sent"; shift; done
FAKEPUB
chmod +x "$FAKE/bin/msub" "$FAKE/bin/mpub"
asked() {
  : > "$FAKE/sent"; printf '%s\n' "$1" > "$FAKE/requests"
  MQTT_SUB=msub MQTT_PUB=mpub bash "$SCRIPT" --rounds 2 >/dev/null; tr '\n' ' ' < "$FAKE/sent"
}
printf 'aa:aa:aa:aa:aa:02\n' > "$FAKE/stations"; printf '192.168.4.11\n' > "$FAKE/up"
printf 'aa:aa:aa:aa:aa:01\n' > "$FAKE/late"
check "a request drops at the first miss and reports what went" "$(asked '{"id":"req-1"}')" '{"id":"req-1","dropped":1} '
: > "$FAKE/late"
printf 'aa:aa:aa:aa:aa:01\n' > "$FAKE/late"
: > "$FAKE/deleted"
check "AUTO_DROP=0 still drops for the dashboard" "$(AUTO_DROP=0 asked '{"id":"req-0"}')" '{"id":"req-0","dropped":1} '
printf 'aa:aa:aa:aa:aa:01\n' > "$FAKE/stations"
check "AUTO_DROP=0 doesn't drop on its own" "$(AUTO_DROP=0 MQTT_SUB=none run 5)" ""
: > "$FAKE/late"; printf 'aa:aa:aa:aa:aa:02\n' > "$FAKE/stations"
check "nothing stale: it reports 0" "$(asked '{"id":"req-2"}')" '{"id":"req-2","dropped":0} '
check "an id that could break the JSON isn't echoed" "$(asked '{"id":"bad\"id"}')" ""
check "a payload of several lines isn't echoed" "$(asked '{"id":"a"}\n{"id":"b"}')" ""
check "no request, no report" "$(asked '')" ""

echo "missing tools"
PATH="$FAKE/empty" /bin/bash "$SCRIPT" --rounds 1 >/dev/null 2>&1
check "exits with an error without iw" "$?" 1

(( failures == 0 )) && echo "all passed" || { echo "$failures failed"; exit 1; }
