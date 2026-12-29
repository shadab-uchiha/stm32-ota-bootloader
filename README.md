# STM32L432KC UART firmware bootloader

A bare-metal C bootloader for the NUCLEO-L432KC. A Python uploader transfers an application over UART; the bootloader checks the image and starts it without an SWD programmer for each update.

The original prototype demonstrated UART updating. The revised bootloader and both sample applications link for Cortex-M4. The PC test suite exercises the same update and boot-selection code against simulated flash. Board validation of this revision is pending.

## Memory layout

| Region | Address | Size |
|---|---|---:|
| Bootloader | `0x08000000` | 24 KB |
| Metadata copy 1 | `0x08006000` | 2 KB |
| Factory app (Slot A) | `0x08006800` | 114 KB |
| Update app (Slot B) | `0x08023000` | 114 KB |
| Metadata copy 2 | `0x0803F800` | 2 KB |

Slot A remains the known factory image. Before erasing Slot B, the bootloader verifies Slot A and records it as active. Metadata is alternated between two flash pages, leaving the previous valid copy intact during a write. A generation number and CRC select the latest readable, valid copy. Power-cut behavior still needs bench testing, including flash ECC behavior.

```mermaid
flowchart TD
  A[Reset] --> B{UART update requested?}
  B -->|Yes| C[Verify factory Slot A]
  C --> D[Mark A active and erase B]
  D --> E[Receive offset-based chunks into B]
  E --> F{Image CRC and vectors valid?}
  F -->|Yes| G[Commit metadata and reset]
  F -->|No| H[Keep factory A active]
  B -->|No| I{Active B valid?}
  I -->|Yes| J[Start B]
  I -->|No| K[Validate and start A]
```

If the transfer fails, reset the board and retry. If the updated image is invalid at boot, the bootloader checks and starts Slot A instead. With opt-in trial updates, B gets one boot attempt. Before jumping, the loader commits TRIED. Another reset before application confirmation selects A. A hung application needs a reset source. The project does not configure a watchdog.

## UART protocol

USART2 uses PA2 TX (AF7), PA15 RX (AF3), ST-LINK VCP, 115200 baud, 8N1. The bootloader uses the default 4 MHz MSI clock and DWT cycle counter for bounded polling.

Frame: `AA 55 | command (1) | payload length (2 LE) | payload | CRC32 (4 LE)`

CRC32 covers command, length and payload. START contains image size and CRC. DATA contains a 4-byte offset followed by up to 256 bytes. END contains no data. Each successful frame receives ACK (0x06); invalid frames receive NAK (0x15). Repeated DATA at an already-written offset is accepted only when bytes match, so a lost ACK does not duplicate data.

## Build and test

Install GNU Make, Arm GNU Toolchain with newlib, and STM32CubeL4 V1.18.2. Put the compiler and binutils on PATH. Use a Cube package directory without spaces. From the repository root:

```sh
make CUBE=/path/to/STM32Cube_FW_L4_V1.18.2
python verify_images.py
python host_tests.py
python tools/make_meta.py build/factory.bin -o build/meta.bin
python tools/flasher.py --dry-run build/update.bin
```

Host checks require Python 3.11, GCC and gcov. CI also builds with pinned ST CMSIS revisions and retains the three ELF, BIN and map files.

For initial SWD provisioning, use the addresses in the table for boot, primary metadata and factory. The backup metadata page starts erased. For UART use, install `python -m pip install -r requirements.txt`, then run `python tools/flasher.py COM10 build/update.bin`. Use `--trial` for an application built with the confirmation API. The sample B calls it after UART and LED initialization.

## Update and recovery

An eight-byte START payload keeps the original activation policy. A nine-byte START appends byte 1 to request a trial. An older loader rejects this extension. Confirmed images retain the existing 40-byte metadata layout. After using trial metadata, provision a known matching loader and factory metadata together before reverting to older firmware.

Metadata consists of ten little-endian 32-bit fields in order: magic, active slot, A size/CRC/state, B size/CRC/state, generation and metadata CRC. The last CRC covers the first 36 bytes. The loader alternates pages, compares generations modulo 2³², then checks vectors and the CRC of exactly the image bytes. Padding in the final doubleword is excluded. Both invalid metadata copies require SWD recovery. CRC32 detects corruption. Firmware authentication requires a separate trust mechanism.

The host model enforces page erasure, doubleword alignment, one program per erase, and write protection of the factory region. Tests interrupt transfers, partially program metadata doublewords, roll the generation counter, and reboot using production selection logic. A host reset clears volatile state. ECC faults, supply voltage, MCU stall timing, actual serial delivery and the assembly handover require board validation.

[Device memory map and flash geometry](https://www.st.com/resource/en/datasheet/stm32l432kc.pdf) · [MIT licence](LICENSE)
