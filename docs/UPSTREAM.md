# Taking a newer message core from NightSignal

Fixes flow **NightGlass → NightSignal → here**. Fix the core in NightSignal, not here.

| What | Where |
|---|---|
| The core: NightSignal's `lib/cpcore` files, unchanged except for `core.patch` | `src/modules/mesh/meshtastic/core/` |
| The NightSignal commit they are from | `src/modules/mesh/meshtastic/UPSTREAM` |
| This port's changes to them: 40 nodes, 16 texts, and work buffers that are given back on closing (`MT_WORK`) | `src/modules/mesh/meshtastic/core.patch` |
| This port's own file among them | `core/scratch.h`, `core/scratch.cpp` |
| The adapter, written for Evil | `meshnode.*` (keys, files, loop), `meshradio.*` (radio), `meshtastic.*` (screens), `meshservice.*` (the background service) |

| Taken | NightSignal commit | What came with it | In |
|---|---|---|---|
| first | `569a8ac`, 1.2 | NightGlass 1.46.1's delivery and 1.47's list of conversations | the first version here |
| 22 December 2026 | `62d2212`, 1.2.1 | NightGlass 1.47.1 (`a9b9e8a`): private texts and their confirmations get past a second relay | 1.3.3 |
| 23 December 2026 | `599dede`, 1.3 | NightGlass 1.47.2 and 1.48: in the core one new field (a waypoint sent to this node alone) and the version told to the phone app; in the adapter the log of private texts | 1.3.5 |
| 23 December 2026 | **`8bbe37a`, 1.4** | NightGlass 1.49: when a node was last heard, by any packet; the path test (a traceroute asked here); log events for both. In the adapter and the screens: the same as in NightSignal's `src/mtapp.cpp` | 1.3.6 |

**What 1.2.1 needed here.** `core.patch` fitted as it was; no new `MT_WORK`; the node's block grew by 272 bytes, to 29,000 (`NODE_BLOCK` in
`meshservice.cpp` must stay above it). In the adapter: `cardHold` in `meshnode.cpp` (nothing goes to the card by itself in the second before
a try), the new packet id in the log, and in `meshservice.cpp` the nodes that know the new tries are remembered over a pause. Not
taken: the phone app's part (no Bluetooth here), and the waiting of NightSignal's own other logs.

**What 1.3 needed here.** `core.patch` fitted; its line numbers were renewed. No new `MT_WORK`, and the node's block is still 29,000 bytes.
Nothing in the core changes what is sent, or when. 1.47.2's new log fields are not in the core but in NightSignal's `src/mtapp.cpp`, so
they were written into `meshnode.cpp`: what kept the loop before a packet and while it was on the air (module docs, "The log of
private texts"). **Not used here:** `wpToMe` (it only picks a mute for the waypoint's sound; waypoints make none here) and the
phone app's version (no Bluetooth). **Written anew here** (this module's 1.4, `meshsound.cpp`, not in
`core/`): the Sound page and the mutes, after `lib/cpcore/sound` but on Evil's settings and speaker; a bell always sounds, which it does not in NightSignal; and in 1.4.1 (`meshradio.cpp`) the short limit for a send and the re-init of a stuck radio. **Not taken:**
the `SOUND:` line of `/wxconf.txt` (this module never opens that file), and the battery part of 1.47.2 (Evil reads its own battery).

**What 1.4 needed here.** One hunk of `core.patch` did not fit: `mtmOnFrame` is now a wrapper around `onFrame`. The hunk went to `onFrame`, and the
wrapper's own `static MtAir` became a new `MT_WORK` (`WORK` in `core/scratch.cpp`: 6,928). The node's block grew by 272 bytes to 29,272. A turn needs 5,616
bytes of stack at worst (5,536 before; `STACK_SPARE` stays 5,888), so the log's new lines are put together in `Node`, not on the stack, and without
`%f`. What the core keeps in memory only (`airSeen`) is remembered over a pause in `meshservice.cpp`. How texts are sent and confirmed is
unchanged. **Not taken:** the name COMMS, the Guide's page (no help pages here; Tab opens the newest message), Bluetooth's reasons in the log, and
the tests `tools/mt_night` and `test_v149.cpp`; both were run once against the core here and passed.

## Steps

`NS` is a clone of NightSignal; fetch in it first. Nothing is ever written to it.

1. `tools/meshtastic/core.sh check $NS`: the core here is still that commit plus the patch.
2. `tools/meshtastic/core.sh news $NS`: the commits since then that touch the core, NightSignal's own hooks, or the tests.
3. `tools/meshtastic/core.sh take $NS [commit]`: copies the core in, applies the patch, updates `UPSTREAM`. If the patch no
   longer fits, nothing is changed: make the same few changes by hand on the new files, then `core.sh patch $NS`.
   It also lists files the core now needs, and buffers that would stay in memory. The ones in `mtmqtt.cpp` and
   `mtphone.cpp` are known: that code is not linked in. For each new `MT_WORK`, raise `WORK` in `core/scratch.cpp` by its
   size: if the block is too small, the device restarts the first time that code runs.
4. Re-check the hooks (below).
5. Take over changed tests by hand: here they have other paths, no Bluetooth part, and `scratch.cpp` in their file lists.
6. `tools/meshtastic/run_all.sh mutate`: every test must pass. `module_test` runs the adapter against the new core.
   Then `tools/check_all.sh linux`.
7. `tools/build.sh cardputer`. A turn of the node must still fit in `STACK_SPARE` (`meshservice.cpp`; module docs, "Stack"). **The app `.bin` must be 4,194,304 bytes or less:** the build does not check this.
8. Change `NS_VERSION` in `meshtastic.h`, commit, and test on a device.

## Updating Evil itself

**Do not bring back the removed tools from Evil-M5Project unless the owner of this fork asks for it:** Cap NFC, Chameleon, IR Remote,
TagTinker, Cap Sub-GHz (with `rf_gate.h`, AGPL), nRF24 Scanner, Cap LoRaWAN, PoisonMesh, PoisonCore, the SX1262 relay in Totem Compass,
and `binaries/`. A merge would restore them: leave them deleted.

The places in Evil's own files that keep NightSignal running, to be kept in a merge (`grep -rn meshservice src boards`):

| File | What |
|---|---|
| `core/kernel.cpp` | `begin()` at power-on; `pump()` in `kernelPumpBackground`; `toolStarts` / `toolOpen` / `toolEnds` around a tool; no light sleep; the `gps` command |
| `core/ui.cpp` | `M:` and the new-message line in the taskbar |
| `board_cardputer.cpp` | `pumpFromInput()` in the keyboard's `update()` |
| `settings.h`, `sd_usb.h`, `c5_serial.h` | the switch; off for SD on USB; no probing of the cap's pins |

## The hooks

For each file `news` lists on the left, compare its change with the place on the right:

| NightSignal | Here | Look for |
|---|---|---|
| `mtmesh.h` | `meshnode.cpp`, `startStep()` and `poll()` | new fields or calls NightSignal sets at the start or in its loop |
| `mtmesh.h`, "RAM only" | `meshservice.cpp`, `stopNode`, `keepHeard` and `started` | what the core keeps in memory only is lost at every pause here, not just at power-off |
| `src/mtapp.cpp`, `cardHold` | `meshnode.cpp`, `cardHold` | when the card may be written |
| `src/mtapp.cpp`, files | `meshnode.cpp`: `confLine`, `ownKey`, `savePeerKeys`, `saveNodes`, `chatLine` | new lines or files on the card. The formats must stay the same: the card is shared |
| `src/mtapp.cpp`, screens | `meshtastic.cpp` | new message states or reasons (`MTC_`, `MTW_`) |
| `src/mtapp.cpp`, `logEvents`, `logTimings` | `meshnode.cpp`, `logEvents`, `logTiming` | new `MtEvent` kinds, new fields in a line |
| `pwr::Step` in `src/` | `meshnode::Step` | new names of slow steps |
| `src/meshapp.cpp`, `poll` | `meshnode.cpp`, `radioLoop` | the order: receive, acknowledge, gap, listen, send |
| `src/lora.cpp` | `meshradio.cpp` | any radio setting; **what goes on the air must be the same** |
| `src/older.cpp`, `olderlog.h` | `meshnode.cpp`, `keepTexts`; `meshtastic.cpp`, `pages…` | the file of older messages |
| `MT_NODES` there | `NODES_FILE` in `meshnode.cpp` | nodes in `nodes.txt` (64) |
