"""Verify linked vectors, initial SP and binary extent from build outputs."""
from pathlib import Path
import struct
import subprocess

images = {'boot': (134217728, 24576), 'factory': (134244352, 116736), 'update': (134361088, 116736)}
for name, (origin, capacity) in images.items():
    image = Path(f"build/{name}.bin").read_bytes()
    sp, reset = struct.unpack_from("<II", image)
    symbols = subprocess.check_output(["arm-none-eabi-nm", "-n", f"build/{name}.elf"], text=True)
    addresses = {parts[-1]:int(parts[0], 16) for line in symbols.splitlines()
                 if len(parts := line.split()) == 3}
    if (addresses["g_pfnVectors"] != origin or sp != addresses["_estack"] or
        sp != 0x2000c000 or (reset & ~1) != addresses["Reset_Handler"] or
        not reset & 1 or not origin + 8 <= reset - 1 < origin + len(image) or
        len(image) > capacity):
        raise SystemExit(f"Invalid {name} memory layout")
    print(f"{name}: vector {origin:#010x}, MSP {sp:#010x}, BIN {len(image)} bytes")
