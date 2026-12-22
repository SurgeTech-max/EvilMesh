# Taking a newer message core from NightSignal

Fixes flow **NightGlass → NightSignal → here**. Fix the core in NightSignal, not here.

| What | Where |
|---|---|
| The core: NightSignal's `lib/cpcore` files, unchanged except for `core.patch` | `src/modules/mesh/meshtastic/core/` |
| The NightSignal commit they are from | `src/modules/mesh/meshtastic/UPSTREAM` |
| This port's changes to them: 40 nodes, 16 texts, and work buffers that are given back on closing (`MT_WORK`) | `src/modules/mesh/meshtastic/core.patch` |
| This port's own file among them | `core/scratch.h`, `core/scratch.cpp` |
| The adapter, written for Evil | `meshnode.*` (keys, files, loop), `meshradio.*` (radio), `meshtastic.*` (screens) |

The first commit is `569a8ac` (NightSignal 1.2: NightGlass 1.46.1's delivery and 1.47's list of conversations).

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
7. `tools/build.sh cardputer`. **The app `.bin` must be 4,194,304 bytes or less:** the build does not check this.
8. Change `NS_VERSION` in `meshtastic.h`, commit, and test on a device.

## The hooks

For each file `news` lists on the left, compare its change with the place on the right:

| NightSignal | Here | Look for |
|---|---|---|
| `mtmesh.h` | `meshnode.cpp`, `start()` and `poll()` | new fields or calls NightSignal sets at the start or in its loop |
| `src/mtapp.cpp`, files | `meshnode.cpp`: `confLine`, `ownKey`, `savePeerKeys`, `saveNodes`, `loadChat` | new lines or files on the card. The formats must stay the same: the card is shared |
| `src/mtapp.cpp`, screens | `meshtastic.cpp` | new message states or reasons (`MTC_`, `MTW_`) |
| `src/mtapp.cpp`, `logEvents` | `meshnode.cpp`, `logEvents` | new `MtEvent` kinds |
| `src/meshapp.cpp`, `poll` | `meshnode.cpp`, `radioLoop` | the order: receive, acknowledge, gap, listen, send |
| `src/lora.cpp` | `meshradio.cpp` | any radio setting; **what goes on the air must be the same** |
| `src/older.cpp`, `olderlog.h` | `meshnode.cpp`, `keepTexts`; `meshtastic.cpp`, `pages…` | the file of older messages |
| `MT_NODES` there | `NODES_FILE` in `meshnode.cpp` | nodes in `nodes.txt` (64) |
