# VerdantOS Operator Guide

How to set up, run and show off the farm with the dashboard and the Xbox
controller. Nothing here needs a terminal, SSH or changes to the software.

**You'll need:** the FarmNet Wi-Fi password (given to you separately), a phone
or laptop with a web browser, and the robot's Xbox controller.

---

## 1. What's what

| Part | What it does |
|---|---|
| **Raspberry Pi** | The farm's brain. It runs the farm's own Wi-Fi, **FarmNet**, and the dashboard. Everything talks through it |
| **Robot** | Carries a plant along the track between stops. It knows where it is by reading a tag stuck under each stop |
| **Dock** | The charger at the start of the lower track. The robot backs onto it to charge |
| **Elevator** | Carries the robot from the upper level down to the lower level |
| **Shelf sensors and grow lights** | Measure air, water and light on the shelves, and switch the grow lights |
| **Dashboard** | A web page for watching the farm and sending the robot places |
| **Xbox controller** | For driving the robot by hand, right next to it |

The track and its stops, as the dashboard names them:

```
UPPER LEVEL (L2)   Water-2-L2 ── Water-1-L2 ── CP-1-L2 ── [Elevator-1-L2]
                                                                │
                                                                │  down only
                                                                ▼
LOWER LEVEL (L1)   [Dock-1] ── CP-1-L1 ── Water-1-L1 ── CP-2-L1 ── [Elevator-1-L1]

                   ◄── "Back" (toward the dock)        "Forward" (toward the elevator) ──►
```

FarmNet has **no internet**. That's on purpose: the farm runs entirely on its
own. Your device shows "no internet" while it's on FarmNet; that's normal.

---

## 2. Read this first

These are the things that can damage hardware or derail a demo.

> **1. The dock must be plugged into the wall before the robot goes home.**
> The robot backs slowly onto the dock until it feels the charging pins
> touch. If the charger is unplugged, it never feels them: it keeps pushing
> against the dock for about 10 seconds before it gives up with an error.
> Plug the dock in at the start and leave it plugged in.

> **2. The elevator only goes down, and the robot never rides it on its own.**
> - **Getting up:** the robot can't go up. Lift it onto the upper track by hand.
> - **Getting down:** a robot heading for the lower level stops at **CP-1-L2**,
>   just before the elevator, and waits there. It still says "En route" but
>   doesn't move: that's expected. You drive it onto the elevator, down, and
>   off with the controller ([section 6](#6-walkthrough-upper-level-to-the-dock)).
> - From the lower level, the dashboard greys out upper-level stops and marks
>   them "elevator only goes down".

> **3. The robot never turns.** It has one motor: it only drives forward
> (toward the elevator) and backward (toward the dock). Always set it on the
> track **facing the elevator**, with its back to the dock.

> **4. It has to read a tag to know where it is.** After you switch it on,
> it doesn't move until it reads a tag. Set it down on a stop's tag, or drive it
> over one with the controller. Until then the dashboard shows it as
> "Initializing" and won't send it anywhere.

> **5. Battery.** At **20%** it warns you. At **15%** it drops what it's doing
> and goes back to the dock (from the upper level it stops at the elevator and
> waits for you). At **5%** the motor cuts out. It charges to about 80%, then
> carries on with whatever it was doing.

> **6. Stop always wins.** **Stop** on the dashboard (or **B** on the
> controller) stops the robot whatever it's doing, a low-battery trip home
> included. It stays stopped until you press **Resume**.

> **7. Driving by hand only works on FarmNet.** The dashboard's
> **Take manual control** only appears when your device is on FarmNet.

---

## 3. Starting up

Do these in order.

1. **Power on the Pi.** Give it about 2 minutes: FarmNet appears in your Wi-Fi
   list when it's ready. Everything on the Pi starts by itself.
2. **Plug the dock into the wall.**
3. **Check the shelf sensor box's USB cable is in the Pi** (it's powered from
   the Pi), and **plug in the grow light supply.** The lights come on by
   themselves.
4. **Place the robot on the track, on a stop's tag, facing the elevator.**
   On the dock is fine. Switch it on.
   - Its light breathes **white** while it starts, then turns **dim green**
     once it has read a tag and is ready.
   - If it stays white, it hasn't found a tag: nudge it onto one with the
     controller ([section 5](#5-the-xbox-controller)).
5. **Join FarmNet** on your phone or laptop, with the password you were given.
   If your device asks whether to stay connected without internet, say yes.
6. **Open `http://farmnet.local`** in the browser. Type the `http://` the
   first time, or some browsers search the web instead. If that doesn't load,
   try `http://192.168.4.1`.
7. **Check the dashboard:**
   - The pill at the top says **Connected**.
   - The robot shows up as **Idle**, with its battery level and where it is.

---

## 4. The dashboard

### The pages

| Page | What's on it |
|---|---|
| **Dashboard** | Everything at a glance: shelf readings, the robot, grow lights, alerts and the farm map |
| **Farm** | The farm map and the robot's **control panel**. This is where you send the robot places |
| **History** | Shelf readings over time, from the last 15 minutes up to 7 days |
| **Alerts** | Warnings from the robot, the shelves and the Pi, newest first. Check here when something looks off |
| **Settings** | Theme, units and chart options for this device |

The pill at the top shows whether the dashboard can reach the farm, not
whether your device has internet. On FarmNet it should always say
**Connected**.

### Sending the robot somewhere (Farm page)

1. Pick the robot in the control panel.
2. Under **Send to node**, tap a stop on the map or choose one from the list.
3. Pick the **Action at target**:
   - **Go to**: just drive there.
   - **Water**, **Grow (lights)**, **Harvest**, **Wait**: drive there and stay
     for the duration you enter (in minutes).
   - **Charge**: go to the dock and charge.
4. Press **Send**. If the robot is busy, you'll be asked to confirm
   interrupting its current task.

The robot plans its own route and reads each tag it passes. You can watch it
move on the map.

**Plant care doesn't run automatically.** A scheduler that waters and lights
plants on its own was outside this project's scope and isn't set up, so every
trip is one you send from here.

### The control panel's buttons

| Button | What it does |
|---|---|
| **Stop** | Stops the robot at once. It keeps its task and waits |
| **Resume** | Carries on after a Stop, or hands the robot back after driving it by hand |
| **Return to dock** | Sends it home to charge |
| **Cancel task** | Drops what it's doing now |
| **Clear queue** | Cancels trips waiting their turn (not the current one) |
| **Charge complete** | Ends charging early so the robot carries on |
| **Take manual control** | Drive the robot with **Forward** / **Back** (hold to drive). It takes back control 5 s after you let go, or when you press **Resume**. Only once the robot has read a tag |
| **Connect to RC** / **Disconnect RC** | Pairs or drops the Xbox controller ([section 5](#5-the-xbox-controller)) |
| **Clear stale WiFi** | For a robot that was switched off and won't rejoin FarmNet ([section 8](#8-if-something-goes-wrong)) |

### Grow lights

The **Lights** card on the Dashboard page has an On/Off switch. **On** (the
normal setting) lets the lights follow the robot: they turn off when the robot
is on the dock and back on when it drives off. **Off** keeps them off. For a
demo where you want the lights on regardless, leave it On and keep the robot
off the dock.

---

## 5. The Xbox controller

### Connecting it

The robot only listens for the controller when asked, because the controller
shares a radio with its Wi-Fi.

1. Turn the controller on (Xbox button).
2. On the Farm page, press **Connect to RC**.
3. Within **10 seconds**, press the controller's **Xbox button**.
4. The controller buzzes once and the dashboard shows **Controller: Connected**,
   with the controller's battery.

If it says the robot didn't find its controller, just try again.

The robot also looks for the controller by itself whenever it can't reach the
Pi, since the controller is then the only way to drive it.

### Driving

| Input | Does |
|---|---|
| **Left stick up** | Drive forward (toward the elevator). The further you push, the faster |
| **Left stick down** | Drive backward (toward the dock) |
| **B** | Stop |
| **A** | Hand the robot back: it carries on with its task from the tag it's on |

- **Start with the stick centred.** If it's already pushed when the
  controller connects, or after B, let go first.
- **Letting go for 5 seconds** also hands the robot back, except on the
  elevator: there it waits for you as long as you need.
- The robot still stops by itself for anything in front of it.
- If the controller dies or goes out of range, the robot stops within half a
  second.

---

## 6. Walkthrough: upper level to the dock

The full end-to-end run for a demo.

1. **Lift the robot onto the upper track,** onto a tag (Water-2-L2 or
   Water-1-L2), facing the elevator. Wait until the dashboard shows where it
   is.
2. **Send it somewhere on the upper level** (Farm page, Send to node), for
   example Water-2-L2 with **Water** for 1 minute. Watch it drive, stop and
   work.
3. **Press Return to dock.** It drives to **CP-1-L2** and stops there, before
   the elevator. The dashboard still says "En route": it's waiting for you.
4. **Connect the controller** (Connect to RC, then the Xbox button).
5. **Drive it onto the elevator:** stick up, slowly, until it's fully on the
   platform.
6. **Let the elevator carry it down** to the lower level. Take your time: the
   robot won't take back control while it's on the elevator.
7. **Drive it off:** stick down, back toward the dock, until it's past the
   elevator onto the track (it reads **CP-2-L1**).
8. **Press A** (or Resume on the dashboard). It finishes the trip by itself and
   backs onto the dock.
9. **On the dock** its light breathes red to green as it charges, and the
   dashboard says **Charging**.

The elevator goes back up on its own once the robot is off.

---

## 7. The robot's status light

| Light | Meaning |
|---|---|
| White, slow breathe | Starting up, looking for its first tag |
| Green, dim | Idle, ready |
| Blue | Driving to a stop |
| Cyan / magenta / yellow | Working at a stop (water / grow / harvest) |
| Amber | Heading back to the dock |
| Amber, fast blink | Backing onto the dock |
| Breathing red to green | Charging (redder = emptier) |
| Red, dim | Stopped (press Resume) |
| Red, fast blink | Error: see the Alerts page |
| Purple | Being driven by hand |

| Flash | Meaning |
|---|---|
| Three blue flashes | Controller connected |
| One long blue flash | Controller lost |
| Dark blink every 2 s | Not connected to the Pi |
| Orange blink while moving | Something in its way |
| Amber blip every 5 s | Battery at or below 20% |

---

## 8. If something goes wrong

| What you see | What to do |
|---|---|
| Pill says **Disconnected** | Make sure your device is on FarmNet (phones sometimes jump to another Wi-Fi with internet). Still no luck: wait a minute, then restart the Pi by unplugging it and plugging it back in |
| `farmnet.local` won't load | Use `http://192.168.4.1` instead |
| Robot shows **Offline** | Is it switched on? Is its battery dead? After switching it off and on, it can take up to a minute to rejoin; press **Clear stale WiFi** to speed that up |
| Robot stuck on **Initializing** | It hasn't read a tag. Drive it over one with the controller (dashboard driving isn't available yet) |
| Error: **couldn't get onto the dock** | The dock isn't plugged in, or the pins aren't touching. Plug it in, wipe the pins and the robot's copper pads, then send it home again |
| Error: **missed tag** | It drove past a tag without reading it. Drive it by hand onto a tag, then press Resume |
| Robot waiting at **CP-1-L2** | Not an error: it's waiting for you to drive it down the elevator ([section 6](#6-walkthrough-upper-level-to-the-dock)) |
| Robot stopped with something in front of it | Move the obstacle; it carries on by itself |
| Stop greyed out as "elevator only goes down" | That stop is on the upper level. Lift the robot up by hand first |
| Controller won't connect | Press **Connect to RC** first, then the Xbox button within 10 s. Check the controller's batteries. If it was ever paired with an Xbox or PC, switch that device's Bluetooth off |
| Grow lights off | The robot is on the dock (they follow it), or the Lights switch is Off |
| Robot won't do anything after a Stop | Press **Resume** |

When in doubt: **Stop**, check the **Alerts** page, then drive the robot onto
a tag by hand and **Resume**.

---

## 9. Shutting down

1. Send the robot to the dock (**Return to dock**) and let it settle.
2. Switch the robot off. It can stay on the dock: it charges while switched
   off too.
3. Unplug the grow light supply.
4. Unplug the Pi. The shelf sensor box goes off with it.
5. Unplug the dock (leave it plugged in if the robot should keep charging).

The Pi remembers trips that were still waiting their turn, and sends them
again next time. For a fresh start, press **Clear queue** before shutting
down.
