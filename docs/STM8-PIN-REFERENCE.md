# STM8S003F3 Pin & Register Reference (B3603)

A learning-oriented reference for this board. Every claim here is either read
directly from the source in `src/`, read off the chip with `stm8flash`, or
verified against the ST documents in `docs/`. Where something is **not**
verified, it says so.

Documents used (all in `docs/`):

| Short name | File | Used for |
|---|---|---|
| Datasheet | `DM00024550_STM8S003F3_Datasheet.pdf` | pinout, option bytes, AFR tables |
| RM0016 | `CD00190271_RM0016_STM8_Reference_manual.pdf` | GPIO registers, `CFG_GCR` |
| SWIM UM | `um0470-stm8-swim-communication-protocol-and-debug-module-stmicroelectronics.pdf` | SWIM protocol |

---

## 1. How GPIO works on the STM8

This is the single most important thing to internalise. Each GPIO port (A, B,
C, D) has **five** registers. There is no "pinMode()" — you set a mode by
writing bits into these.

| Register | Name | Meaning |
|---|---|---|
| `Px_ODR` | Output Data Register | The value you want to drive when the pin is an output |
| `Px_IDR` | Input Data Register | **Read-only.** The voltage actually present on the pin |
| `Px_DDR` | Data Direction Register | `0` = input, `1` = output |
| `Px_CR1` | Control Register 1 | Input: `0` = floating, `1` = pull-up. Output: `0` = open-drain, `1` = push-pull |
| `Px_CR2` | Control Register 2 | Input: `0` = no interrupt, `1` = interrupt enabled. Output: `0` = 2 MHz, `1` = 10 MHz slew |

**`CR1` and `CR2` mean different things depending on `DDR`.** That is the part
that trips everyone up. The same bit in `CR1` is "enable pull-up" when the pin
is an input and "be push-pull instead of open-drain" when it is an output.

So the four mode combinations you will actually use:

```text
DDR=0, CR1=0  ->  input, floating
DDR=0, CR1=1  ->  input, with internal pull-up      <-- buttons use this
DDR=1, CR1=0  ->  output, open-drain
DDR=1, CR1=1  ->  output, push-pull                 <-- normal "drive a pin"
```

Register addresses are defined in `include/address_definitions.h` as raw
pointer dereferences, e.g.:

```c
#define PC_ODR *(unsigned char *)0x500A
#define PC_IDR *(unsigned char *)0x500B
#define PC_DDR *(unsigned char *)0x500C
#define PC_CR1 *(unsigned char *)0x500D
#define PC_CR2 *(unsigned char *)0x500E
```

There is no HAL and no SPL call in the hot paths — the firmware writes the
hardware registers directly. `PC_DDR |= (1 << 7)` *is* the API.

### Reading the bit arithmetic

You will see these three idioms everywhere:

```c
PC_DDR |=  (1 << 7);   // set bit 7            -> make PC7 an output
PC_DDR &= ~(1 << 7);   // clear bit 7          -> make PC7 an input
if ((PC_IDR & (1 << 7)) == 0)  // test bit 7   -> is PC7 reading LOW?
```

`(1 << 7)` is `0b10000000`. `~(1 << 7)` is `0b01111111`, so `&=` clears just
that one bit and leaves the other seven alone. Getting this wrong is how you
accidentally reconfigure an unrelated pin — see the `35aea36` commit in this
repo ("fixed bug within pinout init wrong or operator used").

---

## 2. Verified pin map

From the datasheet pinout (TSSOP-20) cross-referenced with `pinout_init()` in
`src/main.c:547`. This agrees with the table already in `README.md`.

| Pin | Port | Board function | Direction set by firmware |
|---|---|---|---|
| 1 | PD4 | 74HC595 `DS` (serial data) | output |
| 2 | PD5 | UART1_TX | UART peripheral |
| 3 | PD6 | UART1_RX | UART peripheral |
| 4 | NRST | SWIM connector pin 1 | reset |
| 5 | PA1 | 74HC595 `SHCP` (shift clock) | output |
| 6 | PA2 | 74HC595 `STCP` (storage/latch clock) | output |
| 7 | Vss | ground | — |
| 8 | Vcap | internal regulator cap | — |
| 9 | Vdd | supply | — |
| 10 | PA3 | CV/CC LEDs (tri-state trick) | output **and** input |
| 11 | PB5 | CV/CC sense | input |
| 12 | PB4 | Output enable + red ON LED | output |
| 13 | PC3 | not connected | output (unused) |
| 14 | PC4 | Iout sense (ADC `AIN2`) | analog in |
| 15 | PC5 | Vout set (PWM) | output, needs `TIM2_CH1` |
| 16 | PC6 | Iout set (PWM) | output, needs `TIM1_CH1` |
| 17 | PC7 | **Button line A** | switched in/out at runtime |
| 18 | PD1 | **SWIM pin / Button line B** | switched in/out at runtime |
| 19 | PD2 | Vout sense (ADC `AIN3`) | analog in |
| 20 | PD3 | Vin sense, Vin/16 (ADC `AIN4`) | analog in |

### The PA3 tri-state LED trick

Two LEDs sit in series with the midpoint tied through 10 kΩ to PA3. By putting
PA3 in one of three states you select which LED lights:

- output HIGH → one LED on
- output LOW → the other LED on
- **input (high-impedance)** → neither on

That is why `pinout_init()` sets `PA_CR1` and `PA_CR2` bit 3 but leaves
`PA_DDR` bit 3 clear — PA3 starts as a high-impedance input so both LEDs are
off. Using "input mode" as a deliberate third output state is a classic
microcontroller technique worth knowing.

---

## 3. `pinout_init()` decoded line by line

Source: `src/main.c:547`. Each write explained.

```c
PA_ODR = 0;                                    // drive LOW when output
PA_DDR = (1 << 1) | (1 << 2);                  // PA1, PA2 = OUTPUT (595 clocks)
                                               // PA3 left as INPUT (LED trick)
PA_CR1 = (1 << 1) | (1 << 2) | (1 << 3);       // PA1,PA2 push-pull; PA3 pull-up
PA_CR2 = (1 << 1) | (1 << 2) | (1 << 3);       // PA1,PA2 fast slew (10 MHz)
```

PA1/PA2 clock the 74HC595 shift registers that drive the 7-segment display, so
they want the fast slew rate.

```c
PB_ODR = (1 << 4);                             // PB4 HIGH = output DISABLED
PB_DDR = (1 << 4);                             // PB4 = OUTPUT
PB_CR1 = (1 << 4);                             // PB4 push-pull
PB_CR2 = 0;                                    // PB5 input, no interrupt
```

Note the comment in the source: *"For safety we start with off-state"*. `ODR`
is written **before** `DDR`, so the pin is already carrying the safe value the
instant it becomes an output. Order matters — set the level first, then the
direction, or you get a glitch where the output briefly drives the wrong way.
PB5 is left as an input (CV/CC sense).

```c
PC_ODR = 0;
PC_DDR = (1 << 5) | (1 << 6) | (1 << 3);       // PC5, PC6 = OUTPUT (PWM), PC3 = OUTPUT
PC_CR1 = (1 << 7) | (1 << 3);                  // PC7 INPUT + PULL-UP  <-- button line A
PC_CR2 = (1 << 5) | (1 << 6);                  // PC5, PC6 fast slew for PWM
```

`PC_DDR` bit 7 is **not** set, so PC7 is an input; `PC_CR1` bit 7 **is** set,
so it is an input *with pull-up*. That is the button's idle state: pulled HIGH,
and a press shorts it to ground.

```c
PD_DDR = (1 << 4);                             // PD4 = OUTPUT (595 data)
PD_CR1 = (1 << 1) | (1 << 4);                  // PD1 INPUT + PULL-UP <-- button line B
                                               // PD4 push-pull
PD_CR2 = (1 << 4);                             // PD4 fast slew
```

Same pattern for PD1: `DDR` bit clear, `CR1` bit set → input with pull-up.

---

## 4. The two-pin, four-button scan

This is the cleverest part of the firmware and the reason the README says the
buttons are *"connected in a strange setup where all four are on two pins"*.

Four buttons share **PC7** and **PD1**. You cannot tell four states from two
plain inputs, so `detect_button_press()` (`src/main.c:672`) *changes the pin
modes between reads* and infers which button is down from which combination
responds. This is the input-side cousin of Charlieplexing.

The scan runs in four phases:

**Phase 1 — both lines input with pull-up.** Both idle HIGH.

```c
PC_CR1 |= (1 << 7);     // PC7 pull-up on
PD_CR1 |= (1 << 1);     // PD1 pull-up on
PD_DDR &= ~(1 << 1);    // PD1 -> INPUT
PC_DDR &= ~(1 << 7);    // PC7 -> INPUT
```

Now read both. A button that shorts a line straight to ground pulls its line
LOW on its own:

```c
if ((PD_IDR & (1 << 1)) == 0)  -> DOWN pressed   (bit 1)
if ((PC_IDR & (1 << 7)) == 0)  -> SET  pressed   (bit 0)
```

**Phase 2 — drive PD1 LOW, keep PC7 input.**

```c
PD_ODR &= ~(1 << 1);    // PD1 value = LOW
PD_DDR |=  (1 << 1);    // PD1 -> OUTPUT (now actively driving LOW)
if ((PC_IDR & (1 << 7)) == 0)  -> OK pressed     (bit 3)
```

PC7 can now only read LOW if something connects it to the PD1 line, i.e. the OK
button bridges the two pins.

**Phase 3 — drive PC7, read PD1.** The mirror image, which identifies UP
(bit 2).

```c
PD_ODR |=  (1 << 1);    // PD1 HIGH
PD_DDR &= ~(1 << 1);    // PD1 -> INPUT
PC_DDR |=  (1 << 7);    // PC7 -> OUTPUT (driving the 0 still in PC_ODR)
PC_DDR |=  (1 << 7);    // repeated deliberately: see note below
if ((PD_IDR & (1 << 1)) == 0)  -> UP pressed     (bit 2)
```

**Phase 4 — restore.** Both lines go back to input-with-pull-up so the next
scan starts from a known state. Every early `return` in the function also
restores first.

### The duplicated write is a deliberate delay

```c
PC_DDR |= 1 << 7;
PC_DDR |= 1 << 7; // repeated so as to waste time and give pc7 time to fall ...
```

The source comment records that this was found with an oscilloscope: port C's
fall time was slower than port D's, so the read happened before PC7 had
actually settled. Writing the register twice burns a few cycles as a crude
delay. It works, but it is timing that depends on the compiler not optimising
the duplicate away and on the 16 MHz clock — a documented fragility rather than
a bug.

### `button_status` packing

`state_t` in `include/config.h`:

```c
uint8_t button_status; // higher 4 bits are prev state, lower 4 bits are current state
```

| Bit | Meaning |
|---|---|
| 0 | SET pressed now |
| 1 | DOWN pressed now |
| 2 | UP pressed now |
| 3 | OK pressed now |
| 4–7 | the same four, as of the previous scan |

`detect_button_press()` opens with `state.button_status <<= 4`, which shifts
"current" into "previous" in one instruction. `handel_display()`
(`src/main.c:742`) then detects a *rising edge* — pressed now, not pressed
before — to fire once per press instead of continuously:

```c
if (((state.button_status & (1 << 1)) >> 1) & !((state.button_status & (1 << 5)) >> 5))
```

Read as: "DOWN is set in current **and** DOWN was clear in previous."

> **There is no debounce.** The source says so outright
> (`// no debounce protection`, and `// debouncing u have to solve using delay
> wont be a good solution`). A mechanical switch bounces for ~1–10 ms, so one
> physical press can register several times. The edge detection above hides
> some of it but does not solve it.

---

## 5. Option bytes and AFR0

Option bytes are a separate 64-byte region at `0x4800`, outside both flash and
EEPROM. Most are stored as a value plus its bitwise complement in the next
byte, so the chip can detect corruption.

Read off this board with `stm8flash -s opt -r`:

```text
4800  00 00 FF 01 FE 00 FF 00 FF 00 FF 00 ...
```

| Address | Name | Value | Meaning |
|---|---|---|---|
| `0x4800` | `OPT0` / ROP | `0x00` | Readout protection **off** (`0xAA` would mean locked) |
| `0x4801` | `OPT1` / UBC | `0x00` | No user boot code |
| `0x4802` | `NOPT1` | `0xFF` | complement, correct |
| `0x4803` | `OPT2` / AFR | `0x01` | **AFR0 set** |
| `0x4804` | `NOPT2` | `0xFE` | complement, correct |
| `0x4805`–`0x480A` | OPT3–OPT5 + complements | `00 FF 00 FF 00 FF` | defaults |

### What AFR0 actually does — and why the right table matters

The datasheet has **two** AFR tables, and they do not say the same thing:

- **Table 13** (page 43) — STM8S003K3, 32-pin: AFR0 is *"Reserved."*
- **Table 14** (page 44) — STM8S003F3, 20-pin: AFR0 = 1 gives *"Port C5
  alternate function = TIM2_CH1; port C6 alternate function = TIM1_CH1; port C7
  alternate function = TIM1_CH2."*

The B3603 uses the **TSSOP-20 STM8S003F3**, so **Table 14 applies**. Quoting
Table 13 here would give you exactly the wrong answer, which is a good lesson
in reading ST datasheets: always check the package-specific table.

So AFR0 matters because **PC5 and PC6 are the Vout and Iout PWM outputs**. On
the 20-pin part, `TIM2_CH1` reaches PC5 and `TIM1_CH1` reaches PC6 *only* when
AFR0 = 1. Without it the firmware cannot generate the control PWM at all, which
is why `ensure_afr0_set()` refuses to run the supply.

The side effect is that PC7 also becomes `TIM1_CH2`. That does not stop PC7
being used as a GPIO button input, because the alternate function only takes
the pin over when that timer channel is actually configured to drive output —
and this firmware never enables `TIM1_CH2`.

The datasheet also warns: *"It is forbidden to enable both AFR1 and AFR0."*

> AFR0 cannot be set by flashing the program image alone. It lives in the
> option-byte region and must be written separately — STVP's Option Bytes tab,
> or `stm8flash -s opt`.

---

## 6. `CFG_GCR` — why SWIM stops working

`src/main.c:785`, the first thing `main()` does:

```c
#ifndef debug_enable
    CFG_GCR |= 1; // to disable SWIM and enable general IO operation
#endif
```

`CFG_GCR` is at `0x7F60` (datasheet register map). RM0016 defines bit 0:

> *"Bit 0 SWD: SWIM disable"*

and explains that the SWIM pin is released to the application *"for use as a
general purpose I/O"* by setting it.

**PD1 is the SWIM pin** (datasheet pinout: `PD1 (HS)/SWIM`). Because the board
wires a button to PD1, the firmware must hand that pin over from the debug
module to GPIO — otherwise button line B does not exist.

### The practical consequence

Once this firmware has booted, **the chip no longer answers the debugger.**
`stm8flash` reports:

```text
SWIM error 0x09
```

That is not a broken ST-Link and not a dead chip. It is the firmware having
done exactly what it was told. To get SWIM back you must talk to the chip
*before* `main()` reaches that line — see `docs/TOOLCHAIN.md` §"Recovering a
board that won't connect".

This is also why `debug_enable` exists: defining it skips the `CFG_GCR` write
**and** compiles out the whole body of `detect_button_press()`. You trade the
buttons for a working debugger. You cannot have both, because they are the same
physical pin.

---

## 7. Clock

```c
inline void clk_init(void) { CLK_CKDIVR = 0x00; }   // src/main.c:542
```

`CLK_CKDIVR` (`0x50C6`) is the clock divider. The STM8S003F3 boots from its
internal 16 MHz RC oscillator (HSI) divided by 8, i.e. 2 MHz. Writing `0x00`
sets both the HSI prescaler and CPU prescaler to ÷1, giving the full **16 MHz**.

Everything timing-dependent — UART baud, PWM frequency, the ADC, and the crude
`PC_DDR` delay in the button scan — assumes 16 MHz. Change this and all of them
move.

---

## 8. Independent watchdog (IWDG)

```c
inline void iwatchdog_init(void) { IWDG_KR = 0xCC; }  // enable
inline void iwatchdog_tick(void) { IWDG_KR = 0xAA; }  // "kick" / reset counter
```

`IWDG_KR` is the key register. `0xCC` starts the watchdog; `0xAA` reloads its
counter. The source notes the default configuration gives *"about 15msec
between pings"* — so the main loop must call `iwatchdog_tick()` at least every
15 ms or the chip resets.

This is used deliberately as a reset mechanism in `ensure_afr0_set()`: enable
the watchdog, then `while(1);` and let it time out to force a clean reboot.

---

## 9. Quick reference — bit masks used in this firmware

| Expression | Binary | Pin |
|---|---|---|
| `(1 << 0)` | `0000 0001` | bit 0 |
| `(1 << 1)` | `0000 0010` | PD1 button line B |
| `(1 << 2)` | `0000 0100` | PA2 |
| `(1 << 3)` | `0000 1000` | PA3 LED / PC3 |
| `(1 << 4)` | `0001 0000` | PB4 enable, PD4 595 data |
| `(1 << 5)` | `0010 0000` | PB5 sense, PC5 Vout PWM |
| `(1 << 6)` | `0100 0000` | PC6 Iout PWM |
| `(1 << 7)` | `1000 0000` | PC7 button line A |
