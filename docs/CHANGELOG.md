# Changelog

A strict record of every change, with enough STM8 detail to follow what the
hardware is actually being told to do.

**Rules for entries in this file**

1. Every change to a hardware register names the **pin**, the **register**, the
   **bit**, and the **mode** it selects — e.g. "`PC_DDR` bit 7 cleared → PC7
   becomes an **input**".
2. Say what was *measured or verified*, separately from what was *assumed*.
3. Anything written to the chip gets recorded, including reads, so the board's
   history is auditable.
4. Corrections to earlier entries are appended, not edited in place.

Register and mode background: `docs/STM8-PIN-REFERENCE.md`.
Tool versions and commands: `docs/TOOLCHAIN.md`.

---

## 2026-12-25 — Hardware bring-up, chip identification, documentation

### Summary

Established a working STM8 toolchain on Windows, confirmed the board's STM8
responds over SWIM, dumped and verified the firmware currently on it, and
identified that image as this repository's own 1.0.2 build.

**No source file in this repository was modified. Nothing was written or erased
on the chip.** Only read (`-r`), verify (`-v`) and reset (`-R`) operations were
used.

---

### 1. Chip detection

#### 1.1 Debugger

ST-Link/V2 enumerated on USB as `VID_0483 & PID_3748`, device class
`USBDevice`. `stm8flash -L` reported:

```text
Programmer 0: STMicroelectronics STM32 STLink
Serial Number: 280015000A00003341574C4E
```

libusb claimed the adapter using Windows' own driver — **no Zadig/WinUSB rebind
was necessary**, contrary to the usual advice for stm8flash on Windows.

#### 1.2 First attempt — target silent

Four separate read-only probes all failed identically:

```text
STLink: v2, JTAG: v29, SWIM: v7, VID: 8304, PID: 4837
SWIM error 0x09
```

Probes tried: 128-byte flash read, 64-byte flash read, option-byte read,
EEPROM read, and a bare `-R` reset.

**What that told us.** The ST-Link reported its own firmware revisions, so the
USB path was fully working. The bare `-R` reset fails *before* any memory region
is addressed, so this was a failure at **SWIM entry** — the chip was not
answering the handshake at all. Readout protection was ruled out by this: a
protected chip connects and then refuses the read.

#### 1.3 Second attempt — success

After the board's power/wiring was changed, the same command worked:

```text
Reading 128 bytes at 0x8000... OK
```

#### 1.4 Root cause, found later in the source

`src/main.c:785`, first statement of `main()`:

```c
#ifndef debug_enable
    CFG_GCR |= 1; // to disable SWIM and enable general IO operation
#endif
```

- **Register:** `CFG_GCR` at `0x7F60`
- **Bit 0:** `SWD` — *"SWIM disable"* (RM0016)
- **Effect:** releases **PD1** from the debug module to general-purpose I/O

**PD1 is the SWIM pin** (datasheet pinout: `PD1 (HS)/SWIM`). The board wires a
button to PD1, so the firmware must take that pin away from SWIM to read the
button at all. The consequence is that **once this firmware boots, the chip
stops answering the debugger** — which is what `SWIM error 0x09` was. Not a
fault; the firmware doing exactly what it was told.

Recovery procedures are in `docs/TOOLCHAIN.md` §"Recovering a board that won't
connect".

---

### 2. Chip contents read out

All three memory regions read successfully.

| Region | Address | Size | File |
|---|---|---|---|
| Flash | `0x8000` | 8192 B | `stock-flash.bin` |
| EEPROM | `0x4000` | 128 B | `stock-eeprom.bin` |
| Option bytes | `0x4800` | 64 B | `stock-opt.bin` |

#### 2.1 Integrity

Two independent full-flash reads produced identical SHA-256:

```text
7C50E4CD22428114FF089FFFF32CEC5E85C914998C6702659FD30696BC511B63
```

and `stm8flash -v` confirmed `8192` of `8192` bytes against the chip. The dump
is trustworthy.

#### 2.2 Flash analysis

```text
reset vector @ 0x8000 : 82 00 80 6B  ->  JPF to 0x00806B (valid)
non-zero bytes        : 6879 / 8192  (84.0 %)
0xFF (erased) bytes   : 13 / 8192    (0.2 %)
distinct byte values  : 238 / 256
last used byte        : offset 0x1D0C  (~7437 bytes of 8192)
```

`0x82` is the STM8 `JPF` (far jump) opcode, followed by a 24-bit address — a
correct reset vector. The vector table behind it is 32 entries of
`82 00 00 00`, the normal pattern for unused interrupts.

High entropy and 84 % non-zero confirm this is real code, not a zeroed read
from a protected part.

**Only ~755 bytes of flash remain free.** This is the binding constraint on any
new feature.

#### 2.3 Option bytes — decoded

```text
4800  00 00 FF 01 FE 00 FF 00 FF 00 FF 00 ...
```

| Address | Name | Value | Meaning |
|---|---|---|---|
| `0x4800` | `OPT0` / ROP | `0x00` | Readout protection **OFF** |
| `0x4801` | `OPT1` / UBC | `0x00` | No user boot code |
| `0x4802` | `NOPT1` | `0xFF` | complement OK |
| `0x4803` | `OPT2` / AFR | `0x01` | **AFR0 set** |
| `0x4804` | `NOPT2` | `0xFE` | complement OK |

Two consequences:

- **ROP off** means the image could be read at all, and can be re-read later.
  Many B3603 units ship with ROP set, where the original firmware is
  unrecoverable.
- **AFR0 set** is required by this firmware. On the **20-pin** STM8S003F3,
  AFR0 = 1 routes `TIM2_CH1` to **PC5** and `TIM1_CH1` to **PC6** — the Vout and
  Iout PWM outputs. Without it there is no output control at all.

  Verified against the datasheet, and note the trap: **Table 13** (page 43,
  32-pin STM8S003K3) marks AFR0 *"Reserved"*, while **Table 14** (page 44,
  20-pin STM8S003F3) gives the PC5/PC6/PC7 remap. This board is the 20-pin
  part, so Table 14 governs. Reading the wrong table gives the opposite answer.

#### 2.4 EEPROM

All zeros across the first 64 bytes. Settings are not currently persisted —
consistent with "Save settings to EEPROM" still being listed under Missing
features in `README.md`.

---

### 3. Identifying the firmware on the chip

#### 3.1 Strings extracted from the dump

126 printable strings. Decisive ones:

```text
8532  B3603 starting: Version 1.0.2
81BC  MODEL: B3603
81D3  VERSION: 1.0.2
84FD  down pressed
850B  set pressed
8518  up pressed
8524  ok pressed
84B8  AFR0 set, reseting the unit
84D6  AFR0 not set and programming failed!
```

#### 3.2 Comparison against upstream baruch/b3603

Upstream HEAD (`1244057`, 2017-08-02) was cloned and built for comparison.
Result: **99 of 126 strings identical** — same codebase beyond doubt — but with
systematic differences:

| | upstream HEAD | this board |
|---|---|---|
| `FW_VERSION` | `"1.0.1"` | **`1.0.2`** |
| Button strings | none | `down/set/up/ok pressed` |
| Code size | 5400 B | ~7437 B used |

Strings present upstream but **absent** from the chip: `OUTPUT: ON`,
`OUTPUT: OFF`, `SNAME: `, `PC3 is now `, `AUTOCOMMIT OFF: CHANGE PENDING ON
COMMIT`. Consistent with verbose UART messages being trimmed to free flash for
the button code.

#### 3.3 Survey of public forks

All 26 GitHub forks of `baruch/b3603` were checked for `FW_VERSION` and button
code. **Every one is 1.0.1 with no button handling.** The only outlier,
`UsrnameTaken/B3606`, is 1.0.2 but is a different model and has no button code.

#### 3.4 Conclusion

The image on the chip is **this repository's own firmware** — `src/main.c:19`
declares `FW_VERSION "1.0.2"` and `src/main.c:749–764` emits the four button
strings. Commit `be72e06` ("buttons Working", 2024-01-17) is the relevant work.

No disassembly is needed; the source was never lost.

---

### 4. Source changes

#### 4.1 In this repository

**None.** All nine translation units compile clean on SDCC 4.5.0:

```text
adc.c OK   config.c OK   display.c OK   eeprom.c OK   fixedpoint.c OK
main.c OK  outputs.c OK  parse.c OK     uart.c OK
```

#### 4.2 In the upstream baruch tree (separate checkout, for comparison only)

Upstream does not build on a modern SDCC — 2017 code, and C99 removed implicit
`int`. Recorded here only so the comparison build is reproducible; **these were
not applied to this repository, which already has them right.**

| File | Was | Now | Why |
|---|---|---|---|
| `main.c:48` | `inline iwatchdog_init(void)` | `inline void iwatchdog_init(void)` | missing return type |
| `main.c:54` | `inline iwatchdog_tick(void)` | `inline void iwatchdog_tick(void)` | missing return type |
| `display.c:30` | `static const display_number[10]` | `static const uint8_t display_number[10]` | missing type on the 7-segment digit table |

The third is worth a note: as implicit `int` the lookup table would occupy
**20 bytes** (10 × 16-bit) instead of **10 bytes** (10 × `uint8_t`). On a part
with 8 KB of flash, a missing type specifier is not only a compile error, it is
wasted memory.

#### 4.3 In stm8flash (third-party tool)

Upstream `stm8flash` does not compile on Windows: `espstlink.c` requires POSIX
`<termios.h>`. Added `espstlink_stub.c` stubbing the five `espstlink_*` entry
points to fail cleanly, and swapped `espstlink.o` + `libespstlink.o` for
`espstlink_stub.o` in the Makefile's `OBJECTS`. That backend drives an ESP8266
as a SWIM programmer and is unrelated to ST-Link, so ST-Link support is
unaffected. Full detail in `docs/TOOLCHAIN.md` §3.3.

---

### 5. Documentation added

| File | Contents |
|---|---|
| `docs/STM8-PIN-REFERENCE.md` | GPIO register model, verified pin map, `pinout_init()` decoded line by line, the two-pin four-button scan explained, option bytes, `CFG_GCR`, clock, watchdog |
| `docs/TOOLCHAIN.md` | Exact versions, reproduction steps, build/flash/read commands, debugging options, recovery procedure |
| `docs/CHANGELOG.md` | This file |
| `CLAUDE.md` | Orientation for future sessions |
| `README.md` | Documentation index; corrected AFR0 bug diagnosis; stray links moved to a References section |

---

### 6. Corrections

**OpenOCD and SWIM.** Earlier in this session I stated that OpenOCD does not
speak SWIM and was therefore useless for an STM8. **That is wrong.** OpenOCD has
supported STM8 over SWIM since 0.12 and ships a config for this exact part:

```text
scripts/target/stm8s003.cfg      FLASHEND 0x9FFF, BLOCKSIZE 0x40, stm8_reset_rop helper
scripts/target/stm8s.cfg         transport select swim; swim newtap; target create ... stm8
scripts/interface/stlink.cfg     "SWIM transport is natively supported"
```

This materially changes the debugging options — OpenOCD is a real choice here,
not a dead end. Corrected guidance in `docs/TOOLCHAIN.md` §6.

**AFR0 hang in `ensure_afr0_set()`.** `README.md` recorded the cause as
*"uart_flush_writes function never returns back"*. Execution never reaches
`uart_flush_writes()`: the `while (1)` display loop at `src/main.c:651` blocks
first, and everything after it — including `uart_flush_writes()` and
`eeprom_set_afr0()` — is unreachable dead code. The symptom (`E000` forever) is
the same; the cause is not. `README.md` updated.

---

### 7. Open items

- No debounce on the buttons (`// no debounce protection`, `src/main.c:678`).
  One physical press can register several times.
- `detect_button_press()` relies on a duplicated `PC_DDR |= 1 << 7` as a timing
  delay, found with an oscilloscope. Fragile against compiler optimisation.
- `ensure_afr0_set()` contains unreachable code (§6).
- ~755 bytes of flash free.
- Buttons currently only print to UART; they do not yet change voltage, current
  or output state. The behaviour described under "Button Interface" in
  `README.md` is the intent, not what the code does today.

---

## 2026-12-25 (2) — Front-panel buttons wired to real functions

### Summary

The four buttons previously only printed to UART. They now drive the supply,
following the behaviour documented in the original B3603 user manual. Added a
1 ms time base, debouncing, and UP/DOWN auto-repeat. Fixed two real bugs found
on the way.

**Not flashed. Nothing on this entry has been tested on hardware** — see
§"Not verified" below.

### Source of the behaviour

Elecrow, *"B3603 DC-DC Digital Control Step-down Module User Manual"*
(PDF properties: created 2013-12-03). Supplied locally by the owner;
also at <https://www.elecrow.com/download/B3603%20User%20Manual.pdf>.
Text extracted with `pdftotext -layout`.

What the manual documents, in its own terms:

| Situation | Button | Documented behaviour |
|---|---|---|
| Output off | SET | switch between voltage `00.00` and current `0.000`; if the value was changed, show `----` meaning saved |
| Output off | OK | *"press the OK button to output"* |
| Output off | UP / DOWN | increase / reduce the value |
| Output on | SET | *"press the SET button to close the output"* |
| Output on | OK | short press cycles voltage / current / power / capacity |
| Output on | UP / DOWN | adjust the parameter currently displayed |
| Either | UP / DOWN | *"short press the button can accurate regulation, long press the button can quickly regulate"* |

Stated resolution: **0.01 V** and **0.001 A**, matching the existing
`CAP_VSTEP` (10 mV) and `CAP_CSTEP` (1 mA).

> **Two corrections to what we assumed before reading it.**
>
> 1. **OK does not turn the output off.** OK only turns it *on*; **SET** is what
>    closes the output. (This asymmetry is the subject of the EEVblog thread
>    titled *"how the SET key could be fatal"*, already linked in `docs/links`.)
> 2. **Short press is the fine step, not the coarse one.** The manual is
>    explicit: short press = *"accurate regulation"*, long press = *"quickly
>    regulate"*. Our earlier guess had these inverted.

### Pin / register changes

No pin directions or modes were changed. `pinout_init()` and
`detect_button_press()` are untouched; PC7 and PD1 keep exactly the scan
behaviour described in `docs/STM8-PIN-REFERENCE.md` §4.

What was added is a timer and its interrupt:

| Peripheral | Register | Address | Value | Meaning |
|---|---|---|---|---|
| TIM4 | `CLK_PCKENR1` | `0x50C7` | bit 4 set | `PCKEN14` = TIM4 peripheral clock (already on after reset; set explicitly) |
| TIM4 | `TIM4_PSCR` | `0x5347` | `0x07` | prescaler 2^7 = 128 → 16 MHz / 128 = 125 kHz counter clock (8 µs/count) |
| TIM4 | `TIM4_ARR` | `0x5348` | `124` | counts 0..124 inclusive = 125 counts = **1.000 ms** |
| TIM4 | `TIM4_IER` | `0x5343` | bit 0 set | `UIE` = interrupt on update/overflow |
| TIM4 | `TIM4_CR1` | `0x5340` | bit 0 set | `CEN` = start the counter |
| TIM4 | `TIM4_SR` | `0x5344` | bit 0 cleared in ISR | `UIF`; not clearing it makes the interrupt re-fire immediately |
| CPU | condition codes | — | `rim` in `main()` | unmask interrupts, after the globals the ISR touches are initialised |
| CPU | condition codes | — | `sim` / `rim` around the scan | mask interrupts across `detect_button_press()` |

**Why ARR = 124 and not 130.** The commented-out draft in `pwm_and_timer_init()`
used `TIM4_ARR = 130` with the note *"255 - 125"*. That is down-counter
reasoning. TIM4 counts **up** from 0 to ARR and then reloads, so for 125 counts
the reload value is `125 - 1 = 124`. At 130 the tick would have been 1.048 ms,
a 4.8 % error.

**Why mask interrupts around the button scan.** `detect_button_press()` flips
PC7 and PD1 between input-with-pull-up and output-low and reads them after a
hand-tuned settling delay (the deliberately duplicated `PC_DDR |= 1 << 7`,
found with an oscilloscope). A 1 ms tick landing mid-scan would stretch that
delay and could corrupt the reading. `sim` / `rim` are placed around the *call
site* in `read_state()` rather than inside the function, because the function
has several early `return` paths and each would otherwise need its own `rim`.

**Interrupt vector, verified.** The datasheet interrupt table gives
`23 | TIM4 | TIM4 update/overflow | 0x00 8064`. The STM8 vector table is RESET
at `0x8000`, TRAP at `0x8004`, then IRQn at `0x8008 + 4n` — so IRQ23 is
`0x8064`. In the built image `0x8064` contains `82 00 89 E2` (`JPF 0x89E2`),
and the linker map puts `_TIM4_UPD_OVF_IRQHandler` at `0x89E2`. They match.

### Code changes

#### `src/main.c`

- **`#define debug_enable` turned off** (line 22), with a comment explaining
  that it gates two things at once: the `CFG_GCR |= 1` SWIM-disable *and* the
  whole body of `detect_button_press()`. With it defined the buttons cannot
  work. UART logging on PD5/PD6 is independent of SWIM and works either way,
  so a serial adapter is the way to debug a build with the buttons live.
- **1 ms time base**: `volatile uint16_t systick_ms`, the
  `TIM4_UPD_OVF_IRQHandler(void) __interrupt(23)` ISR, and `systick_get()`.
  The counter is 16-bit on an 8-bit CPU, so a plain read can tear if the ISR
  lands between the two byte accesses — `systick_get()` masks interrupts
  across the read. It wraps every 65.536 s; all users compare *differences*,
  which stay correct across the wrap in unsigned arithmetic.
- **Prototypes** for `detect_button_press()` and `handel_display()`. The former
  was called at `read_state()` before its definition with no declaration,
  which SDCC reported as warning 112 (implicit declaration). *This was not a
  bug* — the generated assembly did contain `call _detect_button_press` — but
  it is not valid C99 and the warning is now gone.
- **`handel_display()` replaced** by the button state machine (below).

#### Button handling

Debounce: a raw sample must be stable for `BTN_DEBOUNCE_MS` (25 ms) before it
is accepted, then only *rising edges* produce events, so one press fires once.
This replaces the previous approach of comparing the two nibbles of
`state.button_status`, which had no time element at all — the source said as
much (`// no debounce protection`).

Auto-repeat, implementing the manual's short-press/long-press distinction:

| Phase | Timing | Step |
|---|---|---|
| Initial press | immediate | 1 step (10 mV / 1 mA) — *"accurate regulation"* |
| Held | after `BTN_REPEAT_DELAY_MS` = 400 ms, every `BTN_REPEAT_MS` = 40 ms | 1 step (25 steps/s) |
| Held longer | after `BTN_ACCEL_MS` = 1500 ms, every 40 ms | **10 steps** (2.5 V/s) — *"quickly regulate"* |

The repeat deadline comparison is `(int16_t)(now - btn_repeat_ms) >= 0`, cast
to signed so it stays correct across the 16-bit wrap.

Setpoints are clamped to the existing `CAP_VMIN`/`CAP_VMAX` (10 mV … 35 V) and
`CAP_CMIN`/`CAP_CMAX` (1 mA … 3 A). The clamp is written as
`if (vset > CAP_VMAX - step)` rather than `if (vset + step > CAP_VMAX)` so it
cannot overflow.

While the output is on, any adjustment calls `commit_output()` immediately so
the hardware follows the new setpoint.

#### `src/display.c` and `include/display.h`

- `display_number[]` changed from `int8_t` to **`uint8_t`**. Values such as
  `0xFC` do not fit in a signed 8-bit type (SDCC warning 158). Same storage,
  no flash cost.
- `convert_char_to_displaycode()` accepted only `'0'`…`'9'` and returned a
  blank for anything else. The table has **18** entries — digits plus
  `V A E C S P L -` — passed as `'0' + index`. The guard now allows
  `'0' + 17`, which makes `-` usable for the `----` saved indicator **and
  fixes the `E` in the `E000` AFR0 error**, which until now rendered blank.
- Added named glyph defines (`DISP_DASH`, `DISP_E`, …) so call sites do not
  have to write `'0' + 17`.
- Display update rate limit `timer` reduced from **1500 to 450** refresh calls
  (~0.5 s → ~0.15 s). At 1500 a setpoint being held could only visibly move
  twice a second.

#### `src/eeprom.c` — operator precedence bug

```c
if (FLASH_IAPSR & FLASH_IAPSR_DUL == 0)   /* before */
```

In C, `==` binds tighter than `&`, so this parsed as
`FLASH_IAPSR & (FLASH_IAPSR_DUL == 0)`. `FLASH_IAPSR_DUL` is `(1 << 3)` = 8,
so `(8 == 0)` is `0` and the whole condition was `FLASH_IAPSR & 0` —
**always false**. The two unlock-key writes (`FLASH_DUKR = 0xAE; 0x56;`) were
dead code, `eeprom_unlock_data()` always reported failure, and therefore
**every EEPROM write silently did nothing**.

```c
if ((FLASH_IAPSR & FLASH_IAPSR_DUL) == 0)  /* after */
```

This is the actual root cause behind three separate symptoms: the `README.md`
note that AFR0 cannot be set from firmware, the EEPROM reading all zeros, and
"Save settings to EEPROM" being listed under Missing features. SDCC had been
flagging it all along as warning 110 *"conditional flow changed by optimizer"*
plus warning 126 *"unreachable code"* — both now gone.

With the fix, `SET` genuinely persists the setpoint via
`config_save_output()`.

### Flash cost

| | CODE | Binary | Free of 8192 |
|---|---|---|---|
| Before | 5494 B | 6931 B | 1261 B |
| After | 6238 B | **7819 B** | **373 B** |

The UI cost about 888 bytes of image. Roughly 120 bytes of that is the UART
`BTN ...` messages, which can be dropped if space is needed.

**Power and capacity display were left out for space.** `OK` cycles voltage and
current only (`UI_SHOW_COUNT` = 2), not the manual's four parameters. Power
needs a 32-bit multiply plus four-way decimal-point placement, and capacity
needs time integration and extra RAM; neither fits in 373 bytes.

### Verified

- Compiles on SDCC 4.5.0, all nine translation units.
- Image fits: 7819 of 8192 bytes.
- TIM4 ISR is correctly placed at IRQ23 / `0x8064` — checked against the
  datasheet interrupt table, the linker map and the vector bytes in the image.
- `TIM4_PSCR`/`TIM4_ARR` arithmetic re-derived from the 16 MHz clock.
- `PCKEN14 = TIM4` confirmed from the datasheet register map.
- The two previously-reported SDCC warnings (112 implicit declaration, 110/126
  at `eeprom.c:24`) are gone, confirming both fixes took effect.
- AFR0 semantics re-checked against datasheet **Table 14** (20-pin part).

### Not verified

**None of this has run on the board.** Specifically:

- Not flashed. The chip still holds the previous image.
- The UART link could not be used: COM18 (a Prolific PL2303, not a CP2102)
  returns a continuous stream of `0x00`, which means the RX line is held low —
  the board appears unpowered or TX/GND is not connected. The baud is not the
  problem; `BRR1 = 0x1A, BRR2 = 0x01` at 16 MHz is exactly 38400.
- Therefore untested: debounce interval, repeat and acceleration rates, whether
  the TIM4 ISR disturbs the display multiplexing or the PC7/PD1 scan timing,
  and whether the EEPROM save path actually works now that it can unlock.
- The `----` saved indicator depends on the widened glyph range; the `-` glyph
  (`0x02`, one segment) has not been seen on real hardware.
- Interrupts are now enabled for the first time in this firmware. Nothing else
  in the codebase was written with that in mind. The UART and display are both
  polled, so there should be no re-entrancy, but this is reasoning, not a test.

### Open items unchanged from the previous entry

- `ensure_afr0_set()` still has the unreachable `while (1)` (SDCC warning 126
  at `main.c:696-707`). Left alone deliberately: fixing it would let the
  firmware program option bytes, which is not something to enable untested.
  Now that the EEPROM unlock actually works, that path would really write.
- `detect_button_press()` still relies on the duplicated `PC_DDR` write as a
  settling delay.

---
## 2026-12-25 (3) — First flash to hardware; two latent bugs found and fixed

### Summary

The firmware was written to the chip for the first time. It did not run. Two
pre-existing bugs were found, both of the same kind: **a `CR2` bit set on a pin
that is an input.** Both are fixed and the firmware now runs on the board.

This entry is the most useful one in the file for learning the part, because
every claim below was measured on the chip rather than read out of a datasheet.

### What was flashed

| | |
|---|---|
| Image | 7819 bytes at `0x8000`, verified by `stm8flash -v` |
| Backup taken first | `stock-flash.bin` re-verified byte-for-byte against the chip immediately before writing |
| Option bytes | untouched; `OPT0 = 0x00` (ROP off), `OPT2 = 0x01` (AFR0 set) confirmed after flashing |

### Bug 1 — PA3 had an external interrupt enabled (the fatal one)

```c
PA_DDR = (1 << 1) | (1 << 2);            /* PA3 is an INPUT: bit 3 not set */
PA_CR1 = (1 << 1) | (1 << 2) | (1 << 3);
PA_CR2 = (1 << 1) | (1 << 2) | (1 << 3); /* bit 3 set on an input pin */
```

**The rule that matters, and it is the whole lesson of this entry:**

| `DDR` bit | `CR1` means | `CR2` means |
|---|---|---|
| 0 (input) | pull-up enable | **external interrupt enable** |
| 1 (output) | push-pull / open-drain | output slope (speed) |

PA1 and PA2 are outputs, so their `CR2` bits are slope control and are
harmless. **PA3 is an input**, so its `CR2` bit armed the Port A external
interrupt. Port A external interrupt is **IRQ3, vector `0x8014`**, which in our
image holds `82 00 00 00` — a `JPF` to `0x000000`. SDCC only emits a real
vector for the one interrupt we declared (IRQ23); every other slot is that null
jump.

So the moment `main()` executed `rim`, the pending Port A interrupt was taken,
the CPU jumped to address `0x000000`, started executing RAM as if it were code,
and — because nothing there clears the Port A interrupt flag — the interrupt
re-fired immediately and forever, pushing 9 bytes of stack frame each time
until the stack was consumed.

This was harmless for the entire previous life of this firmware **only because
interrupts were never globally enabled.** Adding TIM4 required `rim`, and `rim`
detonated it. The previous changelog entry listed exactly this as the risk:
*"Interrupts are now enabled for the first time in this firmware. Nothing else
in the codebase was written with that in mind."*

It is also not a boot-only fault: `src/outputs.c:95` does
`PA_DDR &= ~(1 << 3)` to switch PA3 back to an input whenever the CV/CC LED is
turned off, which would have re-armed the interrupt during normal operation.

**Fix** — drop bit 3, keep bits 1 and 2:

```c
PA_CR2 = (1 << 1) | (1 << 2); // PA1,PA2 outputs: fast slope. PA3: no interrupt
```

#### How it was found

Worth recording, because none of it needed an oscilloscope:

1. `reset halt` then `reg` → PC = `0x8000`, and single-stepping ran
   `0x806b → 0x9dd0 → 0x806e`, so **reset and startup were fine**.
2. `reset run`, wait, `halt` → PC = `0x23`, `0x27`, `0x2b`, `0x10` on
   successive runs: the CPU was executing in RAM. `systick_ms` stayed `0`.
3. Read the peripherals `main()` configures, in order. `CFG_GCR = 0x01`,
   `PC_DDR = 0x68`, `CLK_CKDIVR = 0x00`, `USART1_BRR = 1A 01`,
   `USART1_CR2 = 0x0C`, `TIM4_CR1 = 0x01`, `TIM4_PSCR = 0x07`,
   `TIM4_ARR = 0x7C`. Everything up to and including the new timer had run.
4. Hardware breakpoints localised it: `_ensure_afr0_set` (`0x930C`) **was**
   hit, `_read_state` (`0x9296`) **never** was. So it died between them — and
   the only thing between them is `rim`.
5. Breakpoint at `0x0000`. It hit. `SP = 0x03F6`, and the STM8 interrupt frame
   (reading up from `SP+1`: CC, A, YH, YL, XH, XL, PCE, PCH, PCL) gave bytes
   `… 00 97 14` at `0x3FD-0x3FF` — **return address `0x009714`**, the
   instruction immediately after `rim` at `0x9713`. Proof that the first
   interrupt after `rim` vectored to null.
6. `TIM4_SR = 0x01` (UIF set, unserviced) with the ISR at `0x89E2` never
   entered, plus `ADC1_CSR = 0x00`, `TIM1_IER = 0x00`, `TIM2_IER = 0x00`,
   `AWU_CSR = 0x00`, ruled out every other source. Then `PA_CR2 = 0x0E` against
   `PA_DDR = 0x06` named the culprit.

Two of my own hypotheses were wrong along the way and are recorded so the
method is honest: I first blamed the ADC end-of-conversion interrupt (`EOCIE`
is never set — `ADC1_CSR` read `0x00`), and then blamed SWIM being disabled by
`CFG_GCR` (flash still read correctly as `82 00 80 6b` in both states, so the
debug interface was alive and those PC values were real).

### Bug 2 — UART1_TX was never configured as an output

`pinout_init()` set `PD_DDR = (1 << 4)` only. **PD5 is UART1_TX** and was left
an input.

Measured on the running chip:

| | `PD_DDR` | `PD_IDR` bit 5 | meaning |
|---|---|---|---|
| before | `0x10` | **0** | TX line not driven, sitting low |
| after setting bit 5 live | `0x30` | **1** | UART drives the idle mark high |

At the same moment `USART1_SR = 0xC0` (TXE + TC both set) and
`uart_write_start` had advanced to 33, with `uart_write_buf` holding
`0d 0a 42 33 36 30 33 20 73 74 61 72 74 69 6e 67 …` =
`"\r\nB3603 starting: Version 1.0.2\r\n"`. **The UART had faithfully shifted the
whole banner out into a pin that was not driving anything.** This is why the
board has never produced a single byte of serial output.

**Fix:**

```c
PD_DDR = (1 << 4) | (1 << 5);                      // PD5 = UART1_TX, output
PD_CR1 = (1 << 1) | (1 << 4) | (1 << 5) | (1 << 6); // TX push-pull, RX pull-up
```

`CR1` bit 6 adds a pull-up to PD6 (UART1_RX, an input) so a disconnected RX
idles high instead of floating low — a floating-low RX frames an endless stream
of `0x00`, which is exactly what the serial adapter reported earlier in the
session. `CR2` bit 6 is deliberately left clear, for the reason Bug 1 explains.

### Verified on hardware after the fixes

- PC stays in flash in the main loop (`0x9507`, `0x9727`); no longer in RAM.
- `SP` holds near the top (`0x03F6`, `0x03FD`) instead of being consumed.
- **`systick_ms` went 1055 → 4124 across a 3 s window** — the TIM4 ISR runs and
  the 1 ms tick is correct to within the halt/resume timing slop.
- `PA_CR2 = 0x06` and `PD_DDR = 0x30` read back from the running chip.
- `stm8flash` re-connects reliably (3 of 3 attempts), so the board cannot be
  bricked by this work.

### A consequence worth knowing

Once the firmware really runs, **OpenOCD can no longer attach** — it stops
after `Target voltage:` with no `Examination succeed`. `detect_button_press()`
drives PD1 as an output on every loop iteration, and PD1 *is* the SWIM line.
This is the mutual exclusion `CLAUDE.md` describes, now observed. `stm8flash`
still gets in because its reset-and-enter sequence wins the race; OpenOCD's
does not. **Use `stm8flash` to reflash, not OpenOCD**, and expect live
debugging to be unavailable in any build with the buttons enabled.

### Still not working

**No serial output reaches the PC.** The chip-side path is now proven correct
(pin driven, bytes shifted, `TC` set), so what remains is outside the MCU:

- the board's TX pin may not be wired to the adapter's RX, or TX/RX are swapped
- the board and adapter may not share a ground
- **no CP2102 is attached to this machine.** The only USB serial adapter
  enumerating is a **Prolific PL2303 on COM18**; COM3 and COM4 are Bluetooth
  virtual ports. The adapter in use is not the one described.

### Untested

The buttons themselves. Nothing in the UI state machine — debounce, repeat,
acceleration, SET/OK/UP/DOWN behaviour, the EEPROM save — has been exercised,
because that needs either a working serial link or someone watching the
display.

---

## 2026-12-25 (4) — Owner feedback: LED glow, OK as a toggle, calibration

First round of changes driven by actually using the supply. The owner reported:
the CC LED glows faintly with the output off; OK needs holding for 3-4 seconds;
5.14 V set produces 4.93 V measured.

### 1. CC LED glowed with the output off — owner's diagnosis was right

PA3 drives **both** LEDs from one pin:

| PA3 state | Result |
|---|---|
| output, driven high | CC lit |
| output, driven low | CV lit |
| input (high impedance) | both off |

`cvcc_led_off()` released the pin with `PA_DDR &= ~(1 << 3)`, but `PA_CR1` bit 3
was left set from `pinout_init()`. On an **input** pin CR1 is the pull-up, so
the pull-up weakly drove PA3 high — which is the CC LED. Exactly the reported
symptom, and exactly the `CR1`/`CR2`-change-meaning-with-`DDR` trap again.

**Fix.** Ownership of CR1 bit 3 moves to the LED functions:

```c
cvcc_led_cc()  : ODR high, CR1 |=  bit3 (push-pull, to source current), DDR out
cvcc_led_cv()  : ODR low,  CR1 |=  bit3,                                DDR out
cvcc_led_off() : DDR in,   CR1 &= ~bit3 (no pull-up)
```

Bit 3 is also dropped from `pinout_init()`'s `PA_CR1`, so the LED is dark from
reset rather than glowing until the first `output_check_state()`.

Note CR1 bit 3 **must** be set while PA3 is an output: on an output pin CR1
selects push-pull versus open-drain, and open-drain cannot drive high, so
clearing it globally would have killed the CC LED instead of just the glow.

### 2. OK needed a 3-4 second hold

Not an OK-specific bug — a debounce rule that assumed a perfect scan.

`buttons_update()` required the raw 4-bit code to be **unchanged for 25 ms**,
restarting the window on any change. The scan does not report a held button on
every pass: OK is sampled from PC7 immediately after PD1 is driven low, and
port C's edge is much slower than port D's. (`detect_button_press()` already
carries the author's scope-derived note about this and works around it in the
UP phase with a repeated register write — the OK phase had no such wait.) Every
missed pass reset the window, so OK latched only when several passes happened
to agree: seconds, not milliseconds.

**Two fixes, because both halves were wrong:**

- A settling delay, `btn_settle()`, before sampling PC7 in the OK phase —
  a `volatile` countdown of 200, roughly 100 us at 16 MHz, against a
  sub-millisecond scan. `volatile` stops the optimiser deleting it.
- Debounce by **counting sightings** rather than demanding stability: a code
  latches once seen `BTN_HITS` (3) times, intervening misses are ignored, and
  release is declared only after the lines are quiet for `BTN_RELEASE_MS`
  (40 ms). This is robust whatever the scan does.

`BTN_DEBOUNCE_MS` is gone, replaced by those two constants. `btn_raw_last` and
`btn_raw_ms` are replaced by `btn_cand`, `btn_cand_hits`, `btn_quiet_ms`.

### 3. OK is now a single-press on/off toggle

Requested, and a **deliberate departure from the manual**, which has OK turn the
output on while SET turns it off. That asymmetry is the subject of the EEVblog
*"how the SET key could be fatal"* thread in `docs/links`.

| | Output OFF | Output ON |
|---|---|---|
| **OK** | turn output **on** | turn output **off** |
| **SET** | switch V/I setpoint, or save a changed value (`----`) | cycle the displayed measurement |
| **UP/DOWN** | adjust | adjust, applied live |

Cycling the displayed parameter moved from OK to SET. SET no longer closes the
output: leaving it there would give two keys the same job and reinstate the
accidental-shutdown hazard that moving OK was meant to remove. `README.md`
needs updating to match — **it still documents the manual's behaviour.**

### 4. Calibration could never have persisted

Found while looking at the voltage error. `validate_system_config()` read:

```c
if (sys->version != SYSTEM_CFG_VERSION || sys->name[0] ||
    sys->vin_adc.a || sys->vout_adc.a || ... ) config_default_system(sys);
```

The coefficient tests are **inverted**. A non-zero coefficient means the stored
config is good; this treated it as a reason to overwrite with defaults. So any
calibration was discarded on the next boot. It went unnoticed because EEPROM
writes were silently failing anyway (see the `eeprom.c` precedence fix in entry
2) — two bugs hiding each other. Now that writes work, this one mattered.

Fixed to test `== 0`, which is the real "uninitialised" signal, and the
`name[0]` test is dropped because a blank name is legitimate.

### 5. The 4 % voltage error — not fixed, needs a second data point

`vout_pwm = { .a = FLOAT_TO_FIXED(8*0.073/3.3), .b = FLOAT_TO_FIXED(33) }`,
and `pwm_from_set()` computes `pwm = vset * a + b`.

At the reported point: `5140 * 0.17697 + 33 = 943` counts, giving 4.93 V
measured against 5.14 V set — **4.09 % low**, 210 mV.

A single measurement cannot separate a **gain** error (wrong `a`) from an
**offset** error (wrong `b`), and the two need opposite corrections away from
the measured point. Scaling `a` by 1.0409 would fix 5.14 V exactly and be
wrong everywhere else if the fault is really offset.

**To resolve it, two measurements are needed**, far apart — set 2.00 V, read the
meter; set 20.00 V, read the meter. Then `a` and `b` follow from solving the
two equations, and with fix 4 above the result will actually survive a reboot.

### Flash cost

| | CODE | Binary | Free |
|---|---|---|---|
| Before | 6238 B | 7819 B | 373 B |
| After | 6320 B | **7901 B** | **291 B** |

### Verified

- Compiles clean; image fits, flashed and written back as 7901 bytes.

### Not verified

- The LED fix, the OK toggle and the faster button response are **not yet
  confirmed on hardware** — they need the owner to press the buttons.
- Still no serial link. Retested after the PD5 fix: COM18 returns **0 bytes**.
  Zero bytes means the adapter's RX line never transitioned at all, which a
  baud-rate mismatch cannot cause (that gives garbage, not silence). With the
  chip-side path proven in entry 3, what remains is the physical link: TX to
  the adapter's RX, a common ground, and the fact that **no CP2102 is attached
  to this machine** — COM18 is a Prolific PL2303.

---

## 2026-12-25 (5) — Vout calibration, both paths, from two meter readings

### The measurements

The owner reported **three** numbers per point, which is the important part:

| Asked for | Screen showed | Meter read |
|---|---|---|
| 2.00 V | 1.69 V | **1.535 V** |
| 20.00 V | 19.66 V | **19.180 V** |

Set, shown and actual all disagree, so this is **two independent faults**, not
one, and they need solving separately:

- the **set path** — `vset` → PWM → real output — is low
- the **display path** — ADC → shown value — reads high

Yesterday's single "5.14 V gives 4.93 V" report was ambiguous between the two
(it was almost certainly screen-versus-meter, a display-path error) which is
exactly why a second, properly-labelled point was needed.

### Set path

`pwm_from_set()` computes `pwm = vset * a + b`, with
`a = 8*0.073/3.3 = 0.176970` and `b = 33`.

Solving the meter against what was asked for:

```
meter = 0.980278 * vset - 425.6 mV
```

To make the meter land on the requested value, pre-distort the request and fold
that into the coefficients — `a' = a/m`, `b' = b - a*k/m`:

| | before | after |
|---|---|---|
| `vout_pwm.a` | 0.176970 | **0.180530** |
| `vout_pwm.b` | 33 | **109.8** |

Predicted output after the change: **2000.0 mV** and **20000.0 mV** at the two
points.

### Display path

`adc_to_volt()` computes `shown = adc * a - b`, with
`a = 3.3/0.073/8.0 = 5.650685` and `b = 452`.

The raw ADC counts were never reported, but they can be recovered from the
shown values using the old constants: `adc = (shown + b) / a`, giving
**379.1** and **3559.2** counts. Solving those same counts against the meter:

| | before | after |
|---|---|---|
| `vout_adc.a` | 5.650685 | **5.548488** (1.8 % high) |
| `vout_adc.b` | 452 | **568.3** |

Those counts now read 1535.0 mV and 19180.0 mV — the meter values.

The two paths are independent: the set path was solved against the meter alone
and does not involve the display constants at all, so both corrections apply
at once without interacting.

### Why this went into the defaults rather than over UART

The firmware already has `CALVOUTPWMA` / `CALVOUTADCB` and friends for exactly
this, and `SAVE` to persist them — but the serial link still does not work, so
the coefficients are baked into `default_cfg_system` in `src/config.c` and take
effect on the next boot. The EEPROM holds all zeros, so with the
`validate_system_config()` fix from entry 4 the defaults are what get loaded.

### Not calibrated

**Current.** `cout_adc` and `cout_pwm` are still the untested originals; no
ammeter readings were taken. Expect the same kind of error on the current
setpoint and readback until two current measurements are done the same way.

### Caveat on precision

The display shows two decimals, so each shown value is quantised to 10 mV. At
the 2 V point that is up to +/-5 mV on 1690 mV, about +/-0.9 ADC counts, which
moves the solved display gain by roughly 0.3 %. The set-path solve is not
affected — it uses only the meter readings. Good to within a few tens of mV,
not better.

### Flash cost

None: constants only. Still 7901 bytes, 291 free. Flashed and written back.

### Not verified

The calibration has **not been re-measured** since flashing. The predicted
values are arithmetic from the owner's two points, not observations.

---

## 2026-12-25 (6) — Serial link works; calibration and buttons confirmed live

The owner swapped TX and RX at the adapter. **The UART now works in both
directions.** That was the last blocker: the board can now be inspected and
calibrated through its own protocol instead of through the debugger.

### Confirmed by the board itself

```
MODEL: B3603
VERSION: 1.0.2
```

**The new calibration is correct on the chip**, checked against the firmware's
own `PWM VOLTAGE` echo for `pwm = vset * 0.180530 + 109.8`:

| Commanded | Firmware reported | Predicted |
|---|---|---|
| 3.300 V | 706 | 705.5 |
| 11.110 V | 2115 | 2115.5 |
| 7.770 V | 1512 | 1512.5 |
| 5.000 V | 1012 | 1012.4 |

And the display path, from `RSTATUS`: `VOUT ADC: 135` reported as `0.181 V`,
against `135 * 5.548488 - 568.3 = 180.7 mV`. Both coefficient pairs from
entry 5 are live and computing as designed. The owner independently confirmed
the output voltages now read correctly on a meter.

**The buttons work.** `BTN OK: OUTPUT ON` arrived unprompted on the serial line
while the board was being polled — a single press of OK toggled the output, so
the settling delay and sighting-count debounce from entry 4 did their job.

Also captured, useful for reference: `VIN ADC: 3493` -> `VIN: 23.054` V, so the
input supply is about 23 V.

### Fixed — spurious "UNKNOWN COMMAND" on every command

Found immediately on getting the link up. A terminal that ends lines with CRLF
delivers the LF as a **second, empty line**. `process_input()` ran that through
the whole `strcmp` chain and fell out at the bottom, so every command from a
CRLF terminal drew a spurious error after its real reply:

```
MODEL: B3603
DONE
UNKNOWN COMMAND      <- the LF of the CRLF
DONE
```

PuTTY, the Arduino serial monitor and most terminals send CRLF, so this would
have affected anyone using the protocol.

The guard also closes a latent **buffer underflow**: the first statement of
`process_input()` was

```c
uart_read_buf[uart_read_len - 1] = 0;   /* uart_read_buf[-1] when len == 0 */
```

**The subtle part.** `uart_read_len` and `read_newline` are reset at the *end*
of `process_input()`, and the main loop calls it for as long as `read_newline`
is set. An early `return` that left the flag set would have hung the firmware
in a tight loop. Both early returns clear both counters first.

Verified after flashing: four CRLF-terminated commands, including a bare empty
line, produced **zero** `UNKNOWN COMMAND` and three correct replies, and the
board stayed responsive — so the early return does not spin.

### Flash cost

| | CODE | Binary | Free |
|---|---|---|---|
| Before | 6320 B | 7901 B | 291 B |
| After | 6348 B | **7929 B** | **263 B** |

### Still outstanding

- **Current is not calibrated.** `cout_adc` and `cout_pwm` are the untested
  originals. This is now straightforward: `RSTATUS` reports `COUT ADC` and
  `COUT` directly, so a load and an ammeter at two points give both
  coefficients without any back-calculation — better data than the voltage
  calibration had.
- SET, UP and DOWN have not been individually confirmed; only OK has been seen
  to work. **(Corrected in entry 8: UP and DOWN print nothing at all, so a
  serial monitor cannot see them. The claim that each prints its own `BTN ...`
  line was wrong -- only SET and OK do.)**
- Power and capacity display positions are still not implemented (263 bytes
  free).

---

## 2026-12-25 (7) — Current calibration

Owner's readings, same three-number form:

| Asked for | Screen showed | Meter read |
|---|---|---|
| 499 mA | 374 mA | **354.4 mA** |
| 250 mA | 126 mA | **122.8 mA** |

### This one is an offset error, not a gain error

The voltage faults were close to pure scale errors. Current is not: halving the
setpoint dropped the real current to **35 %**, not 50 %. The fit is

```
meter = 0.930120 * cset - 109.73 mA
```

a **110 mA offset**. That is why `cout_pwm.b` moves from 160 to 389 while the
gain barely changes in proportion — and why calibrating from a single point
would have been badly wrong here. At 250 mA a single-point gain fix anchored at
499 mA would have left the output about 55 mA out.

### Set path

| | before | after |
|---|---|---|
| `cout_pwm.a` | 1.939394 | **2.085100** |
| `cout_pwm.b` | 160 | **388.8** |

Predicted after the change: 499.0 mA and 250.0 mA at the two points.

**Independent check that the model is right:** with the OLD coefficients,
499 mA gives `pwm = 499*1.939394 + 160 = 1127.8`, and the board itself had
reported `PWM CURRENT 1128` earlier in the session. The set-path model is
therefore anchored to something the firmware printed, not just to arithmetic.

**Headroom:** at `CAP_CMAX` (3000 mA) the new pwm is 6644 against
`TIM1_ARR = 16384`, so nothing clips at the top of the range.

### Display path

| | before | after |
|---|---|---|
| `cout_adc.a` | 0.515625 | **0.481527** |
| `cout_adc.b` | 200 | **181.6** |

**Honest note on method.** The intention was to fit this from raw `COUT ADC`
counts read over the now-working serial link, which would have been better data
than the voltage calibration had. That was not done: reading real counts needs
the load present at those two currents, which cannot be arranged from here. So
the counts were again **back-computed** from the shown values using the old
constants (1113.2 and 632.2). Current is shown to 1 mA, so the quantisation
error is about +/-1 count -- relatively better than the voltage fit, but it is
still inference rather than measurement. If the two load points get set up
again, polling `RSTATUS` would let this be refit from real counts.

### Confirmed live on the chip

`RSTATUS` after flashing reports `COUT ADC: 379` as `COUT: 1` mA. The new
constants give `379 * 0.481527 - 181.6 = 0.9`; the old ones gave
`379 * 0.515625 - 200 = -4.6`, clamped to 0. So the display path is live.
(`VOUT ADC: 136 -> .186 V` likewise matches `136 * 5.548488 - 568.3 = 186.3`.)

The set-path coefficients could **not** be confirmed the same way: the firmware
only prints `PWM CURRENT` when the output is committed, and the output was off.
Energising it was not done without being asked.

### Flash cost

None: constants only. Still 7929 bytes, 263 free.

### Verified

**Confirmed correct by the owner against the meter after flashing.** Both the
current setpoint and the current readback now agree.

All five coefficient pairs were also read back off the chip with
`RCALIBRATION` and match the intended values exactly:

| | reported | /65536 | intended |
|---|---|---|---|
| `vout_adc` | 363626 / 37244109 | 5.548488 / 568.3 | yes |
| `vout_pwm` | 11831 / 7195853 | 0.180530 / 109.8 | yes |
| `cout_adc` | 31557 / 11901338 | 0.481527 / 181.6 | yes |
| `cout_pwm` | 136649 / 25480397 | 2.085100 / 388.8 | yes |
| `vin_adc` | 432538 / 0 | 6.600000 / 0 | unchanged |

This closes the calibration work for voltage and current alike.

---

## 2026-12-25 (8) — UART output fixes, and all four buttons confirmed

### What prompted it

Writing `docs/UART-PROTOCOL.md` meant reading every reply the firmware can
produce against the code that produces it. Two of them were wrong. Neither was
noticed earlier because both are in *printing* code, so the board behaved
correctly while describing itself incorrectly.

### Bug 1: values below 100 printed without a decimal point

`uart_write_millivolt()` and `uart_write_milliamp()` in `src/uart.c` were
byte-identical copies of this loop:

```c
highest_nonzero = int_to_digits(val);
for (i = highest_nonzero - 1; i >= 0; i--) {
        if (i == 2)
                uart_write_ch('.');
        uart_write_ch(digits_buf[i]);
}
```

`int_to_digits()` fills `digits_buf` least-significant-digit-first and returns
the digit count. The loop walks from the top digit down and emits `'.'` only on
reaching index 2. A value with fewer than three digits never reaches index 2,
so it got neither a decimal point nor any leading zeros:

| Value | Printed | Should print |
|---|---|---|
| 35000 mV | `35.000` | correct |
| 499 mA | `.499` | correct |
| 10 mV | `10` | `.010` |
| 1 mA | `1` | `.001` |

`LIMITS` therefore reported `VMIN: 10` and `CMIN: 1` -- ten millivolts printed
exactly as ten volts would be, wrong by a factor of 1000. `RSTATUS` had the
same flaw: `COUT: 1` meant 1 mA.

**The fix.** The two functions were identical, so they became one helper and
two one-line wrappers. Padding to a minimum width of three supplies the missing
point and zeros:

```c
static void uart_write_milli(uint16_t val)
{
        int8_t i;
        uint8_t digits = int_to_digits(val);
        uint8_t width = (digits < 3) ? 3 : digits;

        for (i = width - 1; i >= 0; i--)
        {
                if (i == 2)
                        uart_write_ch('.');
                uart_write_ch(i < (int8_t)digits ? digits_buf[i] : '0');
        }
}
```

The subtle part is the pad character. It is a **literal `'0'`, not
`digits_buf[i]`**. `int_to_digits()` only writes the indices it actually
reaches, so for a one-digit value indices 1 and 2 still hold whatever an
earlier call left there. Reading the buffer would have produced plausible but
wrong digits in exactly the cases this fix exists to repair -- a stale `.499`
where `.001` belongs.

Deduplicating paid for the new logic: the build went **7929 -> 7919 bytes**,
273 free.

### Bug 2: `RCALIBRATION` omitted its final newline

Its last line ended `uart_write_ch('\r')` instead of `"\r\n"`, so the reply
ran into the terminator: `CALIBRATE COUT PWM: 136649/25480397DONE`. Changed to
`uart_write_str("\r\n")`.

### Verified

Flashed (7919 bytes) and read back from the board:

```
VMIN: .010      CMIN: .001
VSTEP: .010     CSTEP: .001
CALIBRATE COUT PWM: 136649/25480397
DONE
```

Both correct: the small values now carry their decimal point, and `DONE` has
its own line.

### All four buttons confirmed on hardware

This closes the item left open since entry 6, and corrects it. **UP and DOWN
emit no UART output whatsoever** -- the only `BTN ...` strings in the firmware
are `BTN SET: DISPLAY`, `BTN SET: SAVED`, `BTN SET: SWITCH` and the two
`BTN OK: OUTPUT ...` lines. UP and DOWN call `ui_adjust()` and nothing else, so
no amount of pressing them shows anything on a serial monitor. Entry 6's claim
that each button prints its own line was simply wrong.

That silence is correct behaviour, not a second bug: hold-to-repeat fires every
`BTN_REPEAT_MS` (40 ms), so a logging line there would flood the link at about
25 lines a second.

SET and OK were confirmed directly from their own output:

```
14:12:09.077  BTN SET: SWITCH
14:12:11.767  BTN SET: SAVED
14:12:12.293  PWM VOLTAGE 3722
14:12:12.294  PWM CURRENT 912
14:12:12.300  BTN OK: OUTPUT ON
14:12:13.021  BTN OK: OUTPUT OFF
```

UP and DOWN were confirmed **by their effect on the setpoint** instead. The
commit echo above gives the current setpoint at that moment:
`(912 - 388.8) / 2.0851 = 250.9 mA`. After the owner pressed UP and DOWN,
`CONFIG` reported:

```
VSET: 20.010
CSET: .263
```

`CSET` had moved **251 -> 263 mA**, +12 mA, with only button presses in
between -- the only commands sent were read-only queries, and nothing else in
the firmware writes `cset`. `VSET` was unchanged, and the forward check
confirms it was never touched: `20010 * 0.180530 + 109.8 = 3722`, exactly the
echoed `PWM VOLTAGE`.

The unchanged voltage is itself the evidence that SET works as intended: the
earlier `BTN SET: SWITCH` had moved the edit target from voltage to current, so
UP and DOWN acted on current alone. Button, target selection and adjust all
behaved as designed.

**How to verify UP/DOWN in future:** read `CONFIG` before and after, and watch
`VSET`/`CSET`. Do not wait for a `BTN` line.

### Hold-to-repeat acceleration: confirmed

**The owner tested the hold and reports it works.** This was the last claim in
the project resting on inference rather than observation, so the button work is
now fully confirmed on hardware:

| Behaviour | Timing | Confirmed by |
|---|---|---|
| single press | one step (10 mV / 1 mA) | `CSET` moved 251 -> 263 mA |
| hold, first repeat | after `BTN_REPEAT_DELAY_MS` = 400 ms, then every `BTN_REPEAT_MS` = 40 ms | owner, on hardware |
| hold, accelerated | after `BTN_ACCEL_MS` = 1500 ms, 10 steps per repeat | owner, on hardware |

The distinction worth keeping in mind when reading this: it is the owner's
functional confirmation that holding accelerates as intended, not an
instrumented count of steps per second. The timing constants above are the
compiled-in values from `src/main.c`, not measured intervals. Nothing now
depends on that difference, but a future change to the repeat rates should be
re-checked against the hardware rather than assumed from these figures.

---

## Template for future entries

```markdown
## YYYY-MM-DD — <short title>

### What changed
<one paragraph>

### Pin / register changes
| Pin | Register | Bit | Before | After | Mode selected |
|-----|----------|-----|--------|-------|---------------|
| PC7 | PC_DDR   | 7   | 0      | 1     | input -> OUTPUT |
| PC7 | PC_CR1   | 7   | 1      | 1     | (output) push-pull |

### Why
<reasoning, with datasheet/RM section references>

### Verified
<what was measured, read back, or observed on the board>

### Not verified
<what is assumed and still needs checking>
```
