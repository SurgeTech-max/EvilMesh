# NightSignal, as an Evil module

NightSignal 1.6 for the Cap LoRa-1262 on the Cardputer-Adv: menu **Mesh / Comms → NightSignal**. It speaks Meshtastic on the air,
unchanged, with stock Meshtastic nodes and with NightSignal and NightGlass.

**1.3 froze a real Cardputer at power-on. 1.3.1 is the fix, 1.3.2 corrects its stack check, 1.3.3 brings a newer message core. 1.3.3 started well on a real device and later froze among Evil's tools; 1.3.4 closes what was open there (see "Tools and the service"), 1.3.5 brings the core of NightSignal 1.3, and 1.3.6 that of 1.4 with last heard and the path test (that is the standalone 1.4; this module's own 1.4 adds the volume and the mutes); 1.3.6 or 1.4 ran on a real device until its radio got stuck, and 1.4.1 brings such a radio back by itself (see "A radio that gets stuck"); 1.4.2 strips modules that need a USB host computer or external UART hardware (see "Removed from Evil"); 1.5 adds the Remote Command system (see "Remote Commands"); 1.6 expands it with 40+ commands across WiFi, BLE, network, recon and system categories, adds battery saver with radio duty-cycle reduction to the Agent, and cleans up the Commander UI after the 1.4.2 module strip. 1.6 has not been tried on a device yet:** it builds, and the
computer-side tests pass on macOS and Linux, now with the radio code and RadioLib on a simulated chip.

## What it does

- Texts on all channels, private (encrypted) messages, replies, thumbs up, delivery marks, node list, status page.
- Relaying, signing, telemetry and position sending work as set in NightSignal. They cannot be changed here.
- It receives, acknowledges, stores and announces messages **all the time**, in the menu and inside other tools (next section).

| Key | Does |
|---|---|
| Enter | open a conversation; write; send |
| `n` | node list: type part of a name, Enter writes to that node |
| `i` | status page: free memory, radio, keys |
| `r` / `+` | reply to / thumbs up for the newest message |
| `p` | next conversation |
| `h` | in a private conversation: path test (below) |
| `v` | on the list, in a conversation, on the status page: Sound, the volume and the mutes (below) |
| `;` `.` | up, down; `;` at the top opens older messages from the card |
| Tab | the message just announced |
| ESC | back; on the first page, leave |

Marks before your own texts: `>` sending, `-` sent, `~` relayed, `+` delivered, `!` failed.

## Is the other one on the air? (1.3.6)

From NightGlass 1.49, through NightSignal 1.4, for a private text that gets no confirmation.

- **Last heard.** Under the title of a private conversation: "heard 6 min ago", from 15 minutes on "not heard for 1 h 4 min". The same stands beside your newest
  text without an answer, and on the list where the name leaves room. Any packet from that node counts, also a relay's copy and one that cannot be read
  here. A quiet node may still be on: it says little by itself. While NightSignal is paused it hears nobody, and that time counts too.
- **Path test: `h`.** Asks the mesh for the way to the other one: Meshtastic's own traceroute, which stock nodes answer too. It shows:
  - *It is on the air*, with the relays there and back and how well each heard it, in dB ("There: you > HT 6.0 > HC -5.0"; `?` is a relay that did not name itself);
  - or, after 60 seconds, *Last seen at* the last relay heard passing it on;
  - or *No relay was heard*: it may not have left your surroundings.
- One question can get lost: ask again before you take the other one for switched off. Enter asks again, at the earliest after 30 seconds. ESC leaves, and the
  question goes on.
- **It is not private:** others on that channel can see who asks for whom. It is only sent when you press `h` or Enter, once, and never holds up a text.

## Sound: how loud, and which messages make none (1.4)

From NightGlass 1.48. `v` opens the page: `,` `/` set the volume, `;` `.` choose a row, Enter switches it. The same settings hold for the beep in the background
and with NightSignal open. Each change goes to `/evil/config/config.txt` at once:

| Key | Values | To start with |
|---|---|---|
| `mesh_volume` | 0 (off) to 4. 4 is Evil's own volume (*Set Startup Volume*); each step down has half the sound | 4 |
| `mesh_mute_all` | 1: no ordinary message beeps | 0 |
| `mesh_mute_public` | 1: none on a channel | 0 |
| `mesh_mute_private` | 1: none to you alone | 0 |

- **Evil's own Sound switch stands above them** (Settings, *Enable / Disable Sound*, key `soundOn`). Off, only urgent messages beep, and the page says so. **It is
  off in the `config.txt` that comes with Evil, and off if the key is missing.** Before 1.4 NightSignal beeped all the same.
- **An urgent message always sounds, at the speaker's full volume,** over every mute here and over Evil's switch. Urgent is what Meshtastic marks so: a text with a
  bell character, or an alert. **Anyone on a public channel can send one.** In NightGlass a bell follows the mutes; here it was asked for otherwise.
- **Channels and nodes muted for themselves** (in NightSignal or the phone app) stay quite silent, urgent or not, and show no banner, as before.
- **A muted message still shows**: its banner, with a crossed speaker, and the `M:` count. The crossed speaker also stands at the top of the list and of a
  conversation that is muted, and the list says "no sound".
- The speaker has one volume for all of Evil. NightSignal sets it for its beep and gives Evil's back when the beep is over (0.2 s, urgent 0.8 s).

## Past a second relay (1.3.3)

A Meshtastic relay passes a packet on again only if it hears the writer itself, so a repeat under the same packet number ended at the
second relay. From NightGlass 1.47.1, through NightSignal 1.2.1:

- **Later tries of a private text** go under a new packet number, with the text's own number inside the encryption. The other side shows
  the text once and confirms it. **Only to a node known to understand this** (NightGlass 1.47.1, NightSignal 1.2.1, this 1.3.3, or
  newer): it says so in its name card, its private texts and its confirmations. **Put it on both devices.** To any other node a text
  keeps its number, as before.
- **Repeated confirmations** get a number of their own, toward every node.
- What goes on the air for it is one extra field (1471), which other nodes skip: in the name card, in private texts, and in repeated
  confirmations to nodes that use it. Radio settings, keys and the existing fields are unchanged.
- After a restart, what the other node understands is learned again from the first thing it sends. A pause for a tool does not lose it.
- NightSignal writes nothing to the card by itself in the second before a try. Other tools of Evil that write to the card are not held.

## Always on

- **It starts at power-on** if the Cardputer or the card has a key for private messages. The first time, open NightSignal once: it
  makes the key and stays on afterwards. The menu entry only shows the screens over the running service.
- **On/off:** Settings → *Disable / Enable NightSignal background* (key `mesh_service` in `/evil/config/config.txt`), kept across
  restarts. Off, it runs only while its screens are open.
- **A message** beeps in any tool (unless muted: "Sound" above). The menu's top line shows who sent it for 5 seconds, then `M:3` = 3 unread. A red `M:-` means
  it is **not listening**. A text is on the card about 2 seconds after it came.

It does not listen, and says so with `M:-`, in these cases:

| When | What happens |
|---|---|
| A tool needs its memory | "NightSignal paused" appears before the tool opens; it starts again at the menu |
| Less than 16 KB is free while something else runs | paused; it starts again at the menu once 64 KB is free |
| The captive portal is on | both have their own slot and may run together, but by the count below only about 16 KB is left, so expect a pause until the portal is stopped |
| It crashed within 20 s of starting | off until the next restart, so that it cannot crash at every power-on |
| No LoRa cap, or its radio does not get ready | off until a restart. Opened from the menu it tries once more, and shows your messages without a radio |
| It held up the device (next section) | off until a restart; opening it says why |

Other limits:

- **A tool that blocks** (a WiFi scan, a connection being made, a long calculation) stops reception until it returns. The radio chip
  keeps only the last packet. Senders of direct messages retry for about seven minutes; messages on a channel are not repeated.
- **No light sleep while it runs:** *Power: Sleep after* still turns the screen off, but the processor stays awake.
- **The GPS** belongs to the other tool while one is open. The clock runs on; the last position counts for 10 minutes.

## Starting without holding up the device (1.3.1)

**The fault in 1.3.** The whole start was one call, and the radio library (RadioLib 7.8.1) waits inside it. If the radio's BUSY line
stays high, each transfer waits 1 second, and the search for the chip repeats that ten times, twice over: **42 seconds** in the
test, again every 30 seconds. After a send (`SX126x::launchMode`) it waits for BUSY with **no limit at all**. Evil's main loop has no
watchdog, so the device just stands still. Which of these the real device met is not known: 1.3 wrote its log only later, from the loop.

**Now:**

- **Steps.** At power-on the service only takes its memory. The rest goes one short step a loop, once the menu is there: settings, key,
  node list, messages, node keys, GPS port, radio, listening. BUSY is looked at once a loop, for 1 second at most. Opening
  NightSignal by hand goes the same way: the screen shows "starting: …" and Back leaves.
- **Limits in the radio library.** Every wait in it ends: BUSY high for 100 ms, or 200 ms in one use of the chip (400 for its first
  set-up). A radio that stops answering later is let go and tried again every 30 seconds, in the same steps. One that answers but does not send: next section.
- **Budgets.** One step over 0.7 s, the start over 12 s, or later one turn over 4 s: the service is off until a restart.
- **The guard.** Only a restart ends a wait outside our code (the card's driver, a bus lock). A timer runs while the service does
  anything on the main loop (since 1.3.4 really anything); after 10 s it restarts the device, which then comes up **with the service off** and logs what it was doing. The restart after
  that tries again. Evil's own watchdog settings are unchanged.

**Where it stopped** is in `/meshtastic/log.txt`, each line written before the thing it names (also on serial, `[NightSignal]`):

    start: power-on, version 1.6, … KB free
    start: GPS port opened
    start: radio init
    start: radio up
    start: listening as node …

or `start: radio off: …`, `not started: …` with the reason. `/evil/crash.log` says nothing certain about this firmware: only the old Evil (1.5.8, 1.5.9)
writes it. Since 1.4.1 a start after a brownout or a crash says so in `/meshtastic/log.txt`: `the last restart was a BROWNOUT …`, `… a CRASH …` with NightSignal's last step.

## A radio that gets stuck (1.4.1)

**What happened.** On a real device every send failed for three minutes, "listening again 14442 ms after it ended, SEND FAILED", nothing was
heard, and only switching off and on helped. The loop was fine. The 14.4 seconds were ours: a send whose end the chip did not tell was given
up at a fixed 15 s after its start (15,000 less 559 on the air). After that the chip was only told to listen again, never reset. **Why the chip got stuck is
not known.** A chip that reset itself, by a dip of its supply for example, and so lost its settings would behave like this.

**Now:**

- **Given up soon:** a quarter of the packet's time on the air plus 0.3 s after its end is due. For the 559 ms packet that is 1.0 s after its start; for the
  longest LongFast packet (2.2 s) 3.0 s. Slower presets get more in proportion.
- **Brought up anew:** at the first send without an end, the radio's whole start is done again, as at power-on: reset pin, antenna switch, settings, listening. Also
  after three sends in a row that the chip answers with an error, and if it refuses twice to listen. In the test it listens again 50 ms later.
- **No new wait:** the same short steps as at power-on, one a loop, with the same limits and under the same guard. `M:-` may show for a moment.
- **If that does not help** it is done again at each failed send; a chip that does not come up is tried every 30 s. The service stays on, and texts are tried again as always.

In `/meshtastic/log.txt`:

      on the air 559 ms; SEND FAILED (its end was never told), given up 440 ms after it; …
    radio re-init after 1 failed send: no end of a send; its flags 0000, sync 14 (it had reset itself) (battery 80%)
    radio up again and listening, after 48 ms (battery 80%)

`sync 24` instead: the chip still had its settings. **Not covered:** a chip that gets stuck while only listening is noticed at this device's next own send.

## Tools and the service (1.3.4)

**What is known of the freeze in 1.3.3.** On the card, the last thing the service did was to stop, and that was complete: "NightSignal off"
is written after the radio was let go. Nothing follows. So the device stood still after the radio's teardown, in the last bit of the
service's stop (guarded: it would have restarted after 10 s) or in what came next, the tool itself included. **Which of these is not
known**, and 1.3.3 did not write it down. Its line "longest loop gap 7559 ms" is not the teardown, which deletes that counter, nor a turn of the
service, which is stopped at 4 s: a tool kept the loop for that time, as a WiFi scan does.

Letting go of the radio was limited before: `finishTransmit()` does not wait for the frame. In the test it took 8 ms at most, BUSY stuck or
not. What the test did find in 1.3.3, and what changed:

| In 1.3.3 | Now |
|---|---|
| Giving the GPS port to a tool, taking it back, the beep for a message and the check once a second ran without the guard: a wait there froze the device for good | the guard covers all of `toolStarts`, `toolEnds`, `gpsHold`, opening the screen, the beep and the check |
| Saving as a tool opens had no limit: a slow card took over 10 s, the guard restarted the device and the newest text was lost | texts are saved first; after 1.5 s no other file is begun, and the old ones stay whole |
| A chip that took no command was left as it was, maybe sending | 150 ms, then its reset pin stops it. A frame on the air is cut off, not waited for |

**After a freeze, look at the end of `/meshtastic/log.txt`.** These lines are written at once:

    stopped: the tool needs the memory (radio 3 ms, card 180 ms)
    tool 'WiFi Scan' starts; NightSignal off; 118 KB free, 60 in one block
    tool is open; 71 KB free
    tool ended; 116 KB free

Last line "starts": it hung while the tool was opening. "is open": inside the tool. "ended": back at the menu, or as the service came back. The guard does not
cover the tools themselves: many of them rightly wait longer than 10 s for a network.

## The log of private texts (1.3.5)

Each packet to one node has a second line in `/meshtastic/log.txt`, since 1.3.5 with the same fields as in NightSignal 1.3:

      on the air 436 ms; listening again 2 ms after it ended; meanwhile: longest loop gap 260 ms; before it: longest loop gap
      910 ms; slowest step: log to the card, 60 ms, ended 13.3 s earlier; 2 scans, 0 busy

*Meanwhile* is while it was on the air, *before it* is since the last such line. A gap is the longest time between two looks at the radio. *Slowest step* names
the service's own work, if it took 20 ms or more: a file to the card, a key looked up, the beep. A long gap without such a step came from
another tool or the screen. The line is now also written when the next packet follows at once; before, it could be missing.

Since 1.3.6 also: `HEARD !…` for each packet from someone you write with privately that no other line tells of; `PATH TEST …`; when the other one was last heard, in
the lines `FAILED` and `NO ACK`; whose key was looked up for a message and not found; and every ten minutes at most, how many keys heard were on the card already.
Node numbers and packet ids only, no texts or places.

## Remote Commands (1.5, expanded in 1.6)

Three firmware variants turn Cardputers into a remote command-and-control system over encrypted Meshtastic DMs:

- **Commander** (`tools/build.sh commander`): the full Evil menu plus a **Remote** module under Mesh / Comms. Pick a node, pick a command, see the result.
- **Agent** (`tools/build.sh agent`): a headless listener with no Evil menus. Boots to a status screen, listens for commands, executes them, sends results back.
- **Managed** (`tools/build.sh managed`): the full NightSignal messaging UI with the Agent's command listener running silently in the background. No Evil menu, no visible indication of remote activity. System info says "NightSignal Managed 1.6". The only difference from a normal NightSignal: it accepts and executes all 1.6 remote commands, completely invisible to anyone looking at the screen.

The base NightSignal firmware is unchanged — no remote code is compiled in without `-DEVIL_COMMANDER`, `-DEVIL_AGENT` or `-DEVIL_MANAGED`.

### Protocol

Commands travel as encrypted private messages (PKI DMs). The Agent **only** accepts commands that arrive as PKI-encrypted DMs (`pki == true`, `to != broadcast`); anything on a public channel is silently ignored. Meshtastic's existing key exchange handles authentication.

| Prefix | Direction | Example |
|--------|-----------|---------|
| `!RC\|` | Commander → Agent | `!RC\|WIFI_SCAN` |
| `!RR\|` | Agent → Commander | `!RR\|WIFI_SCAN\|DONE\|3\|...` |

Protocol messages (`!RC|` and `!RR|`) are hidden from the normal NightSignal chat display in Commander, Agent and Managed builds.

### Commands

#### WiFi Recon

| Command | Parameter | Description | Example result |
|---------|-----------|-------------|----------------|
| `WIFI_SCAN` | — | Scan WiFi networks | `DONE\|5\|Net1,-40,ch6,sec;...` |
| `WIFI_STATUS` | — | WiFi state and IP | `connected\|IP=192.168.1.5\|RSSI=-62` |
| `WIFI_CLIENTS` | BSSID | List clients on target AP (10 s promiscuous) | `DONE\|3\|AA:BB:..,-55;...` |
| `WIFI_MONITOR` | channel (1-14) | Passive frame capture on channel (10 s) | `DONE\|12\|AA:BB:..,mgmt,-60;...` |
| `WIFI_PROBE` | — | Passive probe-request capture (10 s) | `DONE\|8\|AA:BB:..,"MyNet",-45;...` |
| `WIFI_SIGNAL` | BSSID | 5 RSSI readings over 5 s | `DONE\|readings=5\|min=-65\|max=-58\|avg=-61` |
| `WIFI_CONNECT` | ssid\|password | Join a network | `OK\|IP=192.168.1.100` or `FAIL\|timeout` |
| `WIFI_DISCONNECT` | — | Leave current network | `OK` |

#### WiFi Active

All auto-stop after their time limit. Cancellable by any new command. Use existing Evil module logic.

| Command | Parameter | Description | Duration |
|---------|-----------|-------------|----------|
| `WIFI_FLOOD` | BSSID | 802.11 mgmt frame flood against AP | 5 s |
| `WIFI_FLOOD_ALL` | BSSID | Same, broadcast target | 5 s |
| `WIFI_BEACON` | ssid1,ssid2,... (max 20) | Beacon spam for listed SSIDs | 10 s |
| `WIFI_CLONE` | SSID | Clone SSID as open soft-AP | 30 s |
| `WIFI_RESPOND` | — | Respond to all probe requests with matching AP | 30 s |
| `WIFI_PORTAL` | SSID | Captive portal with given SSID | 60 s |

#### Bluetooth

| Command | Parameter | Description |
|---------|-----------|-------------|
| `BLE_SCAN` | — | Scan BLE devices (5 s) |
| `BLE_STATUS` | — | Whether BLE is available |
| `BLE_FLOOD` | name | Rapid BLE advertisement broadcast (10 s) |
| `BLE_APPLE` | — | Apple service detection (10 s): AirDrop, AirPods, FindMy, etc. |
| `BLE_FINDMY` | on/off | Toggle FindMy-compatible beacon |
| `BLE_FLIPPER` | — | Detect Flipper Zero devices by BLE name (10 s) |
| `BLE_TRACK` | MAC | RSSI readings every second for 10 s |
| `BLE_GATT` | MAC | Enumerate GATT services (5 s timeout) |

#### Recon / Surveillance

| Command | Parameter | Description |
|---------|-----------|-------------|
| `SURVEY` | — | Combined WiFi + BLE scan |
| `WATCH` | MAC or SSID | Scan every 10 s for 2 min; sends FOUND/GONE alerts |
| `SWEEP` | — | Full scan every 60 s for 5 min; reports only changes (new/gone) |

#### Network

Require WiFi connection; return `ERROR|not connected` if not connected.

| Command | Parameter | Description |
|---------|-----------|-------------|
| `NET_SCAN` | — | ARP scan of local network |
| `PORT_SCAN` | ip\|ports | TCP connect scan; ports as `80,443,22` or `1-1024`; max 100; 1 s timeout |
| `NET_INFO` | — | Gateway, subnet, DNS, local IP, MAC |

#### System

| Command | Parameter | Description |
|---------|-----------|-------------|
| `STATUS` | — | Battery, heap, uptime, GPS, power mode, firmware version |
| `RESTART` | — | Reboot Agent |
| `PING` | — | Returns PONG with uptime |
| `GPS` | — | Coordinates, altitude, satellites (encrypted DM only, masked in log) |
| `GPS_TRACK` | interval (10-300 s) | Report position every N seconds for 5 min |
| `POWER_SAVE` | on/off | Toggle battery saver (dim screen, reduce radio duty, slow refresh) |
| `SLEEP` | minutes (1-60) | Deep sleep; sends ack, flushes TX, reinits radio on wake |
| `VOLUME` | 0-255 | Set volume/brightness |
| `MUTE` | all/public/private | Toggle mute category |
| `LOG_DUMP` | — | Send last 20 log entries |
| `LOG_CLEAR` | — | Clear log file |
| `CONFIG_GET` | key | Read config value |
| `CONFIG_SET` | key\|value | Set config value |
| `SCHEDULE` | minutes\|CMD | Run a command after N minutes (1-60); one at a time, in memory only |
| `IDENTIFY` | — | Flash screen 5 times + visual alert |

Long results are split into numbered parts (`1/3`, `2/3`, `3/3`) to fit within Meshtastic's text size limit. The Commander reassembles them. The Agent sends `!RR|BUSY` if a non-timed command is already running. A new command cancels any running timed command (the timed command sends partial results before stopping).

### Battery saver (1.6)

`POWER_SAVE|on` enables battery saver on the Agent:
- **Screen**: dimmed to minimum; briefly brightens on incoming commands, then dims again.
- **Radio duty cycle**: mesh pump interval increases from 10 ms to 200 ms, reducing radio activity.
- **Status refresh**: screen refreshes every 10 s instead of 2.5 s.

Boot default: off. Shown as "SAVER" or "NORMAL" on the status screen.

### Agent display

Three pages, cycled with `h` and `l`:

- **STATUS** (auto-refreshes): radio state, node count, battery, heap, power mode, last command received, scheduled command countdown.
- **HELP**: lists all commands by category.
- **LOG**: scrollable view of `/evil/remote/log.txt`.

### Security

- Commands accepted **only** over encrypted DMs — public/group channel messages are ignored.
- GPS coordinates are **masked in the SD log** (`coords=masked`); the encrypted DM response includes actual coordinates.
- SD logging to `/evil/remote/log.txt` with rotation at 64 KB.
- The BUSY guard prevents command stacking. Timed commands are cancellable by any new command.
- Scheduled commands are in memory only, lost on reboot.
- On-air Meshtastic packet formats and keys are unchanged.

### Building

```
tools/build.sh cardputer              # base NightSignal (unchanged from 1.4.2 behavior)
tools/build.sh commander              # full Evil + Remote module
tools/build.sh agent                  # headless Agent
tools/build.sh managed                # NightSignal messenger + silent agent listener
```

PlatformIO envs `evil_commander`, `evil_agent` and `evil_managed` are also provided for IDE convenience.

## Removed from Evil

| Tool | Why |
|---|---|
| Cap NFC, Chameleon | NFC tools |
| IR Remote, TagTinker ESL (with its web page `/tt`) | IR tools |
| Cap Sub-GHz, nRF24 Scanner | need another cap; contained the AGPL file |
| Cap LoRaWAN, PoisonMesh, PoisonCore | use the same radio |
| Mouse Jiggler, BadUSB, SD on USB | USB HID/MSC gadgets that need a host computer (1.4.2) |
| Lockpicker | USB NCM + NTLM capture, needs a host computer (1.4.2) |
| ESP32-C5 Serial | UART link to an external C5 board not present on this device (1.4.2) |

Also gone: their serial commands, help and icons; `nfc`, `ir` and `esl` in `SD-Card-File`; `utilities/mfkey`; `tools/validate-hat.py`;
and the prebuilt upstream images in `binaries/`, which contained the AGPL code. **Totem Compass stays**, without its optional
relay over the LoRa radio. `lora/poison_radio.h` stays: it is the radio driver NightSignal uses.
`src/core/usb_ncm.*` stays: MITM Proxy uses it. `/evil/BadUsbScript` stays on the SD card layout for other firmwares.

Menu positions after number 86 moved up. Check *Set Auto Function* in Settings if you use a tool from there.

## Files

NightSignal's own, on the same card, so the card works in both.

- **Only read:** `conf.txt`, `channels.txt`, `app.txt`. Without them: US, LongFast, name "NightGlass xxxx" (NightSignal's
  default). Set the region, name and channels in NightSignal.
- **Written:** `nodes.txt`, `chat.txt`, `keys.txt`, `log.txt` in `/meshtastic/`, and `/nightsignal/mtchat.txt` (older texts).
- **The private key** is in the Cardputer's flash with a copy on the card. A full flash wipes the first; the copy brings it
  back. **Keep that card in**: with no copy a new key is made, and nodes that know the old one refuse private messages.

## Left out

Bluetooth phone link, MQTT, LoRa party, Mesh, push-to-talk, the GPS app; and the pages for setup, channels, telemetry,
waypoints, quick messages and help. Time and position come from Evil's GPS reader; **without a GPS fix the module has no
clock** (it does not take the time from the mesh). Position is sent only if `POS:1` is in `conf.txt`.

When the service stops, the radio chip is left in standby. The standalone NightSignal puts it to sleep.

## Size and memory

**Measured** (from the builds):

| | Evil alone | NightSignal 1.2 | 1.4.1 | 1.4.2 | Now (1.6 base) | Commander | Agent | Managed |
|---|---|---|---|---|---|---|---|---|
| App image | 3,979,888 | 4,078,272 | 3,570,000 | 3,517,296 | 3,517,051 | 3,523,547 | 1,837,295 | 1,868,467 |
| Static RAM | 137,596 | 138,580 | 125,396 | 123,652 | 123,652 | 123,668 | 61,604 | 61,516 |

**Free memory at the menu: counted, not measured.** 90 and 59 KB are the figures in Evil's own source comments; the rest is added up
from the builds and the structures.

| | WiFi off | Joined to a network |
|---|---|---|
| Evil, and 1.2 with its module closed | about 90 KB | about 59 KB |
| Tools removed | about 103 KB | about 72 KB |
| **With the service running** | **about 63 KB** | **about 32 KB** |

The service takes about 40 KB, 28 KB of it in one block: the node 28.6, its files, log and GPS 4.2, work space 6.8, the radio 0.9. It
takes them at power-on, before WiFi splits the memory.

**Stack (corrected in 1.3.2).** The node runs on the stack of whatever tool gives it its turn: 8 KB in all. Read from the firmware file,
a turn needs up to **5.5 KB** (5,632 bytes in 1.4 through 1.4.2): a private message whose sender's key has to be looked up on the card before the acknowledgement. The
code alone is 3.3 KB of that, the card's driver the rest. Before each turn NightSignal now asks for 5.75 KB free; with less it waits
for the next turn, and messages wait for the sender's next try. Two faults before 1.3.2:

- It asked for 4.5 KB only, so a tool deep in its own screens could have been overflowed.
- It measured from the address of a local variable, and read a senseless (negative) distance as "plenty". On the device that variable
  is on the stack; under gcc 14's sanitizer it is not, which is how the Linux test found it.

**The other tools**, by the memory each declares it needs:

- **WiFi off:** the largest are BitchatPoison (62 KB), SSH and SIP (60). They fit by 1 to 3 KB on paper, which is too close to promise.
- **Joined to a network:** tools up to about 32 KB run beside it, which is most network tools. Those that declare 36 KB or more pause it.
- A tool that does not fit pauses NightSignal and gets all the memory it had before. One that uses more than it declares has about
  40 KB less than before until the 16 KB rule above steps in: watch for that in the first test.

**The shared draw buffer was not changed.** Evil frees it before it opens a tool, and afterwards takes it only if 32 KB stay free,
so shrinking it gives a tool nothing when it starts. Open Wifi Checker and Beacon Scan declared 72 KB because they still counted that
buffer in full; they now declare 48 and draw directly when there is no room for it.

**Limits: 40 nodes and 16 texts in memory** (NightSignal: 64 and 32). Older texts are read from the card, and nodes there is
no room for stay in `nodes.txt`. If memory is short, lower `MT_NODES` and `MT_CHAT` in `core/mtmesh.h`, then run
`core.sh patch` (`docs/UPSTREAM.md`).

## Tests

`tools/check_all.sh` on this computer, and **before a release also `tools/check_all.sh linux`**: the same in a Linux container (Docker),
where gcc 14 finds other faults than macOS. Both include deliberately broken copies, which must fail. They need RadioLib's folder
(`RADIOLIB`), and `MT_PB` for the phone check. `tools/meshtastic/run_all.sh` alone is the quick version.

`tools/build.sh` applies `patches/radiolib-null-source.patch` to the installed RadioLib: for commands without data it gave `memcpy` a
null source. Nothing changes on the radio. The tests patch a copy.

| Test | Covers |
|---|---|
| `crosscheck` | framing, AES, HMAC against Python |
| `pki_check` | private-message crypto against Python's `cryptography` |
| `relay_stress` | relaying rules in simulated meshes |
| `dm_model` | delivery of direct messages |
| `phone_check` | packets read with Meshtastic's own classes, over the phone protocol without Bluetooth |
| `module_test` | this module's keys, screens and files, with a second node in place of the radio; and the service with no screen open: receiving, acknowledging, storing, start at power-on, giving way to tools. `boot_test`: the start with the real radio code and RadioLib, on a chip whose BUSY line sticks (at once, half-way, after a send, later), that is silent or slow; a slow card; long files; a wait that never ends; tools opened at any moment; the log's lines and its full buffer; last heard and the path test, with and without an answer; the volume and the mutes, at both places a beep comes from, kept over a restart by Evil's own code for `config.txt`. It asserts how long the main loop stands still. `remote_test`: command parsing, result formatting, multi-part splitting, BUSY and UNKNOWN formatting, protocol detection (for chat filtering), round-trip encode/decode, malformed input rejection, the invariant that all command and result variants are caught by the protocol filter, and managed-variant chat filtering (all protocol messages filtered, normal text passes through) |

Not brought over: the parts of `crosscheck` for apps left out here, the Bluetooth part of `phone_check`, the `dm_model`
comparison with versions 1.45.1 and 1.45.2 (needs NightSignal's history), and NightSignal's unit tests, simulator and fuzzer,
and its check that NightGlass reads the card (`nightglass_reads`), which was not run on cards written here.

## Flashing

The files are in `out_nightsignal/` (not in git). Hold G0 while plugging in if the port does not appear.

**Everything, erasing the Cardputer's settings and its copy of the key:**

    esptool --chip esp32s3 --port PORT --baud 921600 write_flash 0x0 out_nightsignal/NightSignal-1.6-full-flash.bin

**Keeping them** (the settings area at 0x9000 is not touched):

    esptool --chip esp32s3 --port PORT --baud 921600 write_flash 0x0 out_nightsignal/bootloader.bin 0x8000 out_nightsignal/partitions.bin 0xe000 out_nightsignal/boot_app0.bin 0x10000 out_nightsignal/NightSignal-1.6-app.bin

**M5Launcher:** copy `NightSignal-1.6-app.bin` to the card and install it from there. By its source (main, 22 December 2026)
the launcher makes a slot of the size needed, and about 6.5 MB is free on 8 MB if no other app is installed. Not tried, and
older launcher versions may refuse it. Evil's `generic-cardputer` build is no help here: it has the same 4 MB slot and no
keyboard, so this module would not be listed.

## First test

1. Card in (with your key on it), LoRa cap **and antenna** on. If you set `mesh_service=0`, take it out of `/evil/config/config.txt`
   (or Settings → *Enable NightSignal background*). Switch on and **open nothing**: **the menu must answer the keys at once**, and the
   top line should show `M:0` within a few seconds. Then open NightSignal and press `i`: *Radio* says `on`. A red `M:-`, or a restart
   by itself: the last `start:` and `not started:` lines of `/meshtastic/log.txt` say why.
2. From a NightSignal or stock Meshtastic node, send this one a **direct message**. Expect a beep (Evil's Settings, *Sound*, must be on), the sender's name in the top line,
   then `M:1`; and "delivered" on the sender.
3. Open another tool that stays on its screen (File Manager, for example) and send a second one. Expect the beep and "delivered"
   again **while that tool is open**.
4. Back at the menu, open NightSignal: both are there. Press `i` and note **free and lowest memory**. Then switch off and on: both are
   still there.
5. With the serial log open (115200), open and leave a few tools, once with WiFi joined. Note any `[LEAK]` line and any
   `[NightSignal] stopped:` line and the tool named after it.
6. **In and out of tools (1.3.4).** Turn the service on again (`mesh_service=1`; it is 0 on the card of the freeze). Have another node send a
   message every 20 seconds or so. For ten minutes open and leave tools one after the other, large ones (the screen says "NightSignal
   paused") and small ones, some while a message is going out. Expect: the keys always answer, and `M:` is back within some seconds at the
   menu. **If it stands still, wait 15 seconds before switching off:** a restart by itself means the guard caught it. Either way
   keep the card's `/meshtastic/log.txt`: its last lines name the tool and the step.
7. **Last heard and the path test (1.3.6).** With a second node on, open the private conversation with it: "heard … ago" under the title. Press `h`:
   "It is on the air", with the way there and back. Switch the other one off, wait 30 seconds, Enter: after a minute "no answer". Then write a text
   while a test is still asking: it must go out as usual.
8. **Sound (1.4).** First switch Evil's own sound on (Settings → Sound; it is off on a new card, and then only urgent messages
   beep). `v` in NightSignal: `,` and `/` must be heard to change. Switch *Mute public* on and have the other node write on the channel, then to
   you alone: only the second beeps, both show. Leave NightSignal and repeat in the menu: the banner of the first has a crossed speaker. Send a text with
   a bell (the bell in the Meshtastic app's quick messages): loud. Switch off and on: the settings are still there.
9. **A stuck radio (1.4.1)** cannot be made on purpose without a risk to the hardware: **never send without the antenna.** Use it as always, and look for
   `radio re-init` in `/meshtastic/log.txt`. After each there should be `radio up again and listening` and no need to switch off.
10. Start the captive portal and see whether `M:` turns to `M:-`; stop it, and it should come back.

