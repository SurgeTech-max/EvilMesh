# Licensing notes

This fork is released under the MIT license (see [LICENSE](./LICENSE)), as Evil-M5Project is, together with NightSignal's own code
(`src/modules/mesh/meshtastic/`).

The two files that came from other projects under copyleft licences, `rf_gate.h` (AGPL-3.0, permission never obtained) and
`protopirate.h` (GPLv3, used with its author's permission), are **no longer in this fork**: they were removed with the Sub-GHz tools,
and so were the prebuilt upstream images in `binaries/` that contained them. Do not bring them back from upstream. Both remain in the
git history from before that, as in upstream's.

What is not MIT and stays:

- `third_party/material-icons` (the menu icons in `src/core/material_icons.h`): Apache-2.0.
- `utilities/WiFi-Radar-Wireshark/evil-wifi-radar-extcap.py`: a script for a PC, marked GPL-3.0-or-later by Evil's author. It is not
  part of the firmware.
- The libraries the firmware is built with keep their own licences (they are not in this repository).
