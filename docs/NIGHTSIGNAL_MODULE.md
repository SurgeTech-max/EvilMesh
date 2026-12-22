# NightSignal, as an Evil module

NightSignal 1.2 for the Cap LoRa-1262 on the Cardputer-Adv: menu **Mesh / Comms → NightSignal**. It speaks Meshtastic on the air,
unchanged, with stock Meshtastic nodes and with NightSignal and NightGlass.

**Nothing here has been tried on a device.** It builds, and the computer-side tests pass. The radio code (`meshradio.cpp`)
is covered by no test.

## What it does

- Texts on all channels, private (encrypted) messages, replies, thumbs up, delivery marks, node list, status page.
- Relaying, signing, telemetry and position sending work as set in NightSignal. They cannot be changed here.
- The node runs **only while the module is open**. Closed, nothing is received or acknowledged.

| Key | Does |
|---|---|
| Enter | open a conversation; write; send |
| `n` | node list: type part of a name, Enter writes to that node |
| `i` | status page: free memory, radio, keys |
| `r` / `+` | reply to / thumbs up for the newest message |
| `p` | next conversation |
| `;` `.` | up, down; `;` at the top opens older messages from the card |
| Tab | the message just announced |
| ESC | back; on the first page, leave |

Marks before your own texts: `>` sending, `-` sent, `~` relayed, `+` delivered, `!` failed.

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

On closing, the radio chip is left in standby, as Evil's other LoRa modules leave it. NightSignal puts it to sleep.

## Size

| | Evil alone | With the module | |
|---|---|---|---|
| App image | 3,979,888 | 4,078,272 | +98,384 bytes; 116,032 left in the 4 MB slot |
| Static RAM | 137,596 | 138,580 | +984 bytes, kept while closed |

Memory while open is **counted from the structures, not measured**: about 40 KB, of which 28 KB in one block. Reading older
messages takes 5.5 KB more. The declared budget is 56 KB. Own stack use is at most 3.3 KB of the 8 KB, before the SD
driver's share. Evil adds its screen buffer (about 10 to 31 KB) when there is room, and draws directly when there is not. The
status page and the serial log show the real figures.

**Limits: 40 nodes and 16 texts in memory** (NightSignal: 64 and 32). Older texts are read from the card, and nodes there is
no room for stay in `nodes.txt`. If memory is short, lower `MT_NODES` and `MT_CHAT` in `core/mtmesh.h`, then run
`core.sh patch` (`docs/UPSTREAM.md`).

## Tests

`tools/meshtastic/run_all.sh`; add `mutate` to check that deliberately broken copies fail.

| Test | Covers |
|---|---|
| `crosscheck` | framing, AES, HMAC against Python |
| `pki_check` | private-message crypto against Python's `cryptography` |
| `relay_stress` | relaying rules in simulated meshes |
| `dm_model` | delivery of direct messages |
| `phone_check` | packets read with Meshtastic's own classes, over the phone protocol without Bluetooth |
| `module_test` | new: this module's keys, screens and files, with a second node in place of the radio |

Not brought over: the parts of `crosscheck` for apps left out here, the Bluetooth part of `phone_check`, the `dm_model`
comparison with versions 1.45.1 and 1.45.2 (needs NightSignal's history), and NightSignal's unit tests, simulator and fuzzer,
and its check that NightGlass reads the card (`nightglass_reads`), which was not run on cards written here.

## Flashing

The files are in `out_nightsignal/` (not in git). Hold G0 while plugging in if the port does not appear.

**Everything, erasing the Cardputer's settings and its copy of the key:**

    esptool --chip esp32s3 --port PORT --baud 921600 write_flash 0x0 out_nightsignal/NightSignal-1.2-full-flash.bin

**Keeping them** (the settings area at 0x9000 is not touched):

    esptool --chip esp32s3 --port PORT --baud 921600 write_flash 0x0 out_nightsignal/bootloader.bin 0x8000 out_nightsignal/partitions.bin 0xe000 out_nightsignal/boot_app0.bin 0x10000 out_nightsignal/NightSignal-1.2-app.bin

**M5Launcher:** copy `NightSignal-1.2-app.bin` to the card and install it from there. By its source (main, 22 December 2026)
the launcher makes a slot of the size needed, and about 6.5 MB is free on 8 MB if no other app is installed. Not tried, and
older launcher versions may refuse it. Evil's `generic-cardputer` build is no help here: it has the same 4 MB slot and no
keyboard, so this module would not be listed.

## First test

1. Card in, LoRa cap **and antenna** on. Open NightSignal, press `i`: note the free and lowest memory. The serial log
   (115200) has the same in the line `[NightSignal] open: heap ...`.
2. Radio should say "on", with the same region, preset and frequency as the other node.
3. A text each way on channel 0 with a NightSignal Cardputer, then a private one each way: it should end with `+`.
4. The same with a stock Meshtastic node, if there is one.
5. Leave the module and open it again: the messages are still there. If the serial log says `[LEAK] NightSignal left N bytes`,
   note N, and whether it comes again the second time.
