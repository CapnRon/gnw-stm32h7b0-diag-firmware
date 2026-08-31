# Game & Watch STM32H7B0 Diagnostic Firmware

This is a diagnostic test firmware for the Nintendo Game & Watch, built and
tested on the Zelda edition (STM32H7B0VBTx). The button handling keeps the
Mario edition's shared TIME/SELECT and GAME/START inputs on purpose, so the
same firmware should also work on the Mario edition (STM32H7A3). Use it to
check hardware health after a repair. It is a fork of
[kbeckmann/game-and-watch-retro-go](https://github.com/kbeckmann/game-and-watch-retro-go).

> **This branch (`flash-test`) adds a destructive flash march test that runs
> on every boot, before anything else.** It permanently erases internal
> flash bank2, the unused tail of bank1, and the *entire* external
> QSPI/OSPI chip. See [Flash march test](#flash-march-test-this-branch)
> below before flashing it to a console with data you care about.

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

## Flash march test (this branch)

On top of everything above, this branch runs a destructive march-style
test of every flash region *not* holding this firmware's own code, right
after boot, before the interactive screen appears:

- The unused sectors of internal flash **bank1**, beyond this firmware's
  own image (it's small -- well under bank1's real capacity, see below).
- All of internal flash **bank2**. This part's bank2 isn't in ST's public
  datasheet at all -- see the "Nintendo's real flash geometry" note below.
- The **entire external QSPI/OSPI NOR chip**, detected via JEDEC ID.

Each region gets erased, then run through several erase+program+verify
passes (erase-check, checkerboard + bit-complement, address-in-data),
each verified both ascending and descending, then left erased. Progress
and a paged failure-address report (LEFT/RIGHT to page, A to continue)
show on the LCD; every failure is also logged via `printf` into `logbuf`.
After the report, it falls through into the normal diagnostics described
above.

**This build carries no assets in external flash on purpose** -- there is
nothing there to lose, which is what makes wiping the whole chip safe to
do unconditionally on every boot. Do not flash this build to a console
where you want to keep whatever's currently in external flash (a save
file, a stock firmware backup living there, etc.) -- back it up first
with `gnwmanager dump --location ext --file backup.bin`, or use the
`main` branch instead.

### Nintendo's real flash geometry

ST's public "value line" datasheet for the STM32H7B0 documents a single
128KB flash bank. Nintendo's actual die (idcode `0x10016480`) is
genuinely dual-bank, **256KB per bank**, with the second bank entirely
undocumented by ST. This is independently verified by the patched
openocd-git build already referenced in this repo's flashing
instructions below -- see its
`0001-Extend-bank1-and-enable-bank2-of-STM32H7B0VBTx.patch`, titled
exactly that: *"Extend bank1 and enable bank2."* `Makefile.common`
patches the fetched CMSIS header's `FLASH_END` to match, so
`HAL_FLASH_Program`'s address-based bank2 detection actually works
instead of silently rejecting every bank2 write.

### Building

Same as [Building](#building) above -- no extra flags needed:

```bash
make -j8 GNW_TARGET=zelda EXTFLASH_SIZE_MB=64
```

### Flashing this build

Flash **bank1 only**. Do not flash anything to `ext` -- the march test
erases it on first boot regardless, so there is nothing to gain by
writing assets there first, only time lost.

```bash
gnwmanager flash --location bank1 --file build/gw_retro_go_intflash.bin
```

**If this fails with `Unexpected response from debug probe. BAD_SEGFAULT`,**
this is a known bug in `gnwmanager`'s own internal-flash write path (seen
on pip `gnwmanager` 0.22.1), unrelated to this branch's changes. Work
around it by writing bank1 directly with a patched OpenOCD build instead
of going through `gnwmanager`:

1. Build patched OpenOCD from
   [kbeckmann/ubuntu-openocd-git-builder](https://github.com/kbeckmann/ubuntu-openocd-git-builder)
   (its `0001-Extend-bank1-and-enable-bank2-of-STM32H7B0VBTx.patch` is the
   same one referenced above -- this is what makes OpenOCD itself aware
   of the real 256KB dual-bank layout, independent of anything in this
   repo). Installs to `/opt/openocd-git/bin/openocd` by default.

2. Program bank1 directly, bypassing `gnwmanager`'s flashing code path
   entirely:

   ```bash
   /opt/openocd-git/bin/openocd \
     -c "adapter speed 4000" \
     -c "source [find interface/stlink.cfg]" \
     -c "source [find target/stm32h7x.cfg]" \
     -c "init" \
     -c "reset halt" \
     -c "program build/gw_retro_go_intflash.bin 0x08000000 verify reset exit"
   ```

   Swap `interface/stlink.cfg` for `interface/jlink.cfg` or
   `interface/cmsis-dap.cfg` if you're not using an ST-Link probe (see
   `gnwmanager`'s own
   [`openocd_backend.py`](https://github.com/BrianPugh/gnwmanager/blob/main/gnwmanager/ocdbackend/openocd_backend.py)
   for the exact per-probe args it uses, if you need to match them).
   A successful run ends with `** Verify Started **` / `** Verified OK **`
   and `Info : Bank (0) size is 256 kb, base address is 0x08000000` --
   that `256 kb` is OpenOCD's patched driver confirming the real bank
   size against the live chip, not the documented 128KB.

3. The board reboots into the new firmware immediately after
   `reset exit`, and the march test starts right away. Expect the
   external-flash pass alone to take on the order of an hour or more on
   a large chip (tens of thousands of erase/program/verify cycles at
   NOR speeds) -- this is normal, not a hang. If you have SWD access
   handy and want to check progress without disturbing the running
   test, `logbuf` is a 4KB ring buffer at a fixed RAM address (find it
   with `arm-none-eabi-nm build/gw_retro_go.elf | grep ' logbuf$'`) that
   captures every `printf`, including a running account of which region
   and address is currently under test; reading it over SWD does not
   require halting the core.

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

## Troubleshooting

### `gnwmanager flash --location bank1 ...` fails with "OpenOCD lost contact with the target"

```
Error communicating with device (OpenOCD lost contact with the target while
reading 0x24025D6C. The CPU likely entered low-power/standby and could not
be halted -- try releasing the Game & Watch power button at the same time as
running this command.). Is it ON and connected?
```

This message is generic -- `gnwmanager` prints it any time an OpenOCD memory
read comes back empty, regardless of the actual cause, so the specific
address in the message isn't meaningful on its own. Before assuming it's a
power/standby timing issue (the message's own suggestion), check the more
likely cause first:

**Check whether the device is actually unlocked.** Run `gnwmanager info` and
look at the `Locked?:` line. If it says `LOCKED`, a stock (factory) console's
read-out protection (RDP) is still active, and the chip's flash controller
will reject internal-flash writes -- this can surface as the same
"lost contact" error above instead of a clean protection error. `bank1`
writes will keep failing until the device is actually unlocked, no matter
how the power button is held. Writes to `ext` (external flash) are not
blocked by RDP, so if `ext` flashes fine while `bank1` fails, this is the
first thing to check, not a red herring.

If `gnwmanager info` really does say `UNLOCKED` and this still happens, then
it's worth trying the power-button suggestion in the error message, and
checking the debug probe's cable/connection -- `bank1` writes take longer
and do more read/verify cycles than `ext` writes, so a marginal SWD
connection is more likely to show up there first.

### `gnwmanager unlock` fails with `gnwmanager.cli.devices.AutodetectError`

```
File ".../gnwmanager/cli/_unlock.py", line 111, in unlock
    device = DeviceModel.autodetect(gnw)
File ".../gnwmanager/cli/devices.py", line 126, in autodetect
    raise AutodetectError
gnwmanager.cli.devices.AutodetectError
```

`gnwmanager unlock` (without an existing backup) tries to identify the
console model by reading a small chunk of ITCM RAM and comparing its hash
against known stock Mario/Zelda firmware. This error means neither matched
-- the device isn't currently running firmware `gnwmanager` recognizes as
stock.

The most common way to land here: an **earlier unlock attempt got partway
through** (e.g. it successfully flashed the unlock payload to external flash
and rebooted into it) and then failed at a later step. The device is now
running that payload instead of stock firmware, so every subsequent
`gnwmanager unlock` attempt hits this same autodetect failure, even though
the original console genuinely was a normal stock unit.

**If you still have the original attempt's backup directory** (the
timestamped `backups-YYYY-MM-DD-HH-MM-SS/` folder printed when `unlock`
first ran, or wherever `--backup-dir` pointed), point at it again:

```bash
gnwmanager unlock --backup-dir=<that folder>
```

This skips re-reading anything it already saved (it validates existing
`itcm_backup_*.bin`/`flash_backup_*.bin`/`internal_flash_backup_*.bin` files
instead of re-detecting from the device) and resumes from wherever it
actually left off.

**If that backup directory is gone, or the original attempt never got far
enough to create it**, the direct, no-backup unlock path skips identifying
or backing up anything first:

```bash
gnwmanager unlock --no-backup
```

This directly writes the RDP option-byte unlock sequence and erases the
device. It won't leave you with your own personal backup of this specific
console's firmware, but stock Mario/Zelda firmware dumps are common and
readily available in the Game & Watch modding community if you want to
restore stock firmware later -- there isn't anything unique to this
particular unit that only its own backup could recover. After it completes
and you power-cycle, flash this diagnostic firmware normally (see
[Flashing tools](#flashing-tools) above).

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
