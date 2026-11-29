import serial, struct, zlib, sys, time

port, fw_path = sys.argv[1], sys.argv[2]
fw = open(fw_path, 'rb').read()
img_crc = zlib.crc32(fw) & 0xFFFFFFFF

def send_pkt(ser, cmd, payload=b''):
    frame = struct.pack('<BH', cmd, len(payload)) + payload
    crc = zlib.crc32(frame) & 0xFFFFFFFF
    pkt = b'\xAA\x55' + frame + struct.pack('<I', crc)
    for attempt in range(3):
        ser.write(pkt)
        r = ser.read(1)
        if r == b'\x06':
            return
    raise RuntimeError(f"Failed/NAK on cmd {cmd}, got {r!r}")

ser = serial.Serial(port, 115200, timeout=2.0)
print("Waiting for bootloader... (Reset board in CubeProgrammer now)")
while True:
    ser.write(b'U')
    if ser.read(1) == b'R':
        break
    time.sleep(0.05)

ser.reset_input_buffer()
print(f"Bootloader ready! Sending {len(fw)} bytes (CRC 0x{img_crc:08X})...")
send_pkt(ser, 0x01, struct.pack('<II', len(fw), img_crc))

for off in range(0, len(fw), 256):
    chunk = fw[off:off+256]
    send_pkt(ser, 0x02, chunk)
    print(f"\rSent {min(off+256, len(fw))}/{len(fw)} bytes", end='', flush=True)

print("\nVerifying & committing...")
send_pkt(ser, 0x03)
print("OTA SUCCESS! Rebooting into App v2...")
time.sleep(2.5)
while True:
    line = ser.readline().decode(errors='ignore').strip()
    if line:
        print(line)