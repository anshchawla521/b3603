# CLAUDE.md

Guidance for Claude Code (and a quick orientation for humans) working in this
repository.

## What this is

Alternative firmware for the **B3603** adjustable buck-converter bench power
supply, continuing [baruch/b3603](https://github.com/baruch/b3603). The current
focus is **front-panel button support**.

Bare-metal C for an 8-bit MCU. No RTOS, no HAL in the hot paths — the code
writes hardware registers directly.

## The hardware, in one table

| | |
|---|---|
| MCU | **STM8S003F3P6**, TSSOP-20 |
| Flash | **8192 bytes** — the binding constraint |
| RAM | 1 KB |
| EEPROM | 128 B at `0x4000` (currently unused, reads all zeros) |
| Option bytes | 64 B at `0x4800` |
| Clock | internal 16 MHz HSI, `CLK_CKDIVR = 0` |
| Programming | **SWIM** via ST-Link/V2 (not SWD, not JTAG) |
| UART | 38400 8N1 |

## Read these first

- `docs/STM8-PIN-REFERENCE.md` — GPIO register model, verified pin map,
  `pinout_init()` decoded, the two-pin/four-button scan, option bytes,
  `CFG_GCR`
- `docs/TOOLCHAIN.md` — exact tool versions, build/flash/read commands,
  debugging, recovery
- `docs/CHANGELOG.md` — history and the required format for new entries

`docs/` also holds the real ST documents: the STM8S003F3 datasheet, RM0016
reference manual, the SWIM protocol manual, the flash/EEPROM programming notes,
and the board schematics. **Check them rather than recalling register details
from memory.**

## Four things that will bite you

### 1. The firmware disables SWIM on purpose

`src/main.c:785` sets `CFG_GCR |= 1` (bit 0 = `SWD`, "SWIM disable"), because
**PD1 is both the SWIM pin and a button line**. Once the firmware boots, the
chip stops answering the debugger and `stm8flash` reports `SWIM error 0x09`.

That is not a fault. To connect: hold NRST low while starting the command, or
power-cycle with the tool already running, or build with `debug_enable` defined
(which also compiles out `detect_button_press()` — buttons and debugger are
mutually exclusive, same pin).

### 2. AFR0 must be set, and flashing does not set it

`OPT2` bit 0 (`0x4803`) routes `TIM2_CH1`→PC5 and `TIM1_CH1`→PC6, the Vout and
Iout PWM outputs. Without it there is no output control. It lives in the
option-byte region, so programming the firmware image alone will not set it —
use STVP's Option Bytes tab or `stm8flash -s opt`.

Use **Table 14** of the datasheet (20-pin). Table 13 is the 32-pin part, where
AFR0 is "Reserved" — the opposite answer.

### 3. Flash is nearly full

The image is now 7819 of 8192 bytes. **373 bytes free.** Check the `CODE`
line in the `.map` after every build. Removing UART strings is the usual way to
buy space — that is how the button code was fitted in the first place.

### 4. `CR2` on an INPUT pin is the external interrupt enable

This one cost a whole debugging session. The meaning of `CR1` and `CR2` flips
with `DDR`:

| `DDR` bit | `CR1` means | `CR2` means |
|---|---|---|
| 0 (input) | pull-up enable | **external interrupt enable** |
| 1 (output) | push-pull / open-drain | output slope (speed) |

`pinout_init()` set `PA_CR2` bit 3 while PA3 was an input, arming the Port A
interrupt (IRQ3, vector `0x8014`). SDCC emits a real vector only for interrupts
you declare; every other slot holds `82 00 00 00`, a `JPF` to `0x000000`. So
the first interrupt after `rim` jumped into RAM and re-fired forever. It was
invisible for years because interrupts were never globally enabled.

**Before setting any `CR2` bit, check that pin's `DDR` bit.** And if you enable
interrupts, audit every `CR2` bit in the codebase first.

Related: UART1_TX on PD5 must be set as an **output** or the peripheral shifts
bytes out into an undriven pin — `USART1_SR` will happily report TXE and TC
while nothing reaches the wire.

## Commands

Build (PlatformIO, the project's own way):

```powershell
pio run
```

Quick compile check without PlatformIO:

```powershell
sdcc -mstm8 --std-c99 -Iinclude -c -o build/ src/main.c
```

**Always dump before writing anything:**

```powershell
stm8flash -c stlinkv2 -p stm8s003f3 -s flash -r stock-flash.bin
```

Full command set in `docs/TOOLCHAIN.md`.

## Conventions

- **Register writes get a comment naming the pin and the mode.** Follow the
  existing style: `PC_DDR &= ~(1 << 7); // making pin as input`. Someone reading
  `PD_CR1 |= (1 << 1)` cannot tell pull-up from push-pull without knowing
  `DDR` — say which.
- **Set `ODR` before `DDR`** when making a pin an output, so it never briefly
  drives the wrong level. `pinout_init()` does this deliberately for PB4
  ("For safety we start with off-state").
- Registers are defined in `include/address_definitions.h` as pointer
  dereferences. Add new ones there, not inline.
- `src/` holds implementation, `include/` the headers. PlatformIO layout.

## Working rules

- **Record every change in `docs/CHANGELOG.md`**, using the template at the
  bottom of that file: pin, register, bit, mode, and what was verified versus
  assumed. This is the project's main requirement — the owner is using this
  repository to learn STM8, so a change that is not explained is not finished.
- **Never run `stm8flash -u`.** It mass-erases the chip to clear readout
  protection and destroys the firmware irreversibly. ROP is currently **off**
  (`OPT0 = 0x00`), so there is no reason to.
- **Never run `-w` without taking an `-r` dump first**, and say so before doing
  it.
- **Ask before every `git push`, every time.** Committing is local and
  reversible, so commit freely; pushing publishes to a public GitHub repository
  and is the owner's call. A previous "push it" does not carry over to the next
  commit, however routine the change.
- Distinguish verified from assumed in anything you report. Hardware claims
  should come from a datasheet section, a register read, or an observed command
  output — not recollection.

## Current state

Buttons are **implemented** (SET/OK/UP/DOWN per the original manual) on a 1 ms
TIM4 tick with 25 ms debounce and hold-to-repeat. Flashed to hardware and
confirmed running: PC stays in flash, `SP` is stable, and `systick_ms`
advances at 1 kHz. See `docs/CHANGELOG.md`.

Fixed along the way: the PA3 external-interrupt bug (hazard 4 above), UART1_TX
never being set as an output, an `eeprom.c` operator-precedence bug that made
every EEPROM write silently fail, and the display glyph range.

**Confirmed working on hardware:** output voltage and current, both calibrated
against a meter at two points each (set path and display path separately, all
four coefficient pairs in `src/config.c`, verified by reading them back with
`RCALIBRATION`); **all four front-panel buttons**; and the serial link in both
directions at 38400 8N1. TX and RX needed swapping at the adapter. `RSTATUS`
and `CONFIG` are the quickest way to see what the board thinks, and
`docs/UART-PROTOCOL.md` documents the whole command set.

All four buttons are confirmed on hardware, hold-to-repeat and its 10x
acceleration included.

**Watching buttons over serial:** only SET and OK print anything. UP and DOWN
are silent by design -- hold-to-repeat would flood the link at ~25 lines/s -- so
confirm them by reading `CONFIG` and comparing `VSET`/`CSET`, not by waiting
for a `BTN` line.

**Debugging a build with buttons enabled:** OpenOCD cannot attach once the
firmware runs, because `detect_button_press()` drives PD1 and PD1 is the SWIM
line. It stops after `Target voltage:`. `stm8flash` still connects reliably —
use it to reflash. `reset halt` via OpenOCD works, so you can still inspect
startup; you just cannot observe the running loop.

Remaining gaps: `detect_button_press()` still uses a duplicated register write
as a timing delay; `ensure_afr0_set()` still contains unreachable code
(deliberately left — it would now really program option bytes); power and
capacity display positions are not implemented (373 bytes of flash free).
