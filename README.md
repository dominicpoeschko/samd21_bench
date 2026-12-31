# samd21_bench

Bench firmware for the ATSAMD21G18A: the bring-up of chip_atsamd21's G18A variant and of the SAM
USB backend (`chip_atsam_common/usb/Backend.hpp`) under kvasir_devices' USB device.

| main      | what it proves                                                                  |
|-----------|----------------------------------------------------------------------------------|
| `blinky`  | the chip variant on its own: linker script (256 K / 32 K), 48 MHz from the DFLL, SysTick, a pin, the RTT log |
| `nvm`     | the SAM NVM driver's page writes on the last flash row, round after round, read back |
| `crc`     | the DMAC's CRC engine as the image's (`Kvasir::DmaCrc::Dmac`) against the SDK's `Kvasir::Crc::Engine`: every preset, every size 1..4096, `calcCrc`, and the cycles of both (the break-even) |
| `image`   | the flash self-check: the DSU's CRC32 and the CPU against the descriptor the build wrote (`IMAGE_CRC`) |
| `cancel`  | the SERCOM I2C master with tickets and deadlines: cancel before the start, at the next byte, a deadline |
| `eic`     | two EXTINT lines as Startup sub-interrupts, edges made by the pins' own pulls; then a panic on request |
| `quadrature` | `Kvasir::SamQuadratureEncoder`: a knob decoded from both lines, played by the pins' pulls (below) |
| `nvm_errors` | the NVM driver's error results (`Kvasir::Nvm::Result`): bad key, invalid command, busy, an erase and a write in a region locked with LR, a page written without its erase; a store that retries by itself once UR lifts the lock |
| `clean_start` | a start that is not a reset: jumps into its own reset vector with SysTick running, PendSV pending, CONTROL.SPSEL, an IRQ pending and GCLK0 on the DFLL |
| `dfll_closed_loop` | `Kvasir::DFLL::enableClosedLoop` without a crystal: the DFLL48M locked to OSC8M / 32 (31.25 kHz, MUL 1536), the lock bits, the reference counted by TC3 over 1 s of the CPU clock |
| `clock_tree_open_loop`, `clock_tree_usb_recovery` | `Kvasir::Clocks::Sam::Tree`'s DFLL48M kinds: generator 0, RWS and the DFLL bits read back, a tick every 10 s of SysTick against the printer's clock |
| `wdt` | `Kvasir::Watchdog` ungated and gated under `Health::Supervisor`, `Chip::reboot()`, `Chip::debuggerPresent()`, `Watchdog::trigger()`: a tour of resets, each checked by the next boot's reset cause |
| `pins` | the SAM pin actions on the generated PORT registers (one store per set/clear/toggle, two pins of a port in one), pin ownership in the Startup list and one level per pin and list; `-DSAMD21_BENCH_PIN_FAIL=1` and `=2` must not build |
| `register_forms` | `Register::fromReset` (the EIC lines' CONFIGn/EVCTRL: one store, the unnamed bits at reset - against a plain read-modify-write) and `Kvasir::Memory::loadPlain` (the serial number's words); `-DSAMD21_BENCH_FROM_RESET_FAIL=1` must not build |
| `tone` | `Kvasir::Tcc::Tone` on TCC0 WO[7] (PA21): frequency and duty measured on the pin itself, changed while sounding, off and the safe-state PORT writes |
| `usb_tty` | a CDC-ACM echo: the same USB device the RP2040 / RP2350 firmwares run, on the SAM controller (VID:PID 1209:0001, pid.codes' test pair) |

```
just build-all          # every main, all four variants, warning-free
just flash blinky       # J-Link, SWD
just log blinky         # uc_log over RTT
```

The clock: no crystal is assumed. The DFLL48M runs in USB clock recovery mode, locked to the host's
start-of-frame, and feeds both the CPU and GCLK_USB: `src/HWConfig.hpp` is
`Clocks::Sam::Tree<{.kind = Source::dfllUsbRecovery, .usbClock = ...}>` (chip_atsamd21 `ClockTree.hpp`), which
also routes GCLK_USB from generator 0 in its coreClockInit - only in the mains that link kvasir_devices (the USB
device: usb_tty, cancel, eic, ...; `.usbClock` follows `KVASIR_DEVICES`); in the others (blinky, nvm, crc, ...) the
channel stays off, as it always was.

## State: run on the ItsyBitsy (2026-10-30)

**2026-10-30: every main ran on the ItsyBitsy M0 Express (G18A rev D, `Base Black`), `*_sanitize`, `ub` 0 each** -
results per main in plans/refactor_analysis/sam_board_runs.md ("Run of 2026-10-30"). All as below except:
`nvm_errors` case 3 `busy` (no PROGE on rev D: the case takes either answer since, `ok=9|fail=0`), `clock_fallback` (first run: the FDPLL ran on no crystal at
~31.9 MHz, `onCrystal()=true`, `ok=2|fail=1`; the D21 Tree counts the FDPLL against OSC8M since - rerun `ok=4|fail=0`), `hal` (5/0) and `usart` (7/0) with the PA10 -> PA11
jumper fitted. The text below is the plan from
before the board came.

Nothing here had been on hardware before 2026-10-30. The board is not on the bench, `src/boards/Generic.hpp`
is a placeholder (LED on PA17), and the SAM USB backend was written against the datasheet and
kvasir_devices' host tests only. **The on-hardware steps below wait for the board and for
dominic's go-ahead:**

1. `just flash blinky`, `just log blinky`: the LED at 1 Hz and `tick` lines say the variant, the
   clock tree and the linker script are right. A GCLK output pin on a scope says whether the DFLL
   is at 48 MHz, and whether it locks once a host sends SOFs.
2. `just flash usb_tty`: `lsusb -d 1209:0001`, `dmesg` for the enumeration, then
   `picocom /dev/ttyACM0` and type: every character comes back.
3. usb_playground's `usbstress` against it: usb_playground has a `samd21` board (the same mains,
   with 1024-byte messages to fit 32 KB of RAM) - `just board=samd21 flash tty` and
   `just board=samd21 test tty all` there, then the same for `bulk`.
4. `just flash dfll_closed_loop`, `just log dfll_closed_loop`: the DFLL48M in closed loop on OSC8M (section below).
5. `identity_sanitize`: the chip package's part against DSU.DID (section below).
6. `hal_sanitize` (with a PA10 -> PA11 jumper) and `cancel_sanitize`: the HAL vocabulary and the SERCOM3 clock fix of
   plan 3.14 (sections below).
7. `wdt_sanitize`: the SAM watchdog, the reboot and the reset causes (section below).
8. `gates_sanitize`: the clock gates of the block-gate table (section below).
9. `clock_tree_open_loop_sanitize`, `clock_tree_usb_recovery_sanitize` (with a USB host): the clock tree's DFLL kinds
   (section below).
10. `calibration_sanitize`: `Kvasir::Nvm::calibration()` against the DFLL, USB and BitField decoders (section below).
11. `dma_handoff_sanitize`: the DMA ownership hand-off on a DMAC RAM-to-RAM copy (section below).
12. `register_forms_sanitize`: `Register::fromReset` on the EIC lines and `Memory::loadPlain` on the serial number
    (section below).
13. `clock_fallback_sanitize`: the clock tree's crystal kind with its DFLL48M fallback, on this board without a
    crystal (section below).
14. `tone_sanitize`: the TCC tone output on PA21 (section below).

A board with a UF2 bootloader: flashing over SWD at address 0 overwrites the bootloader. That is
fine for a bench board with a probe on it; keeping it would take a linker origin of 0x2000.

## blinky

### What it shows

- The chip core alone: `blinky` includes `chip/chip.hpp` (through `src/HWConfig.hpp`) and links no kvasir_devices
  (no `LIBRARIES` in CMakeLists.txt, since refactor 6.1). The lean umbrella has no drivers; the USB backend is
  included by name in `HWConfig.hpp`, only where `kvasir/Devices/USB/Device.hpp` is on the include path, so
  blinky has no backend and no GCLK_USB channel (`.usbClock = false` without kvasir_devices).
- The variant's linker script, the DFLL48M as the core clock, SysTick, the LED pin, the RTT log.

### Expected log

```
samd21_bench blinky on <board name>
tick
tick
```

(after the boot report line), one `tick` a second, and the LED at 1 Hz. Built only so far (D25a: no D21 on a probe).

## quadrature

**What it shows.** `Kvasir::SamQuadratureEncoder` (chip_atsam_common, on kvasir_devices'
`QuadratureDecoder`): A and B of a rotary encoder each an EXTINT line on both edges, every edge
fed into a Gray-code state machine that counts a detent only on arrival in one. Nothing is wired:
PA02 (A, EXTINT2) and PA06 (B, EXTINT6) are moved by their own pull-ups and pull-downs (PORT.OUT
picks the pull direction, DS40001882L Table 23-2), and the main plays a knob on them - clean turns,
every change bouncing three times, half turns and rocking on the detent, and one detent with both
lines changed in one write (a lost edge). `just flash quadrature` then `just log quadrature`.

**Expected log** (`quadrature_sanitize`, then `kvasir_bench.py ub` = 0):

```
samd21_bench quadrature on <board>: A EXTINT2, B EXTINT6
clean: 30 (expected 30)
bouncing: 50 (expected 50)
half turns: 50 (expected 50)
QUAD|DONE|51|51|1|1
```

The last two numbers are the skipped edges: both lines changing at once is one skip, the detent
still counts. Built warning-free on 2026-10-03; not run on the D21 yet (the ItsyBitsy was off the
`EDU` probe that day). The driver itself ran on psu_hmi's two COM-10982 knobs the same day:
10 clicks each way = +10 / -10 exactly, spins at ~6 ms per click, 0 skipped.

## crc

**What it shows.** The DMAC's CRC engine (chip_atsam_common `DMAC.hpp`, `Kvasir::DmaCrc`) fed by the CPU through
CRCDATAIN - no DMA channel - as the image's engine set: `crc_main.cpp` names `Kvasir::DmaCrc::Dmac` in the hook
`Kvasir::Crc::ImageEngines<Kvasir::Tag::User>`, so `Kvasir::Crc::ImageEngine<P>` (what a CellStore's cells and the
other library CRCs take) runs on the DMAC for the CRCs it computes and on the software for every other
(`DmacCrcModes.hpp`: CRC-32/ISO-HDLC, CRC-16/XMODEM with seed 0, CRC-16/IBM-3740 with seed 0xFFFF; KERMIT, X-25,
BZIP2, MPEG-2, CRC-32C and the 7/8-bit CRCs stay software - the static_asserts at the top pin which). The datasheet
(DS40001882L 20.6.3.7, 20.8.4) gives CRC-32's residue but not the bit order CRC-16 takes a byte in: MSB first is what
the driver assumes, and this run says whether it holds. Each line judges itself:

- `CRC|CHECK`: all 13 `Kvasir::Crc` presets on "123456789", `ImageEngine` = the bitwise software = the catalogue's
  check value, the line saying which engine ran (`dmac` / `software`);
- `CRC|SIZES`: the three DMAC CRCs over every size 1..4096 of a 4 KiB pattern against the software's CRC of the same
  prefix, two ways - a fresh engine per size (`compute`), and one engine fed a byte at a time and read after each
  byte (`finish()` leaves the engine running). Both read through `finish()`, which looks at CRCSTATUS.CRCBUSY
  first: set, CRC-32 reads as the register's "actual content", which the read rule turns into the CRC in software;
  clear, it reads as the CRC already. `busy reads` counts the reads that saw it set - the path smart_hive's E51
  always takes (the E5x sets CRCBUSY at every CRCDATAIN write); whether the D21 sets it again after a start that
  cleared it is in no sheet;
- `CRC|BUSY` (not judged): CRCBUSY read after the engine's start, after one CRCDATAIN write, 1 ms later with nothing
  written, and after a written one. The datasheet says the flag is set "when a source configuration is selected" and
  cleared by a written one (20.8.5): never clear by itself, which is why the driver does not wait on it before a write
  ("New data can be written only when CRCBUSY flag is not set", 20.6.3.7; `DMAC.hpp` says why). The line shows what
  this die does, including whether a start after a cleared flag sets it again;
- `CRC|PACE` (not judged): CRCDATAIN written four times in a row with nothing between (no NOP) over the 4 KiB,
  against the software - the erratum the driver's NOP is for (DS80000760M 1.7.1, revisions A-F) says such writes may
  corrupt the CRC; `same` or `differs (erratum 1.7.1)`;
- `CRC|CALC`: `calcCrc<crc16/crc32>`, the one-shot path of NVMCTRL's records and smart_hive's CAN frames (seed all
  ones, CRCBUSY cleared before the read) on "123456789" and the 4 KiB;
- `CRC|WIDE`: `calcCrc<crc16/crc32>` over 16- and 32-bit CRCDATAIN beats (one word, the 4 KiB) against the software
  over the same bytes. A wide write keeps the engine busy 2 cycles, a word 4 ("a 32-bit data ... takes four cycles",
  20.6.3.7; CRCDATAIN's (CRCBEAT+1) says 3 - the larger is taken), so each is followed by a DSB and that many NOPs
  (`DmacCrcModes.hpp` `crcDataInPace`, host-tested in `dmac_crc_modes`), which keeps erratum 1.7.1's two writes apart
  too. The byte order of a wide beat is in no sheet: the core's (little endian) is assumed - a `MISMATCH` with
  `CRC|CALC` ok may be that order rather than the pace;
- `CRCBE`: core cycles from SysTick on the 48 MHz processor clock (the Armv6-M DWT has no CYCCNT), the median of 3
  with the two counter reads taken off, of the DMAC (`ImageEngine::compute`: start, bytes, read) and of the software
  with no table, 16 (the default) and 256 entries at 1 .. 4096 B, from RAM and from flash (1 wait state at 48 MHz);
  `CRCBE|BREAK` the first size from which the DMAC is faster at that size and every larger one; `CRCBE|WIDE`
  `calcCrc`'s CRC-32 over the 4 KiB in byte, halfword and word beats - what the pace costs.

The first line names the die revision (DSU.DID): the CRCDATAIN erratum (DS80000760M 1.7.1, two writes in
consecutive instructions, revisions A-F) is why the driver puts a NOP after every CRCDATAIN write on the D21.
`just flash crc_sanitize` then `just log crc_sanitize` for the values (`kvasir_bench.py ub` = 0),
`crc_release_log` for the cycles.

**Expected log** (`crc_sanitize`; `x` = whatever the board gives, every line `ok`):

```
samd21_bench crc on <board>: the DMAC's CRC engine as the image's (Kvasir::DmaCrc::Dmac) vs Kvasir::Crc::Engine, die revision D
CRC|CHECK|CRC-8/SMBUS|software|crc=0x000000f4|software=0x000000f4|check=0x000000f4|ok
...
CRC|CHECK|CRC-16/XMODEM|dmac|crc=0x000031c3|software=0x000031c3|check=0x000031c3|ok
CRC|CHECK|CRC-16/IBM-3740|dmac|crc=0x000029b1|software=0x000029b1|check=0x000029b1|ok
CRC|CHECK|CRC-16/KERMIT|software|crc=0x00002189|software=0x00002189|check=0x00002189|ok
CRC|CHECK|CRC-32/ISO-HDLC|dmac|crc=0xcbf43926|software=0xcbf43926|check=0xcbf43926|ok
...
CRC|SIZES|CRC-32/ISO-HDLC|one engine a size|1..4096 B|busy reads=x|mismatch=0|ok
CRC|SIZES|CRC-32/ISO-HDLC|one engine read after each byte|1..4096 B|busy reads=x|mismatch=0|ok
... (CRC-16/XMODEM, CRC-16/IBM-3740 the same)
CRC|BUSY|after start x|after a write x|1 ms later x|after a written one x|not judged
CRC|PACE|CRC-32/ISO-HDLC|4096 B in stores four in a row|dmac=0x........|software=0x........|x|not judged
CRC|CALC|crc16|check|dmac=0x29b1|software=0x29b1|ok
CRC|CALC|crc32|check|dmac=0xcbf43926|software=0xcbf43926|ok
CRC|CALC|crc16|4KiB|dmac=0x....|software=0x....|ok
CRC|CALC|crc32|4KiB|dmac=0x........|software=0x........|ok
CRC|WIDE|crc16|16-bit beats|one word|4 B|dmac=0x....|software=0x....|ok
CRC|WIDE|crc32|16-bit beats|one word|4 B|dmac=0x........|software=0x........|ok
... (32-bit beats; the 4 KiB in 16- and 32-bit beats)
CRCBE|SysTick|median of 3|measurement overhead x cycles taken off|ram at 0x2000...., flash at 0x....
CRCBE|CRC-32/ISO-HDLC|ram|1 B|sw0=x|sw16=x|sw256=x|dmac=x|jitter=x|crc=0x...|ok
... (12 sizes x CRC-32 / CRC-16 x ram / flash)
CRCBE|BREAK|CRC-32/ISO-HDLC|ram|dmac from: sw0 x B, sw16 x B, sw256 x B
...
CRCBE|WIDE|crc32 calcCrc|ram|4096 B|bytes=x|halfwords=x|words=x|crc=0x........|ok
CRC|DONE|ok=80|fail=0
```

A `MISMATCH` in `CRC|SIZES` or `CRC|CALC` for CRC-16 only (CRC-32 ok) means the engine takes CRC-16's bytes LSB
first after all: then `DmacCrcModes.hpp`'s `dmacComputes` must leave CRC-16 to the software, and NVMCTRL's records
and smart_hive's CAN CRC are not CRC-16/IBM-3740. A CRC-32 `CRC|SIZES` mismatch with `busy reads` > 0 and
`CRC|CALC|crc32` ok means the running register does not read as the datasheet says: `finish()` must end the
generation (CRCBUSY written 1) instead. `busy reads=0` in all six lines means the D21 never showed that path: the
E51 needs its own compare with the software (sam_board_runs.md, the E51 row 134c). Built warning-free (release, release_log, sanitize) on 2026-10-21; not run on
the D21 yet - the ItsyBitsy is on no probe (plans/refactor_analysis/sam_board_runs.md, row 134c). Write the cycles
table here after the run.

## image

**What it shows.** `Kvasir::ImageCheck` (`kvasir/Runtime/ImageCheck.hpp`) on the SAM D21: `IMAGE_CRC` makes the build
write the image's segments and their CRC-32 into a descriptor in flash; `Kvasir::ImageCheck::SamDsu<>`
(chip_atsam_common `ImageCheck.hpp`) lets the Device Service Unit compute the CRC-32 (SAM D21 13.11.3, the PAC1
protection of the DSU lifted once, only while it is set), `Software<>` lets the CPU do it. A software pass, a DSU pass
paced by the Startup list's main-loop hook (one 2 KiB chunk a turn) and a whole DSU pass: all three must equal the
descriptor. `just flash image` then `just log image`.

**Expected log** (`image_sanitize`, then `kvasir_bench.py ub` = 0):

```
samd21_bench image on <board>: DSU CRC32 vs software vs the build's descriptor
image check: 2 segment(s), ... bytes, crc 0x........
IMAGE|software pass|crc=0x........|...µs|ok
image check: pass 1 ok (crc 0x........)
IMAGE|dsu paced pass|crc=0x........|...µs|ok
IMAGE|dsu turns=8
IMAGE|dsu whole pass|crc=0x........|...µs|ok
IMAGE|DONE|ok=3|fail=0
```

Built warning-free on 2026-10-04 (plan 12 of plans/embedded_cpp_ideas); not run on the D21 - no D21 on a probe that
day. The same backend ran on the SAM C21 of psu_hmi the same day: DSU = software = descriptor, 41 880 bytes in
1.9 ms by the DSU against 95.5 ms by the CPU at 48 MHz.

## cancel

**What it shows.** The SAM SERCOM I2C master with `I2CConfig::queueFeatures{.cancel, .deadlines}` (chip_atsam_common
`Sercom_I2CQueued.hpp`, kvasir_devices `BusTypes.hpp`) on SERCOM3, PA22 (SDA) / PA23 (SCL) - the ItsyBitsy's header.
`submitTracked()` gives a `Kvasir::Bus::Ticket`; `cancel(ticket)` of a queued request is `removed` with its callback
(`cancelled`) at once; one with a `deadline` behind a long read completes `timedOut` without going out; a read on the
wire is `stopping` - the SERCOM takes a command only while MB or SB is set (D21 md l.23999), so the interrupt at the
next byte boundary issues NACK + STOP and completes it `cancelled` (a NAK that came first keeps its own result). Every
request gets exactly one callback. Two checks of the driver's interrupt masking (the I2C core's `Bus::MaskDepth`, a depth
count): a callback that runs inside a masked section - `cancel()` removing a queued request, and a request out of time
dropped in `submit()` (or by the handler's deadline sweep when SDA is low) - submits a probe of its own and then reads the
bus's NVIC enable bit (`Kvasir::Nvic::makeRead`): it must read 0 (the inner `submit()` leaves the outer section
masked), and 1 once the outer section has ended. Before the driver had the depth count, the inner `submit()` wrote
ISER there and both read 1 (`FAIL`). The boot report (`Kvasir::Boot::logBoot`) comes first. `just flash cancel` then
`just log cancel`.

**Expected log** (`cancel_sanitize`, then `kvasir_bench.py ub` = 0):

```
samd21_bench cancel on <board>: SERCOM3 I2C with tickets and deadlines
CANCEL|a queued request: removed, cancelled at once|ok
CANCEL|a deadline behind a long read: timedOut (or answered in time)|ok
CANCEL|a read on the wire: stopping -> cancelled or the NAK that came first, one callback|ok
CANCEL|a completed request: tooLate|ok
CANCEL|a callback that submits inside cancel(): the line stays masked, enabled after it|ok
CANCEL|a callback that submits from a deadline drop: the line stays masked, enabled after it|ok
CANCEL|exactly one callback per request|ok
CANCEL|DONE|ok=7|fail=0
```

(after the `boot:` line of `logBoot`). "exactly one callback per request" counts 9 for the 9 requests (slot 0 holds both
long reads).

Built warning-free on 2026-10-04 (plan 23 of plans/embedded_cpp_ideas); not run - no D21 on a probe. The two masking
checks and the boot report: built warning-free (clang `build`, gcc `build_gcc`) on 2026-10-17 (plans/refactor_analysis
0.1), **built, not run (D25a)** - the red run against the old driver and the green run are owed
(plans/refactor_analysis/sam_board_runs.md). The SERCOM's
I2C interrupt is at level 0, the level SysTick logs from: this bench's log backend keeps one ISR context (levels 1-3
fail the Startup's ISR contract).

**SERCOM3 had no GCLK until plan 3.14** (2026-10-19): `HW::ClockSettings` routes only GCLK_USB, and a SERCOM's CLKCTRL
comes out of every reset with CLKEN = 0 (DS40001882 15.8.3, tables 15-3 and 15-4) - the I2C master ran on a clock
nobody enabled. The SERCOM clock claim found it: the image stopped building with "a peripheral claims a hardware
resource nothing in any Startup list provides: Kvasir::Clocks::ClkSercomCore<3> 48000000 - Kvasir::Sercom::I2C::
I2CBehaviorQueued<...>". `cancel_main.cpp` now has its own `ClockSettings : HW::ClockSettings` that routes generator 0
to `sercom3_core` and provides `ClkSercomCore<3>` at `HW::clockSpeedValue`. Built (clang and gcc), **not run** (D25a).


## hal

**What it shows.** The SDK's HAL vocabulary (`Kvasir_SDK/src/kvasir/Hal/`, plan 3.14) on the SAM D21:
- **The clock claim**: the SERCOM USART (chip_atsam_common `Sercom_Usart.hpp`) claims `Kvasir::Clocks::ClkSercomCore<0>`
  at its config's `clockSpeed`, a mandatory provider (`Hal::ClockTagT<false>`). The main's own `ClockSettings :
  HW::ClockSettings` routes generator 0 (48 MHz) to GCLK_SERCOM0_CORE and provides `ClkSercomCore<0>` at
  `HW::clockSpeedValue`. This is what every SAM firmware writes since 3.14: without the `Provides` line, or with another
  rate, the image does not build. `Hal::hzOf` reads the rate back, and it is logged.
- **Owners and DMA channels**: the USART provides `Hal::Owns<Regs>` (SERCOM0's base address, the same key for its
  I2C/SPI/USART views), the DmaBase provides `Hal::Owns` of the DMAC and `Hal::DmaChannel<DMAC, 0>`, and the USART
  claims channel 0 (`Kvasir::DMAC::Claims`).
- **The UART as a byte stream**: `sendAll()` / `receiveFor()` take any family's UART by `Hal::Uart::ByteSink` /
  `ByteSource` (a `static_assert` says the SAM one is both). The USART's `send(span)` takes all of a span while nothing
  is in flight (no copy: the bytes stay valid until `txIdle()`), `txIdle()` is the DMA descriptor done plus INTFLAG.TXC
  (26.6.2.5), and `receive(optional<byte>&)` pops the interrupt's queue (nullopt = a frame error).
- The boot report (`Kvasir::Boot::logBoot`) comes first.

**Wiring**: SERCOM0 TX on PA10 (PAD[2]) and RX on PA11 (PAD[3]), function C (DS40001882 table 7-1). The loopback check
needs a jumper PA10 -> PA11. Which ItsyBitsy header pins those are: Adafruit's pinout (D1 / D0), **not checked here** -
check before fitting the jumper.

**Expected log** (`hal_sanitize`, then `kvasir_bench.py ub` = 0):

```
boot: ... reset cause: ...
samd21_bench hal on <board>: SERCOM0 USART on PA10/PA11 through Hal::Uart, DMA channel 0
HAL|GCLK_SERCOM0_CORE 48000000 Hz provided, the USART claims 48000000 Hz
HAL|the USART claims the rate the clock settings provide|ok
HAL|SERCOM0 and the DMAC owned, channel 0 provided by the DmaBase and claimed by the USART|ok
HAL|ByteSink: the frame taken, txIdle() once INTFLAG.TXC says it is out|ok
HAL|loopback: 8 of 8 bytes back, 0 marks
HAL|ByteSource: the frame back over the PA10 -> PA11 jumper, byte for byte|ok
HAL|an empty send takes nothing|ok
HAL|DONE|ok=5|fail=0
```

Without the jumper the loopback line says `0 of 8 bytes back` and that check fails (`ok=5|fail=1`). Built warning-free
on 2026-10-19 (clang `build`, gcc `build_gcc`); **built, not run** - no D21 on a probe (D25a,
plans/refactor_analysis/sam_board_runs.md).

## usart

**What it shows.** The SERCOM USART's receive interrupt (chip_atsam_common `Sercom_Usart.hpp`, the interrupt-mode
behaviour a config with an RX pin gets) and its entries with nothing to do: an interrupt that finds neither ERROR nor
RXC set (a spurious or late one) is **counted**, `Uart::spuriousInterrupts()`, and the run goes on - an environmental
event, class E of Kvasir_SDK `Runtime/Check.hpp`'s error classes, not a programming error; it used to `assert(false)`.
Only ERROR and RXC are enabled, and reading DATA clears RXC (SAM D21 DS 26.8.7), so there is nothing to clear. The
example sends a frame over the PA10 -> PA11 jumper (`hal`'s wiring), then pends SERCOM0's interrupt three times by
hand (`Nvic::makeSetPending`): three entries without a flag, three counted, and a second frame still comes back.

And the transmit's recovery (`UartBehavior<Config, Clock, Dma, ...>`: the clock is a template argument): a transmit
that never finishes - the SERCOM or the DMAC reset or disabled under it - is given up after `txTimeout(n)` (twice its
time on the wire plus 1 ms, on the clock): the channel stopped and the bytes the caller's again, the SERCOM set up again
when CTRLA.ENABLE reads 0 (a SWRST "resets all registers ... and the peripheral is disabled", DS40001882L 26.6.2.2),
the DMAC when it is off; `operationState()` says `failed` until the next `send()`, `txTimeouts()` counts. Before, the
transfer stayed `ongoing` and `send()` returned 0 for ever. The example resets SERCOM0 right after a 32-byte send
starts: given up within 50 ms, failed once, and the next frame comes back over the jumper.

**Expected log** (`usart_sanitize`, then `kvasir_bench.py ub` = 0):

```
boot: ... reset cause: ...
samd21_bench usart on <board>: SERCOM0 USART on PA10/PA11, receive interrupt
USART|no entry without a flag so far|ok
USART|loopback: 6 of 6 bytes back, 0 marks
USART|a frame over the PA10 -> PA11 jumper, byte for byte|ok
USART|spurious interrupts: 3
USART|three entries with nothing to do: counted, no panic|ok
USART|loopback: 6 of 6 bytes back, 0 marks
USART|the receive path works on after them|ok
USART|a 32-byte send starts|ok
USART|tx timeout 6555 us, given up: true, state failed: true, tx timeouts 1
USART|a transfer under a SERCOM reset: given up after its timeout, failed once|ok
USART|loopback: 6 of 6 bytes back, 0 marks
USART|the SERCOM set up again: the next frame byte for byte|ok
USART|DONE|ok=7|fail=0
```

Without the jumper the three loopback checks fail (`ok=4|fail=3`); the count still says 3, the timeout still comes. **Built, not run** - no D21 on a
probe (D25a, plans/refactor_analysis/sam_board_runs.md).

## write_only

**What it shows.** The two kinds of write-only field svd_converter classifies since plan 10 of
plans/embedded_cpp_ideas (the write-only guard; chip_atsamd21's chip.cmake converts with `WRITE_ONLY_GUARD error`):
- **A strobe**: TC3 `CTRLA.SWRST` is `oneToSet` in both D21 SVDs ("Writing a '0' to this bit has no effect",
  DS40001882L §30.8.1 md l.27031). It reads 1 while the reset runs (l.27039-27040), and a field write of CTRLA used to
  read it and write that 1 back; now the same write (`write(MODEValC::count16), set(enable)`) writes SWRST 0. The
  converter's report before the SVD edit: `svd_converter: chip.svd: TC3.COUNT16.CTRLA.SWRST (bit 0) is write-only
  with no write identity: a write of ENABLE, MODE, ... reads the register and writes SWRST back as read`.
- **A register with no readable field**: EVSYS `CTRL` (SWRST, GCLKREQ, both write-only) is
  `Register::Mode<{.writeOnlyRegister = true}, CTRL>` now: `set(Ev::CTRL::gclkreq)` is one store, no read. The release listing of
  `main`: `ldr r0, =0x42000400; movs r1, #0x10; strb r1, [r0]` (EVSYS at 0x42000400, md l.2774; GCLKREQ bit 4).
- TC3 needs its APB clock (PM APBCMASK bit 11, §16.8.10 md l.6575) and generic clock (GCLK CLKCTRL ID 27, TCC2_TC3):
  chip_atsamd21 `PM::enable<>` takes TC3-TC5 since this example.

**Expected log** (`write_only_sanitize`, then `kvasir_bench.py ub` = 0):

```
samd21_bench write_only on <board>
WRITEONLY|CHECK|TC3 software reset synchronised|ok
WRITEONLY|CHECK|TC3 enable synchronised|ok
TC3 CTRLA after configure: 0x0002
WRITEONLY|CHECK|TC3 CTRLA = COUNT16 | ENABLE, SWRST 0|ok
EVSYS CTRL.GCLKREQ set with one store
WRITEONLY|DONE|ok=3|fail=0
```

Built warning-free on 2026-10-04; not run - no D21 on a probe.

## gates

**What it shows.** The SAM clock gates as the block-gate table has them (chip_atsamd21 `chip/Blocks.hpp` over
chip_atsam_common `ClockGate.hpp`, the SDK's `kvasir/Hal/Block.hpp`): each row a generated PM mask field.
- **`PM::isEnabled<Base>()`** reads every mask bit of a block back: TC3 (opened by the listed `TcUser`), the EIC and
  the DMAC (open out of reset: AHBMASK, APBAMASK and APBBMASK reset to 0x7F, DS40001882L 16.8.7-16.8.9; the DMAC with
  both of its gates, AHBMASK bit 5 and APBBMASK bit 4) and, on the G18A, the USB with both of its gates (AHBMASK bit 6, APBBMASK bit 5, 16.8.7, 16.8.9; the G18A's PM fields come from
  `make_g18a_svd.py`).
- **`PM::disable<TC3>`** clears APBCMASK bit 11 (16.8.10), and `isEnabled` says so; `enable<>` sets it again.
- **The gate check**: `TcUser` writes TC3 in its periphery step and lists `PM::enable<TC3>` in its powerClockEnable.
  Without that line the image does not build: "a peripheral claims a hardware resource nothing in any Startup list
  provides: ... a peripheral writes a block that no listed powerClockEnable opens". There is no switch to turn the
  check off. The `static_assert`s show the derived claim and provide (gate id 0x20 * 8 + 11).

**Expected log** (`gates_sanitize` on the ItsyBitsy, a G18A, then `kvasir_bench.py ub` = 0):

```
samd21_bench gates on <board>
GATES|CHECK|TC3 clocked: TcUser's listed PM::enable|ok
GATES|CHECK|EIC and DMAC clocked out of reset|ok
GATES|CHECK|USB: both of its gates (AHBMASK.USB, APBBMASK.USB) set|ok
GATES|CHECK|PM::disable<TC3> clears APBCMASK.TC3|ok
GATES|CHECK|PM::enable<TC3> sets it again|ok
GATES|DONE|ok=5|fail=0
```

Build-checked (syntax, G18A) on 2026-10-19; not run - run owed: ItsyBitsy on no probe (D25a).

## clean_start

**What it shows.** An image a bootloader jumps into (uf2-samdx1's `check_start_application`: MSP from word 0,
`bx` to word 1, no reset) or that jumps into itself. Each step leaves one piece of state behind and jumps; the
start after it checks from `main`:

- `Kvasir::Startup::Sam::restartIfNotFromReset()` (chip_atsam_common `StartUp.hpp`, FirstInitStep, since
  2026-10-10): this image sits at flash address 0, so no bootloader is in front of it and a start that is no reset
  is a jump. Such a start finds every peripheral as the run before left it, and on the D21 a write to an
  enable-protected register of an enabled peripheral is a HardFault (DS40001882 11.7) - so the start resets the chip
  once (SysResetReq: everything but the RTC, the 32 kHz sources and WRTLOCKed GCLKs, Table 16-2), and the next start
  answers `restartedAfterJump()`. Every check below runs after that restart (`restarted=true`);
- the naked reset entry and `Detail::cleanCore()` (Kvasir_SDK `StartUp.hpp`): SysTick stopped, PendSV / SysTick
  pending cleared, CONTROL = 0 and MSP from the vector table before any compiled instruction;
- `Kvasir::Startup::Sam::StartTraits::parkMainClock()` (chip_atsamd21 `Start.hpp`, from FirstInitStep): every jump here leaves GCLK0 on
  the DFLL48M, which this board's clock tree (the Tree's `dfllUsbRecovery`) rewrites. The start reads GENCTRL0's
  source, sets ONDEMAND on it (DS40001882 15.6.2.6), moves GCLK0 to OSC8M and only then lets the tree run;
  (both run in the jumped start before the restart, and stay for an image behind a bootloader, which cannot restart);
- a jump is told from a reset by IRQ 26's (PTC, unused here) NVIC priority (every reset sets it to 0), or by
  `restartedAfterJump()`.

Steps: 0 SysTick running with TICKINT and a 100-cycle reload, PRIMASK clear; 1 PendSV pending; 2 CONTROL.SPSEL = 1;
3 PRIMASK set, IRQ 26 enabled and pending. `just flash clean_start` then `just log clean_start`.

**Expected log** (`clean_start_sanitize`, then `kvasir_bench.py ub` = 0):

```
samd21_bench clean_start on <board>: 4 steps, each a jump into the reset vector
SAMCLEAN|STEP|0|SysTick running, PRIMASK clear -> jump
SAMCLEAN|CHECK|0|SysTick running, PRIMASK clear|reached main|restarted=true CONTROL=0x0 GCLK0 source before 0x7 now 0x7|ok
...
SAMCLEAN|CHECK|3|PRIMASK, IRQ 26 pending|reached main|restarted=true CONTROL=0x0 GCLK0 source before 0x7 now 0x7|ok
SAMCLEAN|DONE|ok=4|failed=0
```

Built warning-free (clang and gcc) on 2026-10-09; not run on a D21 yet (no probe on the ItsyBitsy). The
parkMainClock path itself ran that day on water_mix's D21 (network J-Link): five JLinkExe jumps into the reset
vector (`h`, `wreg MSP`, `SetPC ResetISR`, `g`) with GENCTRL0 = 0x00210700 (SRC 7, the DFLL) each time - **but that
reading was wrong** (2026-10-10): parkMainClock waited for ever for OSC8MRDY (OSC8M is on demand and nobody
requested it), the watchdog reset the chip ~2 s later, and the "start" seen was that reset. With the ONDEMAND fix the
jumped start then hard-faulted in the SPI's PeripheryInit (SERCOM3.BAUD, enable-protected, SERCOM still enabled).
With the restart: 10 jumps, each followed by one SysResetReq (`restartMark` = "DSRK", RCAUSE SYST) and 32 s without
another reset, 0 UB.

## nvm_errors

**What it shows.** The SAM NVM driver's results (`Kvasir::Nvm::Result`, chip_atsam_common `NVMCTRL.hpp` /
`NvmResult.hpp`): every command waits for READY within a datasheet bound, clears the error flags, runs, and returns
`lock` / `program` / `nvm` / `timeout`, and every page write is read back (`verify`). Each refusal the D21 can be made
to give on purpose is made once, on the last row of the G18A's 256 KB (lock region 15), and the run logs what STATUS
and INTFLAG held right after the command and how many polls READY stayed low:

- 0 `base`: erase + one page + read-back, no error;
- 1 `bad_key`: PBC with CMDEX 0x5A, 2 `invalid`: CMD 0x03 - PROGE (DS40001882L 22.8.1, 22.8.7);
- 3 `busy`: ER, then PBC at once - PROGE ("also set if a previously written command is not completed yet"; water_mix's
  G17L rev G) or no error, the write waiting the erase out (the ItsyBitsy's G18A rev D, 2026-10-30): either passes, the
  line names which; the erase completes in both;
- 4 `lock_erase`, 5 `lock_write`: the region locked with Lock Region (CMD 0x40, 22.6.3; gone at the next reset) - an
  erase must give LOCKE and leave the row as it was (22.6.4.5); the write is what the datasheet does not spell out;
- 6 `no_erase`: a page written over without its erase, one word asking for 0 -> 1 - no flag, only the read-back sees
  it;
- 7 `recover`: `Flash::CellEeprom<CellStore<Nvm::Region<...>>, Clock>` (Kvasir_SDK `CellStore.hpp`, listed in the
  Startup list) on the two rows below, locked: the first write is refused and stays pending, `turn()` tries again
  after 1 s, Unlock Region at 2.5 s, the retry at 3 s gets it in; loaded back after a `forget()`.
- 8 `overlaps_image`: a CellStore over `Nvm::Region<0, 2>`, the image's own first rows - refused with
  `CellError::overlapsImage` before the controller sees a command (`Hal::FlashRegionBase::outsideImage()` against
  `_LINKER_image_end_flash_`, Kvasir_SDK `Hal/Flash.hpp`), the rows' first words unchanged.

Not BOOTPROT: that needs a user-row write and a reset and makes the next J-Link flash fail. The run reads the user
row's EEPROM field first (Table 10-7): an EEPROM section would make the last rows ignore the lock (22.6.2), so the
cases need EEPROM = 7, else `NVMERR|SKIP`. `just flash nvm_errors` then `just log nvm_errors`.

**Expected log** (`nvm_errors_sanitize`, then `kvasir_bench.py ub` = 0; the READY counts are what the run measures):

```
samd21_bench nvm_errors on <board>: row 0x3ff00, store rows 0x3fd00, LOCK 0xffff, user row EEPROM 7
NVMERR|base|expected none|got none|ok
NVMERR|bad_key|expected program|got program|STATUS 0x0004|INTFLAG 0x03|ready_low_polls=<n>|ok
NVMERR|invalid|expected program|got program|STATUS 0x0004|INTFLAG 0x03|ready_low_polls=<n>|ok
NVMERR|busy (waited out)|expected none|got none|STATUS 0x0000|INTFLAG 0x01|ready_low_polls=0|ok   (rev D; rev G: busy (PROGE)|... program ...|STATUS 0x0004|INTFLAG 0x03)
NVMERR|lock region 15: LOCK 0x7fff
NVMERR|lock_erase|expected lock|got lock|ok
NVMERR|lock_write|expected lock|got lock|ok
NVMERR|no_erase|expected verify|got verify|ok
NVMERR|no_erase|bad words 1
cell store: not stored (flash, failure 1, retry in 1000 ms)
cell store: not stored (flash, failure 2, retry in 2000 ms)
cell store: stored after 2 failures
NVMERR|recover|first write refused true|stored after ~3000 ms|failures before 0|loaded back true|ok
cell store: the region overlaps the firmware image - nothing is read or written
NVMERR|overlaps_image|expected overlapsImage|got overlapsImage|ok
NVMERR|DONE|ok=9|fail=0|stale flags 0|STATUS 0x0000|LOCK 0xffff
```

Built warning-free (clang, and gcc for `release_log`/`sanitize`) on 2026-10-09; **not run** (no probe on the
ItsyBitsy). What ran on hardware that day was water_mix's D21 (G17L rev G, network J-Link): 102 RWWEE stores through
the remote with the errata workarounds, 0 NVM errors; a bad key written over the probe gave STATUS 0x0004 / INTFLAG
0x03 and the next store counted it as a stale flag; and **Lock Region does not reach the RWWEE array** - with all 16
main-flash regions locked (LOCK 0x0000) the RWWEE store still went in, so on an RWWEE part the lock cases need main
flash, as here.

## dfll_closed_loop

**What it shows.** `Kvasir::DFLL::enableClosedLoop` (chip_atsamd21 `DFLL.hpp`), the DFLL48M in closed loop, on a board
with no crystal, through the clock tree's `dfllClosedLoop` kind: the main's `DfllClosedLoopClockSettings` is
`Kvasir::Clocks::Sam::Tree<{.cpu = 48 MHz, .kind = Source::dfllClosedLoop, .reference = {.accuracyPpm = 19'500}}>`
(chip_atsamd21 `ClockTree.hpp`), which sets up the reference generator and its channel, calls `enableClosedLoop`, then
RWS and generator 0 (DIV 1). Its `Provides` (ClkMain, ProcessorClock at 48 MHz) is what SysTick claims. The other mains
keep the USB recovery of `HW::ClockSettings`.
- **The reference**: OSC8M runs from reset with PRESC = /8, 1 MHz (SYSCTRL OSC8M reset value 0x0382, DS40001882L 17.8.9);
  GCLK generator 1 divides it by 32 (DIVSEL 0, 15.8.4) = **31.25 kHz**, inside f_REF 0.732..33 kHz (Table 37-54), routed
  to GCLK_DFLL48M_REF (channel 0). MUL = 48 MHz / 31.25 kHz = **1536**, exact.
- **The 2 % rule** (note 1 under Table 37-54) is a compile-time check of `enableClosedLoop`: OSC8M at VDD = 3.3 V is
  7.94..8.06 MHz (+-0.75 %) plus TempCo -1.2..+1 % (Table 37-57) = 1.95 %, passed as 19 500 ppm. Over the whole supply
  range (the table's first row, 7.8..8.16 MHz) it would be 2.5 %, not allowed - the ItsyBitsy runs at 3.3 V. OSCULP32K
  (-4.5/+5.5 %, Table 37-56) is outside the rule; OSC32K would need its NVM calibration first.
- **The lock**: `PCLKSR.DFLLLCKF` (17.6.7.1.3), the bit `enableClosedLoop` waited for, and `DFLLVAL` (coarse, fine,
  diff) as they stand.
- **The ratio**: TC3 in COUNT16 counts generator 1 (GCLK channel 27, TCC2_TC3; COUNT through READREQ, 30.8.2) across 1 s
  of SysTick, which counts the 48 MHz CPU clock: 31 250 +- 78 (0.25 %: `enableClosedLoop`'s 2000 ppm plus the reading).
  This proves the loop holds MUL against its own reference, **not** the reference's absolute frequency - the board has
  no better clock; a scope on a GCLK_IO pin would be the absolute check (no pin map in `boards/Generic.hpp` yet).
- `enableClosedLoop`'s waits are unbounded under the default policy: **a silent board (no `boot:` line) means the DFLL
  never locked** - no reference reached GCLK_DFLL48M_REF. Read PCLKSR (0x4000080C) and DFLLVAL (0x40000828) over the
  probe in that state before changing anything.

**Expected log** (`dfll_closed_loop_sanitize`, then `kvasir_bench.py ub` = 0; DFLLVAL as the run reads it):

```
boot: ... reset cause: ...
samd21_bench dfll_closed_loop on <board>: DFLL48M locked to OSC8M/32 (31.25 kHz), MUL 1536
DFLL|PCLKSR|lckf=1|lckc=1|rdy=1
DFLL|CHECK|fine lock (PCLKSR.DFLLLCKF)|ok
DFLL|DFLLVAL|coarse=..|fine=...|diff=...
DFLL|CHECK|TC3 reset and enable synchronised|ok
DFLL|TC3|counted=31250|expected=31250
DFLL|CHECK|TC3 on the reference over 1 s of the 48 MHz SysTick: 31250 +-78|ok
DFLL|DONE|ok=3|fail=0
```

Built warning-free on 2026-10-18 (clang and gcc); not run - no D21 on a probe.

## clock_tree

**What it shows.** `Kvasir::Clocks::Sam::Tree` (chip_atsamd21 `ClockTree.hpp`, the skeleton in chip_atsam_common
`ClockTree.hpp`) with the DFLL48M kinds, one source (`src/clock_tree_main.cpp`), the kind per image
(`SAMD21_BENCH_TREE_KIND`): `clock_tree_open_loop` (`Source::dfllOpenLoop`, `DFLL::enableOpenLoop` on the factory's
coarse value) and `clock_tree_usb_recovery` (`Source::dfllUsbRecovery`, `DFLL::enableUsbRecovery`, generator 0 also
routed to GCLK_USB). The closed-loop kind is `dfll_closed_loop` above; the crystal kind (`xoscFdpll`) needs a crystal
this board does not have (jbc_solder_station_fw runs it).
- **RWS** from the 48 MHz row of Table 37-42 (1 at 2.7-3.63 V). The open loop runs up to 49 MHz (Table 37-52,
  `ClockLimits::D21::DfllOpenLoopMaxHz`), above f_CPU max and above the table's last row: the Tree takes the 48 MHz row
  as every DFLL firmware does.
- **Generator 0** on the DFLL48M with GENDIV.DIV 1 (DIVSEL 0 and DIV 0 or 1 are both undivided, DS40001882L 15.8.4).
- **Provides**: `Hal::Clk<ClkMain, 48 MHz>` and `Startup::ProcessorClock<48 MHz>`, the clock SysTick claims at its
  `clockSpeed`; USB recovery also `Hal::Clk<ClkUsb, 48 MHz>`.
- **The CPU clock**: a `TREE|TICK|n` line every 10 s of SysTick (which counts 48 MHz as 48 MHz). The printer's receive
  times of the ticks over 60 s give the real f_CPU.
- **Refused at compile time** (`-DSAMD21_BENCH_TREE_REFUSE=n` on the main, checked with `-fsyntax-only`): 1 a closed
  loop without `.reference.accuracyPpm` ("needs the reference's accuracy"), 2 one with OSCULP32K's 45 000 ppm
  (Table 37-56; "must be within 2 %"), 3 `.reference.div = 16` (62.5 kHz, above f_REF 33 kHz of Table 37-54).

**Expected log** (`clock_tree_open_loop_sanitize` / `clock_tree_usb_recovery_sanitize`, then `kvasir_bench.py ub` = 0).
Expected, not yet run on hardware; the bands are the data sheet's: open loop 45..49 MHz (Table 37-52), USB recovery
with a host 48 MHz +-0.25 % (32.5.3), without a host as in open loop.

```
boot: ... reset cause: ...
samd21_bench clock_tree on <board>: Tree kind dfllOpenLoop, 48000000 Hz, 1 wait state(s)
TREE|GCLK0|genctrl=0x00210700|gendiv=0x00000100   (2026-10-30 on the ItsyBitsy: bit 21 RUNSTDBY set too)
TREE|CHECK|GENCTRL0.SRC = 7 (DFLL48M, 15.8.4)|ok
TREE|CHECK|GENCTRL0.GENEN|ok
TREE|CHECK|GENDIV0.DIV 0 or 1: undivided (15.8.4)|ok
TREE|RWS|1
TREE|CHECK|NVMCTRL.CTRLB.RWS = the Tree's WaitStates|ok
TREE|PCLKSR|rdy=1|lckf=.|lckc=.
TREE|CHECK|PCLKSR.DFLLRDY|ok
TREE|DONE|ok=5|fail=0
TREE|TICK|1                     (every 10 s; 60 s of ticks against the printer's clock: 45..49 MHz open loop)
```

Built, not run - no D21 on a probe (plans/refactor_analysis/sam_board_runs.md, step 79).

## clock_fallback

**What it shows.** `Kvasir::Clocks::Sam::Tree` of kind `Source::xoscFdpllElseDfll` (chip_atsamd21 `ClockTree.hpp`),
the crystal tree with a fallback, on a board that has no 8 MHz crystal (`src/clock_fallback_main.cpp`):
- **the start in coreClockInit**: XOSC (crystal, STARTUP 15) and the FDPLL96M (DIV 3, LDR 47: 1 MHz x 48), each wait
  bounded at 1 000 000 polls with `OnTimeout::Report` whatever the image's wait policy; on a timeout XOSC and FDPLL are
  turned off again and generator 0 goes to the DFLL48M in open loop (45..49 MHz, DS40001882 Table 37-52). The boot
  line comes some seconds late: the polls run at the 1 MHz the CPU has after a reset (OSC8M / 8).
- **`Tree::onCrystal()`** from the registers (DPLLCTRLA.ENABLE): 0 here. GENCTRL0.SRC 7 (DFLL48M, 15.8.4) and
  DPLLCTRLA.ENABLE / XOSC.ENABLE 0 must agree with it; NVMCTRL.CTRLB.RWS = the Tree's WaitStates (1: the 48 MHz row,
  the worse of the two branches).
- **the CPU clock**: a `FALLBACK|TICK|n` line every 10 s of SysTick; the printer's receive times over 60 s give the
  DFLL's real frequency.

What the run decides: PCLKSR.XOSCRDY "is set when the user-selected start-up time is over" (17.6.2, md l.7123) - the
start-up counter counts OSCULP32K cycles, so on a board without a crystal the first wait may well succeed and only
the FDPLL's (no reference clock) give up. If neither gives up, the core switches to an FDPLL without a reference and
the log stays silent after the jump - the `onCrystal() = 0` check exists for that answer.

**Expected log** (`clock_fallback_sanitize`, then `kvasir_bench.py ub` = 0). Expected, not yet run on hardware:

```
boot: ... reset cause: ...
samd21_bench clock_fallback on <board>: Tree xoscFdpllElseDfll, onCrystal()=false, 1 wait state(s)
FALLBACK|REGS|genctrl0=0x0001070.|src=7|dpllctrla.enable=0|xosc.enable=0
FALLBACK|CHECK|onCrystal() = 0: no 8 MHz crystal on this board, the DFLL48M took over|ok
FALLBACK|CHECK|GENCTRL0.SRC and the XOSC/FDPLL enables agree with onCrystal()|ok
FALLBACK|CHECK|NVMCTRL.CTRLB.RWS = the Tree's WaitStates|ok
FALLBACK|CHECK|PCLKSR.DFLLRDY|ok
FALLBACK|DONE|ok=4|fail=0
FALLBACK|TICK|1                 (every 10 s; 60 s of ticks against the printer's clock: 45..49 MHz)
```

Run 2026-10-30 on the ItsyBitsy: the first run showed both waits passing without a crystal and the core on a
free-running FDPLL at ~31.9 MHz (`onCrystal()=true`, `ok=2|fail=1`). The Tree now counts the FDPLL / 16 on TC3 over a
4 ms SysTick window against OSC8M before it trusts it (chip_atsamd21 `ClockTree.hpp` `Detail::FdpllCheck`); rerun:
the log above, `ok=4|fail=0`, ticks every 10.18 s (~47.2 MHz). The boot line comes >15 s after a reset (the 1 MHz
polls).

## identity

**What it shows.** The chip identity the package states (refactor 3.13): `Kvasir::Chip::part` / `partName`
(chip_atsamd21 `src/chip/Variant.hpp`, an `enum class Part`), from the part's define in
`cmake/variants/<part>.cmake` - `KVASIR_CHIP_ATSAMD21G18A` here (`KVASIR_ATSAMD21_MPU` in CMakeLists.txt), the default
G17L has `KVASIR_CHIP_ATSAMD21G17L` now, both with `KVASIR_CHIP_ATSAMD21` and `KVASIR_CHIP_FAMILY_SAM`; a TU without a
part define is an `#error` in Variant.hpp. Then the silicon: **DSU.DID** read through the field API (DS40001882L
13.13.9): PROCESSOR 0x1, FAMILY 0x0, SERIES 0x01, and DIE / DEVSEL against the part from the errata's Table 1 "SAM D21
Family Silicon Device Identification" (ATSAMD21G18A `0x10010x05`, ATSAMD21G17L `0x10012x96`; x = the die revision,
logged, not judged). The CPU reads the DSU without an unlock (13.11.2.3 "no restrictions when accessing DSU registers
from the CPU"; the PAC only write-protects, 11.6.1), and its APB clock is on at reset (APBBMASK 0x7F, 16.8.9).

**Expected log** (`identity_sanitize` on the ItsyBitsy M0, then `kvasir_bench.py ub` = 0; the board's DID read
2026-10-01 over the probe was 0x10010305, die revision D):

```
IDENT|part=ATSAMD21G18A|macros|G18A=true|G17L=false|ATSAMD21+FAMILY_SAM=true
IDENT|CHECK|KVASIR_CHIP_ATSAMD21G18A exactly on the G18A|ok
IDENT|CHECK|KVASIR_CHIP_ATSAMD21G17L exactly on the G17L|ok
IDENT|CHECK|KVASIR_CHIP_ATSAMD21 and KVASIR_CHIP_FAMILY_SAM set|ok
IDENT|DID|processor=0x1|family=0x0|series=0x01|die=0x0|revision=0x3|devsel=0x05
IDENT|CHECK|DID: a Cortex-M0+ SAM D, series 0x01 (DS40001882L 13.13.9)|ok
IDENT|CHECK|DID.DIE and DID.DEVSEL are Chip::part's (errata Table 1)|ok
IDENT|DONE|ok=5|fail=0
```

Built warning-free on 2026-10-18 (clang); not run - no D21 on a probe (D25a).

## calibration

**What it shows.** `Kvasir::Nvm::calibration()` (refactor 8.1b): chip_atsam_common `NvmCalibration.hpp` reads the
chip's layout trait (chip_atsamd21 `chip/NvmCalibration_Traits.hpp`) - the NVM software calibration area at 0x806020,
SAM D21 DS40001882L 10.3.2 Table 10-8, two word loads through `Kvasir::Memory` - and returns its fields by name
(`adcLinearity` 34:27, `adcBiasCal` 37:35, `osc32kCal` 44:38, `usbTransn` 49:45, `usbTransp` 54:50, `usbTrim` 57:55,
`dfllCoarse` 63:58). Three checks: `DFLL::factoryTrim()` is the COARSE CAL field (MidRange when it reads 0x3F), the USB
pad calibration is TRANSN/TRANSP/TRIM where programmed (an all-ones field gets Zephyr's fallback), and the path the
firmwares had before - `Kvasir::BitField<34, 27>` / `<37, 35>` over the same 8 bytes - gives the same ADC LINEARITY
(the field that straddles the two words) and BIASCAL.

**Expected log** (`calibration_sanitize` on the ItsyBitsy M0, then `kvasir_bench.py ub` = 0; the field values are this
die's own):

```
CAL|FIELDS|adcLinearity=0x..|adcBiasCal=.|osc32kCal=0x..|usbTransn=..|usbTransp=..|usbTrim=.|dfllCoarse=..
CAL|CHECK|DFLL::factoryTrim is DFLL48M COARSE CAL (63:58)|ok
CAL|CHECK|USB padCalibration is TRANSN/TRANSP/TRIM (49:45, 54:50, 57:55)|ok
CAL|WORDS|0x........|0x........|bitfield|linearity=0x..|bias=.
CAL|CHECK|ADC LINEARITY (34:27, two words) and BIASCAL (37:35) equal the BitField path|ok
CAL|DONE|ok=3|fail=0
```

Built warning-free on 2026-10-21 (clang); not run - no D21 on a probe (sam_board_runs.md, step 110).

## dma_handoff

**What it shows.** Kvasir_SDK's `kvasir/Hal/DmaHandoff.hpp`: memory another bus master reads and writes - a DMAC
descriptor, the buffers it copies - is plain memory, owned by one side at a time. `Kvasir::Hal::handToHardware()`
before the register write that starts the channel, `Kvasir::Hal::takeFromHardware()` after the done flag (TCMPL), and
`Kvasir::Hal::loadHardwareField()` for a field the hardware moves (the write-back descriptor's BTCTRL.VALID, which
`DmacDescriptor::isValid()` reads). On the M0+ both barriers are compiler barriers (it completes every access in
program order, Arm AN321 3.5), elsewhere a `dmb`. The example needs no wiring: DMAC channel 0 copies 64 bytes RAM to
RAM, TRIGSRC DISABLE and TRIGACT BEAT, one software trigger (SWTRIGCTRL) a byte until TCMPL (DS40001882L 20.6.2.6,
20.8.8). Three rounds with three patterns, each checked byte for byte after `takeFromHardware()`; then
`stopAndWait()` (which takes the memory back itself).

**Expected log** (`dma_handoff_sanitize`, then `kvasir_bench.py ub` = 0):

```
boot: ... reset cause: ...
samd21_bench dma_handoff on <board>: DMAC channel 0 RAM to RAM, 64 bytes, software triggers
HANDOFF|round 0: complete, <n> software triggers, write-back VALID <0|1>
HANDOFF|the block completed (TCMPL), at least one trigger a byte|ok
HANDOFF|round 0: 64 of 64 bytes as written
HANDOFF|the DMAC's copy, read after takeFromHardware()|ok
... (rounds 1 and 2 the same)
HANDOFF|the channel is off at the end|ok
HANDOFF|DONE|ok=7|fail=0
```

`<n>` is 64 or more (a trigger while one is pending is lost); the write-back VALID is logged, not judged. **Built, not
run** - no D21 on a probe (plans/refactor_analysis/sam_board_runs.md, step 8.10).

## wdt

**What it shows.** The SAM chip runtime contract (refactor 4.5): `Kvasir::Watchdog<Config>`
(chip_atsam_common `Wdt.hpp`, the RP driver's shape: `clockSpeed` = the GCLK_WDT on the D21, `overrunTime`, optional
`gatedFeed`), `Kvasir::Chip::reboot()` (`Reboot.hpp`: announced to the printer, then SYSRESETREQ),
`Kvasir::Chip::debuggerPresent()` (`Debug.hpp`: DSU STATUSB.DBGPRES, "set when a debugger probe is detected ... never
cleared", DS40001882L 13.13.3) and `PM::resetCause()` over the generated RCAUSE fields (`unknown` for no bit or
several). GCLK_WDT is generator 4 = OSCULP32K / 32 = 1.024 kHz (the main's own ClockSettings); 1 s is CONFIG.PER 0x7
(1024 cycles, static_assert). A tour across boots in `.noInit`, each step ending in a reset the next boot checks:

| step | sets off | next boot's reset cause |
|---|---|---|
| 1 | the ungated watchdog, armed by hand, fed 3 s, then not | `wdt` |
| 2 | `Chip::reboot()` | `syst` |
| 3 | a gated watchdog (`gatedFeed`) armed and fed by `Health::Supervisor` only, its one check starved after 1 s | `wdt` (and `Health::logReport()` names the check `beat`) |
| 4 | `Watchdog::trigger()`: a CLEAR value other than 0xA5, "an immediate system reset" (18.6.2.4) | `wdt` expected - **unchecked**: the datasheet does not say which RCAUSE bit such a reset sets; the run answers it |

The two watchdogs are not Startup entries: an image lists one watchdog (`WatchdogTag`), and the tour needs both. No
ALWAYSON step: only a power-on clears it.

**Expected log** (`wdt_sanitize`, then `kvasir_bench.py ub` = 0):

```
boot: samd21_bench(...) reset cause: syst
WDT|DEBUGGER|present=true|functor=true
WDT|SETTING|ungated PER=7|Timeout=1000ms|gated PER=7|Timeout=1000ms|alwaysOn=false
WDT|START|reset cause syst: the tour starts (4 steps)
WDT|STEP|1|the ungated watchdog, fed 3 s, then not|expecting wdt
boot: samd21_bench(...) reset cause: wdt
WDT|CHECK|the ungated watchdog, fed 3 s, then not|ok
WDT|STEP|2|Chip::reboot()|expecting syst
...
WDT|DONE|ok=4|fail=0
```

Built warning-free (clang, 2026-10-19); not run - no D21 on a probe (D25a), the run is owed
(plans/refactor_analysis/sam_board_runs.md, step 63).

## pins

**What it shows.** chip_atsam_common `Io.hpp` builds every pin action from the chip's generated PORT registers
(`Sam::PortGroup<Port>` in chip/Io.hpp): DIRCLR/DIRSET/OUTCLR/OUTSET/OUTTGL are one-to-clear/-set/-toggle in the SVD
("Writing a '0' to a bit has no effect", DS40001882L 23.8.2-23.8.8), so a pin's set, clear or toggle is one store and
two pins of one port in one `apply()` are one store; IN is read through the pin's bit as a bool. Pin ownership: the
PINCFG.PMUXEN write of a pin's configuration in a Startup list provides `Io::PinResource<port, pin>`, so

- the LED (`HW::LedPinConfig`), PA06 (output) and PA02 (pulled-up input) in two entries build, and an entry that only
  claims PA02 (`Io::PinClaims<PinIn>`) builds too;
- `-DSAMD21_BENCH_PIN_FAIL=1` on `pins_main.cpp`'s compile command adds a second entry that configures the LED (PA17)
  again, and the build fails naming the pin and both entries.

One level per pin and list: one `apply()` - and one Startup phase, every entry's `initStepPinConfig` - goes out
highest address first, so `makeOutput(pin)` (OUTCLR, +0x14) with `set(pin)` (OUTSET, +0x18) in one list left the pin
LOW. chip_atsam_common `RegisterSeam.hpp` makes each group's DIR and OUT a `Register::SharedState`, and `apply()`
refuses two of their registers on one pin in one step, naming the pin and the fix. PA07 is `makeOutputInitHigh` in
`Pins` and must read 1 from the first round on (nothing else drives it);

- `-DSAMD21_BENCH_PIN_FAIL=2` gives PA07 as `makeOutput(PA07), set(PA07)` instead, and the build fails: "two writes in
  one step reach the same bits of one hardware state through two registers, bit 7 of register 0x41004418 and bit 7 of
  register 0x41004414: ... SAM PORT PA7, its level: ... Give it once: makeOutputInitHigh(pin) for high, makeOutput(pin)
  for low ...". The same cases, each with its message, are ctest `port_levels_must_fail_1..7` in chip_atsamd21
  tests/conformance.

Every second: PA06 set, cleared, toggled, each read back through IN (an output pad with INEN reads its own level), and
PA02's pull-up read as 1 with nothing attached (OUT = 1 selects pull-up, DS40001882L Table 23-2).

**Expected log** (built, not run: no D21 on a probe; owed in plans/refactor_analysis/sam_board_runs.md, step 138):

```
samd21_bench pins on generic ATSAMD21G18A
PINS|CHECK|PA07 makeOutputInitHigh: IN reads 1|ok
PINS|CHECK|PA06 set: IN reads 1|ok
PINS|CHECK|PA06 cleared: IN reads 0|ok
PINS|CHECK|PA06 toggled: IN reads 1|ok
PINS|CHECK|PA02 pulled up: IN reads 1|ok
PINS|DONE|ok=5|fail=0
```

## register_forms

**What it shows.** Two forms of the register layer the SAM chip package uses, on silicon, no wiring.

- `Kvasir::Register::fromReset<R>(literal writes of R's fields)`: one store, no read, every bit no action names at
  R's reset value. chip_atsam_common `EIC.hpp` writes each EXTINT line's SENSEn/FILTENn (CONFIGn) and EXTINTEOn
  (EVCTRL) so, which makes the lines of one register from several Startup entries one store in Startup's merged init
  step. Two lines share CONFIG0 - line A PA02 = EXTINT2 (both edges, filtered, event output on), line B PA06 = EXTINT6
  (rising, no filter) - and after Startup CONFIG0 must read exactly their nibbles (0x01000b00), CONFIG1 0, EVCTRL
  exactly EXTINTEO2 (0x4). Then the contrast at run time: lines 0 and 7 (no entry owns them) get nibbles written, the
  two lines' writes are repeated as a plain `apply()` - a read-modify-write, lines 0/7 stay (0x11000b0a) - and once
  more under `fromReset<CONFIG0>`, which drops them (0x01000b00 again). CONFIGn is Write-Protected only (PAC), not
  enable-protected (DS40001882L 21.8.10), so it is written with the EIC on. Both lines still count their own edges
  afterwards, made by the pins' pulls (PORT.OUT picks the pull direction, Table 23-2): 20 toggles each, A both edges
  (20), B rising (10).
- `Kvasir::Memory::loadPlain<T>(address)`: an aligned, non-volatile load of memory that never changes. The serial
  number's four words (DS40001882L 10.3.3: 0x0080A00C, 0x0080A040/44/48) read with it, with the volatile
  `Memory::load`, and through `Kvasir::serialNumber()` (built on loadPlain) must agree, and be neither all zeros nor
  all ones; `Kvasir::serialNumberString()` (every chip's form, SDK `Util/HexString.hpp`) is its 32 upper-case hex digits.

`-DSAMD21_BENCH_FROM_RESET_FAIL=1` on `register_forms_main.cpp`'s compile command adds a `fromReset<CONFIG0>` write
next to a plain write of CONFIG0 in one `apply()`, and the build fails: "a Register::fromReset write and a plain write
of the same register in one step ..." (checked with clang and arm-gcc, 2026-10-24).

**Expected log** (built warning-free in all four variants with clang, arm-gcc `-fsyntax-only`, 2026-10-24; not run -
no D21 on a probe; owed in plans/refactor_analysis/sam_board_runs.md, step 138; the serial words differ per chip):

```
samd21_bench register_forms on generic ATSAMD21G18A
REGFORMS|EIC|startup|CONFIG0=0x01000b00|CONFIG1=0x00000000|EVCTRL=0x00000004
REGFORMS|CHECK|CONFIG0 after Startup: lines 2 and 6 only, the rest at reset|ok
REGFORMS|CHECK|CONFIG1 after Startup: at reset (no line there)|ok
REGFORMS|CHECK|EVCTRL after Startup: EXTINTEO2 only|ok
REGFORMS|CHECK|lines 0 and 7 written beside them|ok
REGFORMS|EIC|plain|CONFIG0=0x11000b0a
REGFORMS|CHECK|plain write of lines 2 and 6: lines 0 and 7 kept (RMW)|ok
REGFORMS|EIC|fromReset|CONFIG0=0x01000b00
REGFORMS|CHECK|fromReset write of lines 2 and 6: lines 0 and 7 back at reset|ok
REGFORMS|EIC|edges|A=20/20|B=10/10
REGFORMS|CHECK|EXTINT2 counts both edges, EXTINT6 rising ones|ok
REGFORMS|SERIAL|0x........|0x........|0x........|0x........
REGFORMS|CHECK|serial number: loadPlain equals the volatile Memory::load, word by word|ok
REGFORMS|CHECK|Kvasir::serialNumber(): the four words in memory byte order|ok
REGFORMS|CHECK|Kvasir::serialNumberString(): 32 upper-case hex digits, the bytes' order|ok
REGFORMS|CHECK|serial number neither all zeros nor all ones|ok
REGFORMS|DONE|ok=11|fail=0
```

## tone

**What it shows.** `Kvasir::Tcc::Tone` (chip_atsam_common `TccTone.hpp`), a square wave for a passive buzzer, on TCC0
waveform output 7 (PA21, peripheral function F, compare channel CC3), GCLK_TCC0_TCC1 at 48 MHz. No wiring: the pin's
input buffer reads what the pad drives, so the image measures its own tone (rising edges and the share of high samples
over 100 ms): silent from the start; 4 kHz at 50 %; changed while it sounds (the buffer registers) to 1 kHz at 10 %,
200 Hz, above the range (plays 10 kHz at 50 %), 1000 changes back to back; off; a duty of 0; `safeActions` (PORT
writes only) silencing the pin with the TCC still counting, and the next `on()` taking the pin back. Then a 100 ms
beep every second, to be heard with a passive buzzer on PA21.

**Expected log** (not run; the figures within 2 % + 20 Hz and 3 percentage points):

```
samd21_bench tone on generic ATSAMD21G18A
TONE|CHECK|silent from the start|0 Hz|0 %|ok
TONE|CHECK|4 kHz at 50 %|4000 Hz|50 %|ok
TONE|CHECK|changed while sounding|1000 Hz|10 %|ok
TONE|CHECK|the lowest tone|200 Hz|25 %|ok
TONE|CHECK|above the range: clamped|10000 Hz|50 %|ok
TONE|CHECK|after 1000 changes back to back|2000 Hz|30 %|ok
TONE|CHECK|off|0 Hz|0 %|ok
TONE|CHECK|on again|4000 Hz|50 %|ok
TONE|CHECK|a duty of 0|0 Hz|0 %|ok
TONE|CHECK|safeActions, the TCC still counting|0 Hz|0 %|ok
TONE|CHECK|on after safeActions|3000 Hz|40 %|ok
TONE|DONE|ok=11|fail=0
```

## The SAM clock messages (compile time)

**What it shows.** The clock checks of chip_atsamd21 (`chip/ClockLimits.hpp`, `ClockTree.hpp`, `Dpll.hpp`) print their
numbers when they fail: chip_atsam_common `ClockSolver.hpp`'s generators (`WaitStateText`, `RangeText`, `NotFoundText`)
build a `Kvasir::Diagnostic::Text` through `KVASIR_STATIC_ASSERT`, so the message is only built for a failing assert
(no compile cost for the ones that hold). `-DSAMD21_BENCH_CLOCK_TOO_FAST` on the compile command of any main
(`src/HWConfig.hpp` asks for the wait states of 49 MHz, past the table) makes it fail on purpose, with `-fsyntax-only`:

```
clang: error: static assertion failed due to requirement 'check': flash wait states: no count for 49000000 Hz at 2.7 V
       and above in SAM D21 Table 37-42
gcc:   error: static assertion failed: flash wait states: no count for 49000000 Hz at 2.7 V and above in SAM D21
       Table 37-42
```

The other messages (a hand-written RWS too low, an FDPLL reference or DCO out of range, no FDPLL setting) are pinned
by chip_atsam_common's `clock_solver` test and its `must_fail_*` ctests. No image is built with the define.

## License

MIT, see [LICENSE](LICENSE).
