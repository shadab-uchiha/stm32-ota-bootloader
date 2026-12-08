# STM32L432KC Bare-Metal OTA Bootloader

A bare-metal Over-The-Air (OTA) firmware bootloader for the STM32L432KC Nucleo-32 board.  
**Bare-metal** means the C code writes directly to microcontroller registers without HAL (Hardware Abstraction Layer) or an RTOS (Real-Time Operating System).  
**OTA** here means updating application firmware over a serial UART (Universal Asynchronous Receiver-Transmitter) link instead of using a hardware SWD/JTAG (Serial Wire Debug / Joint Test Action Group) programmer.

> **Current implementation status:** Milestones **M1–M3** are implemented and in this repository (Flash driver, metadata validation, safe application jump, and framed UART OTA update into Slot B). Automatic watchdog rollback (**M4**, using `IWDG` and `SLOT_PENDING`) is not yet implemented in `bootloader/Src/main.c` or `app/Src/main.c`.

---

## System Architecture

The system has two parts: a Python uploader (`tools/flasher.py`) on the PC, and the bootloader + dual-slot flash layout on the STM32L432KC.

```mermaid
flowchart LR
    PC["PC (tools/flasher.py)"] -->|"UART 115200 baud (ST-LINK VCP)"| BL["Bootloader (0x08000000, 24 KB)"]
    BL -->|"Read / Write 40 B struct"| META["Metadata Page (0x08006000, 2 KB)"]
    BL -->|"Factory App"| SLOTA["Slot A (0x08006800, 114 KB)"]
    BL -->|"OTA Target App"| SLOTB["Slot B (0x08023000, 116 KB)"]
    SLOTA -->|"Jump"| APP["Running Application"]
    SLOTB -->|"Jump"| APP
```

---

## Flash Memory Map

STM32L432KC has 256 KB of internal Flash memory, split into 2 KB pages (`0x800` bytes per page):

| Region | Start Address | Size | Purpose |
|---|---|---|---|
| Bootloader | `0x08000000` | 24 KB | Receives firmware over UART, checks metadata, and jumps to the active app |
| Metadata page | `0x08006000` | 2 KB (1 page) | Stores the 40-byte `boot_meta_t` struct (magic number, slot sizes, states, CRC32) |
| Slot A | `0x08006800` | 114 KB | First application slot (used for initial factory firmware via `make_meta.py`) |
| Slot B | `0x08023000` | 116 KB | Second application slot (OTA updates are written here) |

---

## How Booting Works

At power-on or reset, the bootloader runs from `0x08000000`. It listens on `USART2` for about 2 seconds (2,000,000 polling iterations) for the byte `'U'`.

```mermaid
flowchart TD
    RST["Reset / Power-On (0x08000000)"] --> INIT["Init LED (PB3) and USART2 (115200 baud)"]
    INIT --> WAIT{"Wait ~2 s: received 'U'?"}
    WAIT -->|"Yes"| OTA["Enter OTA Update Mode (send 'R')"]
    WAIT -->|"No"| META["Read metadata at 0x08006000"]
    META --> MCHK{"Magic == 0xB00710AD and CRC32 valid?"}
    MCHK -->|"No"| ERR1["Print 'no valid meta' and blink LED slowly"]
    MCHK -->|"Yes"| SLOT["Select Slot A (0x08006800) or Slot B (0x08023000)"]
    SLOT --> SCHK{"Slot state == SLOT_CONFIRMED (0x02)?"}
    SCHK -->|"No"| ERR2["Print 'not confirmed' and blink LED slowly"]
    SCHK -->|"Yes"| VCHK{"Valid MSP (0x20000000-0x20010000) and Reset Vector (bit 0 == 1)?"}
    VCHK -->|"No"| ERR3["Return and blink LED slowly"]
    VCHK -->|"Yes"| JUMP["Safe Jump to Application"]
```

- **Magic number (`0xB00710AD`)**: A fixed 32-bit marker that tells the bootloader the metadata page is not blank or random data.
- **CRC32 (Cyclic Redundancy Check)**: A 32-bit checksum (same polynomial `0xEDB88320` as Python `zlib.crc32`) used to catch corrupted metadata, packets, or flash images.
- **MSP (Main Stack Pointer)**: The first 32-bit word of an ARM Cortex-M vector table. It must point inside the MCU's 64 KB SRAM (`0x20000000` to `0x20010000`).
- **Reset vector**: The second 32-bit word of the vector table (`addr + 4`). Its lowest bit must be `1` because Cortex-M4 executes in Thumb state (the ARM instruction mode used by Cortex-M CPUs).

---

## Safe Application Jump

Before handing control to an application, the bootloader cleans up CPU and interrupt state so the new app starts cleanly:

```mermaid
flowchart LR
    S1["1. Disable interrupts (__disable_irq)"] --> S2["2. Stop SysTick timer (CTRL/LOAD/VAL = 0)"]
    S2 --> S3["3. Clear NVIC enable and pending flags (ICER/ICPR)"]
    S3 --> S4["4. Relocate vector table (SCB->VTOR = app_addr)"]
    S4 --> S5["5. Load app stack pointer (__set_MSP)"]
    S5 --> S6["6. Jump to app Reset_Handler"]
```

1. **Disable interrupts**: Stops any interrupt from firing mid-handoff.
2. **Stop SysTick**: Turns off the Cortex-M system tick timer and clears its reload/value registers.
3. **Clear NVIC**: Writes `0xFFFFFFFF` to all `NVIC->ICER` (Interrupt Clear-Enable) and `NVIC->ICPR` (Interrupt Clear-Pending) registers in the NVIC (Nested Vectored Interrupt Controller).
4. **Set `SCB->VTOR`**: Moves the VTOR (Vector Table Offset Register) to the application's start address, followed by `__DSB()` and `__ISB()` barrier instructions to flush pending writes and the instruction pipeline.
5. **Set MSP**: Loads the application's initial stack pointer from `*(uint32_t *)app_addr`.
6. **Jump**: Calls the function pointer at `*(uint32_t *)(app_addr + 4)`.

---

## OTA Update Sequence

When `tools/flasher.py` runs, it sends `'U'` every 50 ms until the bootloader replies `'R'`. It then transfers the binary in 256-byte chunks into Slot B (`0x08023000`).

```mermaid
sequenceDiagram
    participant PC as PC (tools/flasher.py)
    participant BL as Bootloader (0x08000000)
    participant FL as Flash (Slot B + Metadata)

    loop Every 50 ms until ready
        PC->>BL: 'U'
    end
    BL-->>PC: 'R' (Update mode ready)

    PC->>BL: CMD_START (0x01) [size:4, img_crc:4]
    BL->>FL: Erase Slot B pages (0x08023000..)
    BL-->>PC: ACK (0x06)

    loop Each 256-byte chunk (up to 3 retries on no ACK)
        PC->>BL: CMD_DATA (0x02) [up to 256 bytes]
        BL->>FL: Pad to 8 bytes (0xFF) & write 64-bit dwords
        BL-->>PC: ACK (0x06)
    end

    PC->>BL: CMD_END (0x03) []
    BL->>FL: Compute CRC32 over Slot B image
    alt CRC32 matches img_crc
        BL->>FL: Erase & write Metadata (0x08006000, active_slot=1, CONFIRMED)
        BL-->>PC: ACK (0x06)
        BL->>BL: Wait USART2 TC & NVIC_SystemReset()
    else CRC32 mismatch
        BL-->>PC: NAK (0x15)
    end
```

---

## UART Frame Protocol

Every packet sent by `tools/flasher.py` uses this byte layout:

```text
[0xAA][0x55][CMD:1][LEN:2 little-endian][PAYLOAD:LEN][CRC32:4]
```

- **Sync bytes (`0xAA`, `0x55`)**: Marks the start of a packet.
- **`CMD` (1 byte)**: Command ID (`0x01` = START, `0x02` = DATA, `0x03` = END).
- **`LEN` (2 bytes, little-endian)**: Payload length in bytes (0 to 256). **Little-endian** means the least-significant byte comes first.
- **`PAYLOAD` (`LEN` bytes)**: Command data.
- **`CRC32` (4 bytes, little-endian)**: IEEE 802.3 CRC32 computed over `CMD`, `LEN` (2 bytes), and `PAYLOAD` (`3 + LEN` bytes total).
- **No sequence number**: Packets do not carry a sequence counter.
- **Retries and responses**: The bootloader replies `0x06` (`ACK`, acknowledged) or `0x15` (`NAK`, not acknowledged) after each packet. If `flasher.py` does not receive `0x06`, it retries the packet up to **3 times**.

| Command | Value | Payload | Bootloader Action |
|---|---|---|---|
| `CMD_START` | `0x01` | `total_size` (4 B LE) + `img_crc` (4 B LE) | Validates `0 < size <= 116 KB`, erases Slot B pages |
| `CMD_DATA` | `0x02` | Up to 256 bytes of firmware | Pads to 8-byte boundary with `0xFF`, programs 64-bit double-words into Slot B |
| `CMD_END` | `0x03` | Empty (0 bytes) | Verifies Slot B CRC32, writes metadata (`SLOT_CONFIRMED`), resets MCU |

---

## Repository Structure

```text
stm32-ota-bootloader/
├── bootloader/
│   ├── Inc/
│   │   └── boot_meta.h      # Metadata struct (boot_meta_t) and slot addresses
│   ├── Src/
│   │   └── main.c           # USART2 driver, CRC32, Flash driver, OTA loop, jump_to_app
│   └── LinkerScript.ld      # 24 KB Flash at 0x08000000
├── app/
│   ├── Src/
│   │   └── main.c           # Sample Slot B app (sets SCB->VTOR = 0x08023000, blinks PB3, prints over USART2)
│   └── LinkerScript.ld      # 116 KB Flash at 0x08023000
└── tools/
    ├── make_meta.py         # Builds 40-byte meta.bin for a factory Slot A binary
    └── flasher.py           # Streams a .bin image over UART using the framed protocol
```

---

## Hardware & Pinout

| Item | Detail (from code) |
|---|---|
| MCU / Board | STM32L432KC (NUCLEO-L432KC) |
| System Clock | Default 4 MHz MSI (`USART2->BRR = 0x0023` for 115200 baud) |
| UART | `USART2` — `PA2` (TX, AF7), `PA15` (RX, AF3) via ST-LINK Virtual COM Port |
| Status LED | `PB3` (LD3) — toggles on every `CMD_DATA` packet and blinks slowly on boot error |

---

## Build & Usage

### Prerequisites
- `arm-none-eabi-gcc` / STM32CubeIDE (to compile `bootloader` and `app`)
- STM32CubeProgrammer (for initial flashing over SWD)
- Python 3 with `pyserial` (`pip install pyserial`)

### 1. First-Time Flash (SWD)
Generate `meta.bin` for a Slot A binary (`app_v1.bin` compiled for `0x08006800`), then flash all three images:

```bash
cd tools
python make_meta.py app_v1.bin
```

Flash with STM32CubeProgrammer:
- Bootloader image → `0x08000000`
- `meta.bin` → `0x08006000`
- `app_v1.bin` → `0x08006800`

### 2. OTA Firmware Update (UART)
Build `app/` (linked at `0x08023000` via `app/LinkerScript.ld`) to produce `app_v2.bin`, then run:

```bash
cd tools
python flasher.py COM10 path/to/app_v2.bin
```

Reset the board while `flasher.py` is sending `'U'`. After transfer and verification, the bootloader resets into the Slot B app, which prints:

```text
App v2 running from Slot B (OTA!)
```

---

## Milestones

- [x] **M1** — Bare-metal Flash page erase and double-word write driver
- [x] **M2** — Bootloader metadata validation (magic + CRC32) and safe app jump (`VTOR`, `MSP`, `NVIC` cleanup)
- [x] **M3** — Framed UART protocol (`[0xAA][0x55]`, CRC32, `ACK`/`NAK`), `tools/flasher.py`, and Slot B OTA update
- [ ] **M4 (Planned, not yet in code)** — `IWDG` hardware watchdog, `SLOT_PENDING` boot-attempt tracking, and automatic rollback to Slot A after 3 failed boots

---

## License

This project is licensed under the MIT License — see the [LICENSE](LICENSE) file.
