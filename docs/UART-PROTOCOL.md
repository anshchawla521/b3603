# B3603 UART protocol

Reference for the serial command interface, taken from the `strcmp` chain in
`process_input()` (`src/main.c`) rather than from recollection. Replies quoted
here were captured from the board over the link unless marked otherwise.

## Link settings

| | |
|---|---|
| Baud | **38400** |
| Framing | 8N1, no parity, no flow control |
| MCU pins | **PD5 = UART1_TX**, **PD6 = UART1_RX** |
| Levels | 3.3 V logic (the board runs at 3.26 V measured) |

`USART1_BRR1 = 0x1A`, `USART1_BRR2 = 0x01` -> 16 MHz / 0x1A1 = exactly 38400.

> **Wiring gotcha, learned the hard way.** TX and RX needed **swapping**
> relative to the first attempt. If you get nothing at all -- not garbage,
> literally zero bytes -- that is a wiring or ground problem, not a baud
> mismatch: a wrong baud rate produces garbage, never silence. A floating RX
> reads as a continuous stream of `0x00`.
>
> Two further traps, both cost time in this project:
> - PD5 must be configured as an **output** (`PD_DDR` bit 5) or the USART
>   shifts bytes out into an undriven pin. `USART1_SR` will cheerfully report
>   TXE and TC with nothing on the wire.
> - A build with `debug_enable` defined compiles out the button scan; a build
>   without it drives PD1, which is also the SWIM line. UART works either way.

## Line format

- A command is terminated by **CR or LF**. CRLF is safe: the trailing empty
  line is ignored (it used to produce a spurious `UNKNOWN COMMAND`).
- Commands are **case sensitive**, upper case.
- An argument is separated from the command by a **single space**. The first
  space in the line splits command from argument.
- Every recognised command is followed by `DONE`. An empty line produces
  nothing at all.
- Maximum line length is 64 bytes (`uart_read_buf`).

### Number format

Arguments to `VOLTAGE` and `CURRENT` go through `parse_millinum()`:

| Accepts | Meaning | Example |
|---|---|---|
| whole number, max 2 digits, value <= 62 | volts or amps | `VOLTAGE 5` -> 5.000 V |
| `w.fff`, up to 3 fraction digits | decimal | `VOLTAGE 3.30` -> 3.300 V |

`3.3` is 3.300, `3.30` is 3.300, `3.300` is 3.300 — trailing digits are scaled,
not truncated. A malformed number returns `0xFFFF` and the command is
**silently ignored** — you still get `DONE`, but nothing changed. That silence
is worth knowing about when a command appears to do nothing.

## Query commands (no argument)

| Command | Replies with |
|---|---|
| `MODEL` | `MODEL: B3603` |
| `VERSION` | `VERSION: 1.0.2` |
| `SYSTEM` | model, version, `NAME:`, `ONSTARTUP:`, `AUTOCOMMIT:` (note: `ON`/`OFF` here, while the *setter* echoes `YES`/`NO`) |
| `CONFIG` | `OUTPUT:`, `VSET:`, `CSET:`, `VSHUTDOWN:`, `CSHUTDOWN:` |
| `STATUS` | `OUTPUT:`, measured `VIN:`/`VOUT:`/`COUT:`, `CONSTANT:` |
| `RSTATUS` | as `STATUS` plus the **raw ADC counts** for each channel |
| `LIMITS` | `VMIN: .010`, `VMAX: 35.000`, `VSTEP: .010`, `CMIN: .001`, `CMAX: 3.000`, `CSTEP: .001` |
| `CALIBRATION` | the five coefficient pairs, human readable |
| `RCALIBRATION` | the same as raw integers, `a/b` per line, which is what `CAL*` expects back |

```
CALIBRATE VIN ADC: 432538/0
CALIBRATE VOUT ADC: 363626/37244109
CALIBRATE COUT ADC: 31557/11901338
CALIBRATE VOUT PWM: 11831/7195853
CALIBRATE COUT PWM: 136649/25480397
```

`RSTATUS` is the most useful one — it gives both the raw count and the
converted value, so you can check a calibration without back-computing
anything:

```
RSTATUS:
OUTPUT: OFF
VIN ADC: 3493
VIN: 23.054
VOUT ADC: 136
VOUT: .186
COUT ADC: 379
COUT: 1
CONSTANT: VOLTAGE
DONE
```

`CONSTANT:` reports `CURRENT` or `VOLTAGE` — which regulation mode is active,
the same signal that drives the CV/CC LED.

## Setting commands (argument required)

| Command | Argument | Reply |
|---|---|---|
| `VOLTAGE <v>` | 0.010 – 35.000 | `VOLTAGE: SET 3.300` |
| `CURRENT <a>` | 0.001 – 3.000 | `CURRENT: SET .499` |
| `OUTPUT <n>` | `0` or `1` | `OUTPUT: ON` / `OUTPUT: OFF` |
| `AUTOCOMMIT <n>` | `0`/`NO` or `1`/`YES` | `AUTOCOMMIT: YES` / `AUTOCOMMIT: NO` |
| `SNAME <text>` | up to the buffer length | `SNAME: <text>` |

Out-of-range values are rejected with `VOLTAGE VALUE TOO HIGH` /
`TOO LOW` (and the current equivalents) and **nothing is changed**.
Non-printable characters in `SNAME` are replaced with `.`.

With `AUTOCOMMIT` on (the default) a `VOLTAGE` or `CURRENT` command is applied
to the hardware immediately and the firmware echoes the resulting PWM values:

```
VOLTAGE: SET 3.300
PWM VOLTAGE 706
PWM CURRENT 1128
DONE
```

With it off you get `AUTOCOMMIT OFF: CHANGE PENDING ON COMMIT` and the change
waits for `COMMIT`.

> The `PWM ...` echo only appears when the output is **committed**. With the
> output off, a `VOLTAGE`/`CURRENT` command changes the setpoint and prints no
> PWM line — which is why it cannot be used to verify set-path calibration
> without energising the output.

## Action commands (no argument)

| Command | Does | Reply |
|---|---|---|
| `COMMIT` | apply pending setpoints to the hardware | the `PWM ...` lines |
| `SAVE` | write system + output config to EEPROM | `SAVED` |
| `LOAD` | re-read both from EEPROM, then autocommit | the `PWM ...` lines |
| `RESTORE` | reset both to compiled-in defaults, then autocommit | the `PWM ...` lines |

> **`SAVE` only started working recently.** `eeprom_unlock_data()` had an
> operator-precedence bug (`&` versus `==`) that made every EEPROM write fail
> silently, and `validate_system_config()` had inverted tests that discarded
> any stored calibration on the next boot. Both are fixed — see
> `docs/CHANGELOG.md` entries 2 and 4. On firmware older than that, `SAVE`
> replies `SAVED` and saves nothing.

`STUCK` exists in the source but is wrapped in `#if DEBUG`, so it is **not in
the normal build**. It deliberately hangs the firmware to demonstrate the
independent watchdog resetting the chip.

## Calibration commands

Each takes one **raw integer** coefficient, in the fixed-point form
`RCALIBRATION` prints:

| Command | Sets |
|---|---|
| `CALVOUTADCA <n>` / `CALVOUTADCB <n>` | output voltage **measurement** gain / offset |
| `CALVOUTPWMA <n>` / `CALVOUTPWMB <n>` | output voltage **setting** gain / offset |
| `CALCOUTADCA <n>` / `CALCOUTADCB <n>` | output current **measurement** gain / offset |
| `CALCOUTPWMA <n>` / `CALCOUTPWMB <n>` | output current **setting** gain / offset |

Each replies with the name and value, e.g. `ADC VOUT A: 363657`.

There are **no `CALVIN*` commands** — the input-voltage coefficients can be
read but not written. A set of two-point helpers (`CALVIN1`, `CALVOUT2`, …)
exists in the source but is commented out.

Coefficients are `FLOAT_TO_FIXED` values with a 16-bit fraction, so the integer
is `round(value * 65536)`. To set a gain of 5.548488:
`5.548488 * 65536 = 363666` -> `CALVOUTADCA 363666`.

Follow any calibration change with `SAVE`, or it is lost on reset.

### The two paths are separate

This catches people out, and it is why a single meter reading is not enough to
calibrate anything:

- **`...PWMA/B`** control what the hardware *does* — setpoint to PWM duty.
- **`...ADCA/B`** control what the display *claims* — ADC counts to a number.

They can be wrong independently and in opposite directions. On this unit both
were, which showed up as three different numbers: 2.00 V asked for, 1.69 V on
the screen, 1.535 V on the meter. Always record all three.

The conversions are `pwm = set * a + b` and `shown = adc * a - b` — note the
**sign of `b` differs** between them.

## Worked example: two-point calibration

The method used in `docs/CHANGELOG.md` entries 5 and 7:

1. `AUTOCOMMIT 1`, then `OUTPUT 1`.
2. `VOLTAGE 2.00`, read the meter, and `RSTATUS` for the raw count.
3. `VOLTAGE 20.00`, same again. Use widely separated points.
4. Solve `meter = m * asked + k` for the **set** path, then
   `a' = a/m`, `b' = b - a*k/m`.
5. Solve the **display** path from the raw counts against the meter directly.
6. Send the four `CAL*` values, then `SAVE`.

Step 2's `RSTATUS` is the part worth not skipping: with real counts the display
fit needs no inference at all.

## Two output bugs, found and fixed

Both were found while writing this document, by checking the board's replies
against `src/uart.c`, and **both are now fixed and verified on hardware**. They
affected only what the board printed, never what it did. Recorded in full as
entry 8 of `docs/CHANGELOG.md`.

### Values below 100 printed without a decimal point

`uart_write_millivolt()` emitted `'.'` only on reaching digit index 2, so a
value with fewer than three digits got neither a decimal point nor leading
zeros. `VMIN: 10` meant ten **millivolts** while printing exactly as ten volts
would -- out by a factor of 1000 -- and `COUT: 1` in an `RSTATUS` dump was 1 mA.

Fixed by padding to a minimum width of three. The two writers were
byte-identical, so they were folded into one `uart_write_milli()` helper, which
made the build 10 bytes *smaller*. The pad character is a literal `'0'` rather
than a read from `digits_buf`, because `int_to_digits()` only writes the indices
it reaches and higher ones can hold stale digits from an earlier call.

### `RCALIBRATION` omitted its final newline

Its last line ended with a bare `'\r'`, so the reply ran into the terminator:
`...25480397DONE`. Now `"\r\n"`.

## Watching the buttons

Only **SET** and **OK** produce UART output:

```
BTN SET: DISPLAY        BTN OK: OUTPUT ON
BTN SET: SAVED          BTN OK: OUTPUT OFF
BTN SET: SWITCH
```

**UP and DOWN print nothing at all.** They call `ui_adjust()` and nothing else,
so a serial monitor shows no trace of them however long you press. This is
deliberate: hold-to-repeat fires every 40 ms, which would flood the link at
roughly 25 lines a second.

To confirm UP or DOWN, read `CONFIG` before and after and compare `VSET` /
`CSET`. Remember that SET chooses which of the two they act on, so check the
one that is actually selected -- pressing UP after a `BTN SET: SWITCH` moves
`CSET` and leaves `VSET` untouched.
