# Freumh Sofle

ZMK config for an Eyelash Sofle: a working roller driver, a home-row-mod
layout, and status screens with a growing plant on the right half.

The left half is the one you plug in or pair with ("Freumh Sofle"). Sys (NAV +
Q, or NUM + P) has ten Bluetooth slots on the digit keys, USB/BLE switching,
Off and Idle. Press reset to wake it from Off, and any key from Idle, where it
also goes after an hour without typing.

## Layout

UK QWERTY with a number row. Hold a thumb key and the home row under that hand
becomes Shift, Ctrl, Alt and Super. NAV has arrows on HJKL. NUM has the digits
under the left hand and F1-F10 on the top row; from it, M, comma and full stop
switch to F1-F10, F11-F20 and F21-F24 over the digits. F13 is Compose on the
computer. Every layer is in `layers.txt`.

Change it live with ZMK Studio (https://zmk.studio) over USB on the left half.

## Flashing

Get the `.uf2` files from the latest Actions build, double-tap a half's reset
(or Boot on Sys), and copy that half's file onto the drive that appears.
`settings_reset` wipes pairings and Studio changes.

With Nix: `nix build .#firmware`, or `nix develop` for `build` and `flash`.

`scripts/firmware-rev` asks the left half, over USB or Bluetooth, which commit
its firmware was built from (`-dirty` if it had uncommitted changes). Over
Bluetooth it is also the device's firmware revision.

Hardware problems: the shop, 380465425@qq.com.
