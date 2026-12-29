import struct
import unittest
import zlib

from flasher import build_packet, firmware_packets, check_image, SLOT_B_START, SLOT_B_SIZE
from make_meta import create_metadata, SLOT_A_START


def image_for(origin, size):
    return struct.pack("<II", 0x2000C000, origin + 9) + bytes(size - 8)


class ProtocolTests(unittest.TestCase):
    def test_packet_crc_and_length(self):
        packet = build_packet(2, b"abc")
        self.assertEqual(packet[:2], b"\xAA\x55")
        self.assertEqual(packet[2:5], b"\x02\x03\x00")
        self.assertEqual(struct.unpack("<I", packet[-4:])[0], zlib.crc32(packet[2:-4]))

    def test_chunk_offsets_and_final_short_chunk(self):
        image = image_for(SLOT_B_START, 265)
        packets = list(firmware_packets(image))
        self.assertEqual([cmd for cmd, _ in packets], [1, 2, 2, 3])
        self.assertEqual(struct.unpack_from("<I", packets[1][1])[0], 0)
        self.assertEqual(struct.unpack_from("<I", packets[2][1])[0], 256)
        self.assertEqual(packets[1][1][4:] + packets[2][1][4:], image)

    def test_reject_invalid_images(self):
        for data in (b"", b"12345678", image_for(SLOT_A_START, 16),
                     image_for(SLOT_B_START, SLOT_B_SIZE + 1)):
            with self.assertRaises(ValueError):
                check_image(data, SLOT_B_START, SLOT_B_SIZE)

    def test_factory_metadata(self):
        image = image_for(SLOT_A_START, 16)
        meta = create_metadata(image)
        self.assertEqual(len(meta), 40)
        fields = struct.unpack("<10I", meta)
        self.assertEqual(fields[:5], (0xB00710AD, 0, 16, zlib.crc32(image), 2))
        self.assertEqual(fields[-1], zlib.crc32(meta[:-4]))


if __name__ == "__main__":
    unittest.main()

