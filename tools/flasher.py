import argparse
import struct
import time
import zlib

SLOT_B_START = 0x08023000
SLOT_B_SIZE = 114 * 1024
CHUNK_SIZE = 256
ACK = b"\x06"
NAK = b"\x15"


def check_image(image, start, capacity):
    if not 8 <= len(image) <= capacity:
        raise ValueError("Firmware size is outside the selected slot")
    sp, rv = struct.unpack_from("<II", image)
    if not (0x20000000 < sp <= 0x20010000 and sp % 8 == 0):
        raise ValueError("Invalid application stack pointer")
    if not (rv & 1 and start + 8 <= (rv & ~1) <= start + len(image) - 2):
        raise ValueError("Reset vector does not point into the selected slot")


def build_packet(command, payload=b""):
    if len(payload) > 260:
        raise ValueError("Packet too large")
    frame = struct.pack("<BH", command, len(payload)) + payload
    return b"\xAA\x55" + frame + struct.pack("<I", zlib.crc32(frame))


def firmware_packets(image, trial=False):
    check_image(image, SLOT_B_START, SLOT_B_SIZE)
    yield 1, struct.pack("<II", len(image), zlib.crc32(image)) + (b"\x01" if trial else b"")
    for offset in range(0, len(image), CHUNK_SIZE):
        yield 2, struct.pack("<I", offset) + image[offset:offset + CHUNK_SIZE]
    yield 3, b""


def send_packet(port, command, payload):
    packet = build_packet(command, payload)
    # START and DATA are idempotent. END resets the target after commit.
    attempts = 1 if command == 3 else 3
    for _ in range(attempts):
        port.write(packet)
        port.flush()
        deadline = time.monotonic() + (15 if command in (1, 3) else 2)
        while time.monotonic() < deadline:
            reply = port.read(1)
            if reply == ACK:
                return
            if reply == NAK:
                break
    if command == 3:
        raise RuntimeError("END not acknowledged. Verify which app boots before retrying.")
    raise RuntimeError(f"Command {command} failed. Reset target and restart the update.")


def wait_for_bootloader(port):
    port.reset_input_buffer()
    deadline = time.monotonic() + 30
    received = bytearray()
    print("Reset the board now (waiting up to 30 seconds).")
    while time.monotonic() < deadline:
        port.write(b"U")
        received.extend(port.read(64))
        if b"READY\r\n" in received:
            return
        if b"FACTORY IMAGE REQUIRED" in received:
            raise RuntimeError("Flash a valid factory image and metadata over SWD first.")
        received = received[-128:]
    raise TimeoutError("Bootloader did not respond")


def main():
    parser = argparse.ArgumentParser(description="STM32 UART firmware uploader")
    parser.add_argument("port", nargs="?", help="serial device, e.g. COM10")
    parser.add_argument("--dry-run", action="store_true", help="validate and encode all frames offline")
    parser.add_argument("firmware")
    parser.add_argument("--trial", action="store_true", help="require application confirmation on first boot")
    args = parser.parse_args()
    try:
        with open(args.firmware, "rb") as file:
            image = file.read(SLOT_B_SIZE + 1)
        packets = list(firmware_packets(image, args.trial))
    except (OSError, ValueError) as error:
        parser.exit(2, f"{error}\n")
    if args.dry_run:
        total = sum(len(build_packet(cmd, data)) for cmd, data in packets)
        print(f"{len(packets)} frames, {total} wire bytes, {len(image)} image bytes")
        return
    if not args.port:
        parser.error("a serial port is required for upload")
    try:
        import serial
    except ImportError:
        parser.exit(2, "Install pyserial with python -m pip install -r requirements.txt\n")
    try:
        with serial.Serial(args.port, 115200, timeout=0.1, write_timeout=2) as port:
            wait_for_bootloader(port)
            for command, payload in packets:
                send_packet(port, command, payload)
                if command == 2:
                    offset, = struct.unpack_from("<I", payload)
                    print(f"Sent {offset + len(payload) - 4}/{len(image)}", end="\r")
            print("\nImage committed; verify the Slot B startup message.")
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")
    except KeyboardInterrupt:
        parser.exit(130, "Transfer interrupted. Reset the board and check the active image.\n")


if __name__ == "__main__":
    main()
