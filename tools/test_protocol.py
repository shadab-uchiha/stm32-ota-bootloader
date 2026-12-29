import struct
import unittest
import zlib

from flasher import (
    ACK,
    NAK,
    SLOT_B_SIZE,
    SLOT_B_START,
    build_packet,
    check_image,
    firmware_packets,
    send_packet,
    wait_for_bootloader,
)
from make_meta import SLOT_A_START, create_metadata


def image_for(origin, size):
    return struct.pack("<II", 0x2000C000, origin + 9) + bytes(size - 8)


class FakeSerial:
    def __init__(self, responses):
        self._responses = list(responses)
        self.written = []
        self.flushed = 0
        self.reset_calls = 0

    def write(self, data):
        self.written.append(data)

    def flush(self):
        self.flushed += 1

    def read(self, _size=1):
        if self._responses:
            return self._responses.pop(0)
        return b""

    def reset_input_buffer(self):
        self.reset_calls += 1


class ProtocolTests(unittest.TestCase):
    def test_packet_crc_and_length(self):
        packet = build_packet(2, b"abc")
        self.assertEqual(packet[:2], b"\xAA\x55")
        self.assertEqual(packet[2:5], b"\x02\x03\x00")
        self.assertEqual(struct.unpack("<I", packet[-4:])[0], zlib.crc32(packet[2:-4]))

    def test_packet_rejects_oversized_payload(self):
        with self.assertRaises(ValueError):
            build_packet(2, bytes(261))

    def test_chunk_offsets_and_final_short_chunk(self):
        image = image_for(SLOT_B_START, 265)
        packets = list(firmware_packets(image))
        self.assertEqual([cmd for cmd, _ in packets], [1, 2, 2, 3])
        self.assertEqual(struct.unpack_from("<I", packets[1][1])[0], 0)
        self.assertEqual(struct.unpack_from("<I", packets[2][1])[0], 256)
        self.assertEqual(packets[1][1][4:] + packets[2][1][4:], image)

    def test_exact_chunk_and_min_size_images(self):
        for size in (10, 256):
            image = image_for(SLOT_B_START, size)
            packets = list(firmware_packets(image))
            self.assertEqual([cmd for cmd, _ in packets], [1, 2, 3])
            self.assertEqual(packets[1][1][4:], image)

    def test_reject_invalid_images(self):
        bad_sp_low = struct.pack("<II", 0x20000000, SLOT_B_START + 9) + bytes(8)
        bad_sp_high = struct.pack("<II", 0x20010008, SLOT_B_START + 9) + bytes(8)
        bad_sp_align = struct.pack("<II", 0x2000C004, SLOT_B_START + 9) + bytes(8)
        bad_thumb_bit = struct.pack("<II", 0x2000C000, SLOT_B_START + 8) + bytes(8)
        for data in (
            b"",
            b"12345678",
            image_for(SLOT_A_START, 16),
            image_for(SLOT_B_START, SLOT_B_SIZE + 1),
            bad_sp_low,
            bad_sp_high,
            bad_sp_align,
            bad_thumb_bit,
        ):
            with self.assertRaises(ValueError):
                check_image(data, SLOT_B_START, SLOT_B_SIZE)

    def test_factory_metadata(self):
        image = image_for(SLOT_A_START, 16)
        meta = create_metadata(image)
        self.assertEqual(len(meta), 40)
        fields = struct.unpack("<10I", meta)
        self.assertEqual(fields[:5], (0xB00710AD, 0, 16, zlib.crc32(image), 2))
        self.assertEqual(fields[-1], zlib.crc32(meta[:-4]))

    def test_send_packet_ack_and_retry_on_nak(self):
        port = FakeSerial([ACK])
        send_packet(port, 2, b"\x00\x00\x00\x00test")
        self.assertEqual(len(port.written), 1)
        self.assertEqual(port.flushed, 1)

        port = FakeSerial([b"\x00", NAK, ACK])
        send_packet(port, 2, b"\x00\x00\x00\x00test")
        self.assertEqual(len(port.written), 2)
        self.assertEqual(port.written[0], port.written[1])

    def test_send_packet_fails_after_three_naks(self):
        port = FakeSerial([NAK, NAK, NAK])
        with self.assertRaises(RuntimeError):
            send_packet(port, 2, b"\x00\x00\x00\x00test")
        self.assertEqual(len(port.written), 3)

    def test_send_end_packet_does_not_retry(self):
        port = FakeSerial([NAK, ACK])
        with self.assertRaises(RuntimeError):
            send_packet(port, 3, b"")
        self.assertEqual(len(port.written), 1)

    def test_wait_for_bootloader_ready_and_split_chunk(self):
        port = FakeSerial([b"REA", b"DY\r\n"])
        wait_for_bootloader(port)
        self.assertEqual(port.reset_calls, 1)
        self.assertTrue(all(w == b"U" for w in port.written))

    def test_wait_for_bootloader_missing_factory_image(self):
        port = FakeSerial([b"FACTORY IMAGE REQUIRED\r\n"])
        with self.assertRaises(RuntimeError):
            wait_for_bootloader(port)


if __name__ == "__main__":
    unittest.main()
