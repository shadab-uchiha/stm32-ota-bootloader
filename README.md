# STM32L432KC OTA Bootloader

A fully hand-written Over-The-Air (OTA) firmware update system for the STM32L432KC Nucleo-32 board — built from scratch with no HAL, no RTOS, bare-metal C.

## Features

- **Dual-slot OTA** — Slot A (`0x08006800`) and Slot B (`0x08023000`) live in separate flash regions
- **UART framed protocol** — `flasher.py` pushes new firmware over the ST-LINK Virtual COM port at 115200 baud, no JTAG/SWD programmer needed
- **CRC32 integrity** — Every packet and every image is verified with CRC32 (zlib-compatible) before anything is written
- **Automatic rollback** — IWDG hardware watchdog detects a crashing app within 4 seconds and rolls back to the last confirmed slot after 3 failed attempts
- **Metadata birth certificate** — `make_meta.py` stamps each image with size, CRC, and state (`PENDING` / `CONFIRMED` / `EMPTY`)

## Flash Map

```
0x08000000  bootloader.bin   24 KB   The gatekeeper — decides: stay or jump
0x08006000  meta.bin          40 B   Slot metadata (magic, CRC, state, attempts)
0x08006800  Slot A           114 KB  App v1 (factory / rollback target)
0x08023000  Slot B           116 KB  App v2+ (OTA target)
```

## Project Structure

```
workspace/
├── bootloader/          # STM32CubeIDE project — bare-metal bootloader
│   ├── Inc/
│   │   └── boot_meta.h  # Shared metadata struct and constants
│   └── Src/
│       └── main.c       # UART init, meta validation, jump, OTA receiver, IWDG rollback
├── led_blink/           # STM32CubeIDE project — app factory (App v1 / v2 / v3)
│   └── Src/
│       └── main.c       # Prints banner, blinks LED, confirms slot, kicks IWDG
└── ota_new/             # PC-side tools (Python)
    ├── make_meta.py     # Generates meta.bin from app binary
    └── flasher.py       # Sends firmware over UART using framed packet protocol
```

## Hardware

| Item | Detail |
|------|--------|
| Board | NUCLEO-L432KC (Nucleo-32) |
| MCU | STM32L432KCUx — Cortex-M4, 256 KB Flash, 64 KB SRAM |
| UART | USART2 — PA2 (TX AF7), PA15 (RX AF3) via ST-LINK VCP |
| LED | LD3 — PB3 |
| Clock | 4 MHz MSI default (BRR = 0x0023 for 115200 baud) |

## Quick Start

### 1. Prerequisites

- [STM32CubeIDE](https://www.st.com/en/development-tools/stm32cubeide.html)
- [STM32CubeProgrammer](https://www.st.com/en/development-tools/stm32cubeprog.html)
- Python 3 + `pyserial` (`pip install pyserial`)

### 2. First-time flash (CubeProgrammer needed once)

```bash
# Generate meta.bin from App v1 binary
cd ota_new
python make_meta.py app_v1.bin

# Flash all three in CubeProgrammer:
# bootloader.elf  → 0x08000000
# meta.bin        → 0x08006000
# app_v1.bin      → 0x08006800
```

### 3. OTA update (no programmer!)

```bash
# Build App v2 in led_blink (FLASH ORIGIN = 0x08023000)
# Copy binary to ota_new/app_v2.bin, then:
python flasher.py COM10 app_v2.bin
# Reset the board in CubeProgrammer → watch it OTA in real time!
```

### 4. Expected serial output

**Normal boot:**
```
[BOOT] listening 2s for 'U'...
[BOOT] jumping to app
App v1 running from Slot A
```

**OTA update:**
```
[BOOT] listening 2s for 'U'...
[BOOT] UPDATE MODE
...flasher.py sends packets...
[BOOT] PENDING try 1/3 -> arming IWDG
App v2 running from Slot B (CONFIRMED!)
```

**Broken firmware rollback:**
```
[BOOT] PENDING try 1/3 -> arming IWDG
[BOOT] PENDING try 2/3 -> arming IWDG
[BOOT] PENDING try 3/3 -> arming IWDG
[BOOT] MAX TRIES -> ROLLBACK to Slot A!
[BOOT] jumping to app
App v1 running from Slot A
```

## Protocol (M3)

`flasher.py` uses a simple framed packet format over UART:

```
[0xAA][0x55][CMD:1][LEN:2][PAYLOAD:LEN][CRC32:4]
```

| CMD | Value | Payload |
|-----|-------|---------|
| START | 0x01 | `size:4` + `img_crc:4` |
| DATA  | 0x02 | up to 256 bytes of firmware |
| END   | 0x03 | (empty) — triggers CRC verify + meta write + reboot |

Bootloader replies `0x06` (ACK) or `0x15` (NAK) after each packet.

## Milestones Completed

- [x] **M1** — Flash erase/write driver (bare-metal, no HAL)
- [x] **M2** — Bootloader decision: stay or jump; metadata CRC validation
- [x] **M3** — Framed UART protocol; `flasher.py`; App v2 OTA into Slot B
- [x] **M4** — IWDG watchdog; `SLOT_PENDING` → self-confirm; automatic rollback

## License

MIT
