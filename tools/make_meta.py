import argparse
import struct
import zlib

from flasher import check_image

SLOT_A_START = 0x08006800
SLOT_A_SIZE = 114 * 1024


def create_metadata(image):
    check_image(image, SLOT_A_START, SLOT_A_SIZE)
    fields = (0xB00710AD, 0, len(image), zlib.crc32(image), 2, 0, 0, 0xFF, 0)
    data = struct.pack("<9I", *fields)
    return data + struct.pack("<I", zlib.crc32(data))


def main():
    parser = argparse.ArgumentParser(description="Create initial Slot A metadata")
    parser.add_argument("firmware")
    parser.add_argument("-o", "--output", default="meta.bin")
    args = parser.parse_args()
    with open(args.firmware, "rb") as file:
        data = create_metadata(file.read())
    with open(args.output, "wb") as file:
        file.write(data)
    print(f"Wrote {len(data)} bytes to {args.output}")


if __name__ == "__main__":
    main()

