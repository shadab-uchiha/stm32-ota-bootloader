# STM32L432KC UART firmware bootloader

A bare-metal C bootloader for the NUCLEO-L432KC. A Python uploader transfers an application over UART; the bootloader checks the image and starts it without an SWD programmer for each update.

**Status:** Original prototype demonstrated UART updates. This revised source adds bounds checks, offset-based packet retries, two metadata copies, image validation and factory fallback. The revised firmware requires a fresh SWD setup and board-level verification; the Python protocol tests can be run on a PC. This is not wireless OTA, signed secure boot or automatic watchdog rollback.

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

If the transfer fails, reset the board and retry. If the updated image is invalid at boot, the bootloader checks and starts Slot A instead. A valid but crashing application is not automatically detected; an IWDG-based pending/confirmed mechanism would be a future improvement.

## UART protocol

USART2 uses PA2 TX (AF7), PA15 RX (AF3), ST-LINK VCP, 115200 baud, 8N1. The bootloader uses the default 4 MHz MSI clock and DWT cycle counter for bounded polling.

Frame: `AA 55 | command (1) | payload length (2 LE) | payload | CRC32 (4 LE)`

CRC32 covers command, length and payload. START contains image size and CRC. DATA contains a 4-byte offset followed by up to 256 bytes. END contains no data. Each successful frame receives ACK (0x06); invalid frames receive NAK (0x15). Repeated DATA at an already-written offset is accepted only when bytes match, so a lost ACK does not duplicate data.

## Build and use

1. Create two STM32CubeIDE STM32L432KC CMSIS projects using the matching startup file and device header (no HAL needed for these application sources).
2. Copy `bootloader/Src/main.c`, `bootloader/Inc/boot_meta.h` and the bootloader linker script into the bootloader project.
3. Build `app/Src/main.c` twice with `app/LinkerScript_SlotA.ld` and `app/LinkerScript.ld` for A and B. Export each as a binary. Use the provided scripts instead of the generated default linker script.
4. Install Python dependencies: `python -m pip install pyserial`.
5. From a freshly erased flash, generate initial factory metadata: `python tools/make_meta.py app_a.bin`.
6. Flash the bootloader at 0x08000000, metadata at 0x08006000, and app A at 0x08006800 using STM32CubeProgrammer. Leave backup metadata page erased.
7. Run `python tools/flasher.py COM10 app_b.bin` and reset the board when prompted.

The app prints which slot is running. The revised frame format is incompatible with the older uploader. Keep matching bootloader and Python versions together.

## Verification checklist

- PC: `cd tools && python -m unittest -v test_protocol.py`.
- Board: boot factory image; update B; reset and verify B.
- Disconnect UART mid-update; reset and verify A.
- Upload multiple times and verify that lost ACK/retry leaves the image unchanged.
- Deliberately corrupt a test image's CRC or reset vector; verify rejection.
- Interrupt power during a metadata write; verify one copy remains usable.
- Repeat on physical hardware before claiming these recovery tests passed.

This prototype uses CRC32 to detect corruption; it does not authenticate a sender or firmware. It uses polling, not DMA. The IWDG and signed firmware verification remain future work.

## Explain it in an interview

The factory application stays in Slot A. The UART uploader sends the new firmware into Slot B in numbered-by-offset chunks. CRC32 checks for corrupted data. The bootloader checks the application's stack pointer and reset handler, then changes VTOR and MSP before jumping. Two metadata pages retain the last valid selection during an update. Factory fallback is not the same as automatic rollback after a crash.

## License

MIT; see [LICENSE](LICENSE). The linker script template retains STMicroelectronics notices.

