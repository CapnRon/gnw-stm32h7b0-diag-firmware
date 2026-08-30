# Game & Watch STM32H7B0 Diagnostic Firmware

This is a diagnostic test firmware for the Nintendo Game & Watch, built and
tested on the Zelda edition (STM32H7B0VBTx). The button handling keeps the
Mario edition's shared TIME/SELECT and GAME/START inputs on purpose, so the
same firmware should also work on the Mario edition (STM32H7A3). Use it to
check hardware health after a repair. It is a fork of
[kbeckmann/game-and-watch-retro-go](https://github.com/kbeckmann/game-and-watch-retro-go).

## Why this firmware exists

A previous tool corrupted the STM32H7B0 option bytes on this board. The
corruption locked the flash and force-enabled the hardware watchdog. This
firmware includes a fix. On every boot, it checks the option bytes. If they do
not match a known-good reference value, it corrects them.

Use this firmware to check these things after a repair:

- The LCD panel and backlight work.
- Every button reports its correct state.
- The watchdog and option bytes stay correct across reboots.
- The speaker and volume control work.
- The battery and charge-status sensor work.
- STANDBY mode and the power-button wakeup path work.

## What the firmware shows on screen

- A smooth scrolling color-bar pattern fills most of the screen.
- A status panel at the bottom shows all ten buttons, each as a labeled box.
  A box turns green when you press that button, dark gray when released.
- A status readout in the top-right corner (three stacked lines).
- A bouncing image moves around the color-bar area, like an old Amiga demo.
  Use this to check the LCD refresh and framebuffer at a glance.

### Button panel legend

Each box in the bottom panel is labeled with one of these abbreviations:

| On-screen label | Button      |
|------------------|-------------|
| `LEFT`           | D-pad Left  |
| `UP`             | D-pad Up    |
| `RIGHT`          | D-pad Right |
| `DOWN`           | D-pad Down  |
| `A`              | A           |
| `B`              | B           |
| `TM/SEL`         | TIME / SELECT (shared input -- see [Known hardware note](#known-hardware-note)) |
| `GM/STR`         | GAME / START (shared input -- see [Known hardware note](#known-hardware-note)) |
| `PAUSE`          | PAUSE (also cycles volume, see below) |
| `POWER`          | POWER (also powers off on a 5s hold, see below) |

### OSD status readout legend

Top-right corner, one line each, white text on black unless noted:

| Line | Format | Meaning |
|------|--------|---------|
| 1 | `VOL:n/9` | Current volume level, 0-9 |
| 2 | `p% STATE` | Battery percentage, then charge state: `CHG` (charging), `DISC` (discharging), `FULL` (fully charged), `NOBAT` (no battery detected) |
| 3 | `OPT:OK` (green) / `OPT:FIXED` (yellow) | Option-byte check result for this boot -- `OPT:OK` means they were already correct, `OPT:FIXED` means the firmware corrected them just now |

## Key presses

| Action | How |
|--------|-----|
| **Play a sound** | Press any of the 10 buttons. The firmware picks one sound effect at random from a small built-in set on every new button press. Checks the SAI audio peripheral and speaker. |
| **Change volume** | Press **PAUSE**. Each press advances one step through the volume table (`VOL:0/9` up to `VOL:9/9`), then wraps back to `VOL:0/9` on the next press after max -- it only cycles forward, there is no separate volume-down button. Play a sound right after to hear the new level. |
| **Power off** | Hold **POWER** down continuously for 5 seconds. This checks STANDBY mode and the power-button wakeup path. |
| **Power back on** | Press **POWER** again after powering off. |

## Known hardware note

Some buttons share one logical input. `TIME` and `SELECT` share one bit.
`GAME` and `START` share one bit. This is normal. The original firmware
design uses this so the same code works on both the Mario and Zelda models.

## Prerequisites

1. **Clone with submodules.** This repo depends on two git submodules
   (`retro-go-stm32` and `LCD-Game-Emulator`). If you already cloned without
   `--recursive`, the build fails with an error like
   `No rule to make target 'build/core/miniz.o'` -- that file lives inside
   the `retro-go-stm32` submodule, which is empty until you initialize it:

   ```bash
   git clone --recursive https://github.com/CapnRon/gnw-stm32h7b0-diag-firmware.git
   # or, if you already cloned without --recursive:
   git submodule update --init --recursive
   ```

2. **ARM GCC toolchain**, version 10 or newer (`arm-none-eabi-gcc`). The
   build checks the version and refuses to proceed on anything older.

   ```bash
   apt-get install gcc-arm-none-eabi
   arm-none-eabi-gcc --version   # confirm it reports 10.x or higher
   ```

   If your distro only ships an older version, install a newer one from
   [ARM's own GNU toolchain releases](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads)
   instead, and point the build at it with `GCC_PATH=/path/to/toolchain/bin`
   (see the `make help` output for every override variable).

3. **Python 3** and this repo's Python dependencies (used by the build's
   ROM/asset-checking scripts):

   ```bash
   pip install -r requirements.txt
   ```

## Building

From the repo root, after the prerequisites above are done:

```bash
make -j8 GNW_TARGET=zelda EXTFLASH_SIZE_MB=64
```

`GNW_TARGET` must be `zelda` or `mario` (default `mario` if omitted).
`EXTFLASH_SIZE_MB` should match the external flash actually installed on
your board (this diagnostic firmware itself is small; this setting mainly
affects how much space the build system assumes is available for the asset
blob below). Run `make help` for the full list of build variables.

The sound and image assets are not stored in this repo. Build your own
asset blob from your own audio and image files with the script in
[`assets/`](assets/README.md).

## Flashing tools

This firmware is flashed with [gnwmanager](https://github.com/BrianPugh/gnwmanager),
not the `make flash` target the upstream project's own instructions use
below. Install it with:

```bash
pip install gnwmanager
```

`gnwmanager` needs a debug-probe backend. Its default backend is
[OpenOCD](https://openocd.org/), which most package managers ship
(`apt-get install openocd` on Debian/Ubuntu).

Flash the firmware and the asset blob as two separate steps:

```bash
gnwmanager flash --location bank1 --file build/gw_retro_go_intflash.bin
gnwmanager flash --location ext --file assets/assets.bin
```

See [`assets/README.md`](assets/README.md) for full asset-build and flashing
details.

## Credits

This firmware is a fork of
[kbeckmann/game-and-watch-retro-go](https://github.com/kbeckmann/game-and-watch-retro-go),
which is itself based on [ducalex/retro-go](https://github.com/ducalex/retro-go)
and [sylverb/game-and-watch-retro-go](https://github.com/sylverb/game-and-watch-retro-go).
See the original project for the full emulator feature set, controls, and
build instructions. This fork strips out the emulator and ROM-loading code
and replaces it with the diagnostic tests described above.

This firmware also builds against two upstream git submodules, unmodified:

- [kbeckmann/retro-go-stm32](https://github.com/kbeckmann/retro-go-stm32)
- [bzhxx/LCD-Game-Emulator](https://github.com/bzhxx/LCD-Game-Emulator)

Flashing this firmware to real hardware relies on
[BrianPugh/gnwmanager](https://github.com/BrianPugh/gnwmanager) and
[OpenOCD](https://openocd.org/). See [Flashing tools](#flashing-tools) above.

This project is licensed under the GNU GPL v2. See [LICENSE](LICENSE).
