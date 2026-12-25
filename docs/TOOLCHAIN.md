# Toolchain

Everything needed to build, flash, read and debug this firmware, with exact
versions, so the setup can be reproduced by hand.

Two conventions in this document:

- **[VERIFIED]** — actually run against this board on 2026-12-25, output observed.
- **[UNTESTED]** — correct as far as the documentation goes, but not exercised here.

Host used for the verified steps: **Windows 11 Pro 26300**.

---

## 1. What the parts are, and why

STM8 is not ARM. None of the usual ARM tooling applies — no `arm-none-eabi-gcc`,
no CMSIS, no pyOCD. The chip is programmed over **SWIM**, a single-wire ST
protocol, not SWD or JTAG.

| Job | Tool used here | Alternatives |
|---|---|---|
| Compile C → STM8 | **SDCC 4.5.0** | Cosmic, IAR, Raisonance |
| Flash / read | **stm8flash** | STVP, OpenOCD, PlatformIO |
| Debug | **OpenOCD 0.12 + SWIM** | ST Visual Develop + Cosmic |
| Project wrapper | **PlatformIO** (`platformio.ini`) | plain `make` |

### Compiler choice, honestly

- **SDCC** — free, open source, what this project uses. Weakness: it does not
  emit DWARF debug information. It emits its own `.cdb` format, which most
  debuggers cannot read. This is the root cause of the "STM8 debug — no
  symbols" PlatformIO threads linked at the bottom of `README.md`. Source-level
  debugging is therefore poor.
- **Cosmic STM8** — was made free (licence-key registration) and is the
  *official* path. It emits real debug info and works with **ST Visual Develop
  (STVD)** for proper source-level stepping, breakpoints and watch windows. If
  you want to genuinely single-step C on this chip, this is the route.
- **IAR / Raisonance** — commercial, 8 KB-limited free editions exist.

So: **SDCC for building, Cosmic + STVD if you need a real debugger.** Porting
this codebase to Cosmic is not trivial — the register definitions in
`include/address_definitions.h` and the `__interrupt` syntax are SDCC-flavoured.

---

## 2. Exact versions installed

```text
SDCC            4.5.0 #15242 (MINGW64)   C:\Program Files\SDCC\bin\sdcc.exe
MSYS2           20261216                 C:\msys64
gcc (UCRT64)    16.2.0                   (to build stm8flash)
libusb (UCRT64) 1.0.30
stm8flash       upstream HEAD, patched   C:\msys64\ucrt64\bin\stm8flash.exe
OpenOCD         0.12.0+dev-02228-ge5888bda3   (xPack build)
```

ST-Link seen by the tools:

```text
Programmer 0: STMicroelectronics STM32 STLink
Serial Number: 280015000A00003341574C4E
STLink: v2, JTAG: v29, SWIM: v7, VID: 8304, PID: 4837
USB id: VID_0483 & PID_3748   (ST-Link/V2)
```

---

## 3. Reproducing the setup from scratch

### 3.1 SDCC [VERIFIED]

```powershell
winget install --id SDCC.SDCC --exact
```

Check the STM8 backend is present — `stm8` must appear in the target list:

```powershell
& 'C:\Program Files\SDCC\bin\sdcc.exe' --version
```

### 3.2 MSYS2 + build dependencies [VERIFIED]

Only needed to *build* `stm8flash`. Skip if you use STVP instead.

```powershell
winget install --id MSYS2.MSYS2 --exact
```

```powershell
C:\msys64\usr\bin\bash.exe -lc "pacman -S --noconfirm --needed make git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkg-config mingw-w64-ucrt-x86_64-libusb"
```

> **Gotcha:** current MSYS2 has **removed the old `mingw64` environment**. The
> widely-quoted package name `mingw-w64-x86_64-libusb` no longer exists and
> `pacman` will say `target not found`. The environments now are `ucrt64`,
> `clang64` and `clangarm64` — use the `mingw-w64-ucrt-x86_64-*` names and
> build in the **UCRT64** shell (`MSYSTEM=UCRT64`).

### 3.3 Building stm8flash [VERIFIED]

```bash
git clone https://github.com/vdudouyt/stm8flash.git
cd stm8flash
make RELEASE=1
```

> **Gotcha:** upstream does **not** compile on Windows. `espstlink.c` includes
> POSIX `<termios.h>`, absent from mingw-w64:
>
> ```text
> espstlink.c:26:10: fatal error: termios.h: No such file or directory
> ```
>
> That file is the ESP8266-as-SWIM-programmer backend and is irrelevant to an
> ST-Link. The fix used here: add an `espstlink_stub.c` implementing the five
> `espstlink_*` entry points as clean failures, and in the `Makefile` replace
> `espstlink.o` and `libespstlink.o` in `OBJECTS` with `espstlink_stub.o`.
> ST-Link support is untouched.

Install it next to its libusb DLL so the DLL resolves without PATH work:

```powershell
Copy-Item .\stm8flash.exe C:\msys64\ucrt64\bin\
```

> **No Zadig needed.** On this machine libusb claimed the ST-Link directly, with
> Windows' own driver and the device enumerating as class `USBDevice`. The
> commonly-cited step of rebinding the ST-Link to WinUSB with Zadig was **not**
> required. Only reach for Zadig if `stm8flash -L` lists no programmer while
> Device Manager shows `VID_0483&PID_3748`.

### 3.4 OpenOCD [VERIFIED install]

```powershell
winget install --id xpack-dev-tools.openocd-xpack --exact
```

---

## 4. Building the firmware

### 4.1 PlatformIO — the project's own way [UNTESTED here]

`platformio.ini` is already configured:

```ini
[env]
platform = ststm8
board = stm8s003f3
framework = spl
upload_protocol = stlinkv2

[env:debug]
build_type = debug
debug_tool = stlink
```

```powershell
pio run
```

```powershell
pio run --target upload
```

PlatformIO's `ststm8` platform uses SDCC underneath, so the compiler is the
same one described above.

### 4.2 Plain SDCC, no PlatformIO [VERIFIED]

Useful for checking a compile quickly without the PlatformIO layer. All nine
translation units compile clean on SDCC 4.5.0:

```bash
for f in src/*.c; do sdcc -mstm8 --std-c99 -Iinclude -c -o build/ "$f"; done
```

Link to an Intel HEX image:

```bash
sdcc -mstm8 --out-fmt-ihx --code-size 8192 -o b3603.ihx build/*.rel
```

Convert HEX to raw binary (for byte-comparing against a chip dump):

```bash
objcopy -I ihex -O binary b3603.ihx b3603.bin
```

> **Flash budget.** The STM8S003F3 has **8192 bytes**. Keep an eye on the
> `CODE` line in the `.map` file. Upstream baruch's build is 5400 bytes; the
> 1.0.2 image on this board occupies roughly 7437 bytes, leaving only ~755
> bytes. Running out of flash is the main constraint on new features.

---

## 5. Flashing and reading

`-p stm8s003f3` is the part name; `-c stlinkv2` the programmer.

### List attached programmers [VERIFIED]

```powershell
stm8flash -L
```

### Read the whole flash — do this before you write anything [VERIFIED]

```powershell
stm8flash -c stlinkv2 -p stm8s003f3 -s flash -r stock-flash.bin
```

### Read EEPROM and option bytes [VERIFIED]

```powershell
stm8flash -c stlinkv2 -p stm8s003f3 -s eeprom -r stock-eeprom.bin
```

```powershell
stm8flash -c stlinkv2 -p stm8s003f3 -s opt -r stock-opt.bin
```

### Write firmware [UNTESTED here — nothing was written to this board]

```powershell
stm8flash -c stlinkv2 -p stm8s003f3 -s flash -w b3603.ihx
```

### Verify against a file [VERIFIED]

```powershell
stm8flash -c stlinkv2 -p stm8s003f3 -s flash -v stock-flash.bin
```

### Reset only [VERIFIED]

```powershell
stm8flash -c stlinkv2 -p stm8s003f3 -R
```

### Dangerous flags

| Flag | Effect |
|---|---|
| `-w` | Writes flash. Overwrites the firmware. |
| `-u` | **Mass-erases the chip** to clear readout protection. Irreversible: the existing firmware is destroyed. |

Always take a `-r` dump first. On this board readout protection is **off**
(`OPT0 = 0x00`), so the image can be re-read at any time — but that is luck, not
a given. Many B3603 units ship with ROP set, in which case the factory image can
never be recovered.

### Setting AFR0

The firmware will not run without AFR0 set, and **flashing the program alone
does not set it** — it lives in the option bytes. Either:

- **STVP** — Option Bytes tab, set AFR0 to 1, then Program. (The route this
  project's README documents.)
- **stm8flash** — write the option-byte region with `-s opt`. Handle with care:
  a wrong value here can make the board stop working until the option bytes are
  rewritten.

---

## 6. Debugging

### Correction to an earlier claim

An earlier note in this project's history said OpenOCD does not speak SWIM.
**That is wrong.** OpenOCD has supported STM8 over SWIM since 0.12, and the
xPack build ships a config for this exact part. Verified on disk:

```text
scripts/target/stm8s003.cfg        <- our chip
scripts/target/stm8s.cfg           <- contains: transport select swim
scripts/interface/stlink.cfg       <- "SWIM transport is natively supported"
```

`stm8s.cfg` does `transport select swim`, `swim newtap $_CHIPNAME cpu`, and
`target create $_TARGETNAME stm8`. `stm8s003.cfg` sets `FLASHEND 0x9FFF` and
`BLOCKSIZE 0x40` and adds an `stm8_reset_rop` helper that clears readout
protection by writing `0x00` to `0x4800`.

### Starting a debug session [UNTESTED here]

```powershell
openocd -f interface/stlink.cfg -f target/stm8s003.cfg
```

That opens a GDB server on `localhost:3333` and a telnet console on `4444`. The
telnet console alone is useful — `mdb`, `mwb`, `reg`, `halt`, `step` let you
poke registers without any GDB at all.

To go further you need **`stm8-gdb`** from the `stm8-binutils-gdb` project; a
stock `gdb` does not know the STM8 architecture.

> **Expect assembly, not C.** Because SDCC emits `.cdb` rather than DWARF, GDB
> will have no source-line or variable symbols. You can step instructions and
> read registers and memory, but not `print state.button_status`. This is
> exactly the limitation behind the PlatformIO threads in `README.md`. For
> real source-level debugging, Cosmic + ST Visual Develop is the answer.

### Recovering a board that won't connect — the important one

If `stm8flash` gives:

```text
STLink: v2, JTAG: v29, SWIM: v7, VID: 8304, PID: 4837
SWIM error 0x09
```

…the ST-Link is fine (it reported its own firmware versions) and the **target is
not answering**. On *this* board the usual cause is not a wiring fault. It is
`src/main.c:785`:

```c
CFG_GCR |= 1; // to disable SWIM and enable general IO operation
```

PD1 *is* the SWIM pin, and the firmware deliberately hands it to GPIO so it can
serve as a button input. Once `main()` executes that line, SWIM is dead until
the next reset. See `docs/STM8-PIN-REFERENCE.md` §6.

Ways out, cheapest first:

1. **Hold NRST low, start the command, then release.** The chip stays in reset,
   so `CFG_GCR` is never written and the SWIM window stays open. NRST is pin 1
   of the SWIM connector.
2. **Connect under reset in OpenOCD** — uncomment the last line of
   `stm8s.cfg`:

   ```tcl
   reset_config srst_nogate connect_assert_srst
   ```

3. **Power-cycle with the tool already running**, so the first SWIM entry
   happens during the boot window before `main()` gets there.
4. **Build with `debug_enable` defined.** That compiles out both the `CFG_GCR`
   write and the body of `detect_button_press()`, keeping SWIM alive
   permanently — at the cost of the buttons. They are the same pin; you cannot
   have both.

### Other causes of `SWIM error 0x09`

Worth ruling out if the above does not apply:

- target not powered (the STM8 runs off an on-board regulator from Vin — with
  no input voltage and no 3.3 V from the ST-Link, the chip is simply cold)
- no common ground between ST-Link and board
- SWIM and NRST swapped on the 4-pin header (3V3 / SWIM / GND / NRST)
- NRST held low
- long jumper wires — SWIM is single-wire and timing-sensitive

---

## 7. Hardware

| Item | Note |
|---|---|
| ST-Link/V2 | `VID_0483 PID_3748`. Clones work. |
| B3603 board | SWIM header: 4 pins, bottom, left of the buttons |
| USB-TTL | CH340. **Use the 2014 driver** — the 2023 one misbehaves (see `README.md`) |

UART is **38400 8N1** on the 4-pin serial connector. Since the button handler
currently only prints over UART, a serial terminal is required to see the button
work at all.

---

## 8. Known hazard in the current firmware

`ensure_afr0_set()` at `src/main.c:647` cannot do what its name says:

```c
if ((OPT2 & 1) == 0) {
    while (1) {                       // <-- never exits
        display_show('0' + 12, 0, '0', 0, '0', 0, '0', 0);
        display_refresh();
    }
    uart_flush_writes();              // unreachable
    if (eeprom_set_afr0()) { ... }    // unreachable
}
```

If AFR0 is clear, the unit displays `E000` forever and never attempts to
program the option byte.

`README.md` currently records this as *"the afr flag is not able to be set from
flag as the uart_flush_writes function never returns back"*. That diagnosis is
not right: execution never reaches `uart_flush_writes()` at all — the `while
(1)` above it blocks first, and everything after it is dead code. Set AFR0 with
STVP or `stm8flash -s opt` instead.

On this board AFR0 is already set (`OPT2 = 0x01`), so the branch is not taken
and the firmware runs normally.
