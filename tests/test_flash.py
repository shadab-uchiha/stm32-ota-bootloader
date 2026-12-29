"""Run with python -m unittest discover -s tests (host GCC on PATH)."""
import ctypes as ct
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from flasher import SLOT_B_START as B, SLOT_B_SIZE, firmware_packets
from make_meta import SLOT_A_START as A, create_metadata

ACK, REJECT, ABORT, COMMITTED = range(4)
PRIMARY, BACKUP = 0x08006000, 0x0803F800


def image(base, size):
    return struct.pack("<II", 0x2000C000, base + 9) + bytes((i % 251 for i in range(size - 8)))


class FlashTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        path = Path(os.getenv("COVERAGE_DIR", cls.tmp.name)) / ("model.dll" if os.name == "nt" else "model.so")
        flags = ["-fanalyzer", "--coverage"] if os.getenv("COVERAGE_DIR") else []
        if os.getenv("HOST_SANITIZE"):
            flags += ["-fsanitize=undefined", "-fno-sanitize-recover=all"]
        subprocess.run(["gcc", *flags, "-std=c11", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                        "-Ibootloader/Inc", "tests/flash_model.c", "bootloader/Src/boot_core.c",
                        "bootloader/Src/update.c", "-o", str(path)], cwd=ROOT, check=True)
        cls.lib = ct.CDLL(str(path))
        cls.lib.boot_confirm.restype = ct.c_bool
        cls.lib.model_seed.argtypes = [ct.c_uint32, ct.c_char_p, ct.c_uint]
        cls.lib.model_frame.argtypes = [ct.c_char_p, ct.c_uint16]

    @classmethod
    def tearDownClass(cls):
        if os.name == "nt":
            import _ctypes
            _ctypes.FreeLibrary(cls.lib._handle)
        cls.tmp.cleanup()

    def seed(self, address, data):
        self.lib.model_seed(address, data, len(data))

    def setUp(self):
        self.lib.model_init()
        self.factory = image(A, 16)
        self.meta = create_metadata(self.factory)
        self.seed(A, self.factory)
        self.seed(PRIMARY, self.meta)
        self.assertEqual(self.lib.model_begin(), 1)
        self.packets = list(firmware_packets(image(B, 265)))

    def frame(self, cmd, data):
        return self.lib.model_frame(bytes([cmd, 0, 0]) + data, len(data))

    def transfer(self, packets):
        for cmd, data in packets:
            result = self.frame(cmd, data)
            if result != ACK:
                return result
        return ACK

    def reset_target(self):
        self.lib.model_reset()
        return self.lib.boot_select()

    def test_flash_faults(self):
        self.assertEqual(self.transfer(self.packets), COMMITTED)
        operations = self.lib.model_ops()
        for point in range(operations):
            with self.subTest(failed_operation=point):
                self.setUp()
                self.lib.model_tear()
                self.lib.model_fail(point)
                self.assertEqual(self.transfer(self.packets), ABORT)
                self.assertEqual(self.reset_target(), A)

    def test_trial_commit_interruption(self):
        for point in range(6):  # one metadata page erase and five doublewords
            for confirming in (False, True):
                with self.subTest(point=point, confirming=confirming):
                    self.setUp()
                    self.assertEqual(self.transfer(firmware_packets(image(B, 32), trial=True)), COMMITTED)
                    self.lib.model_reset()
                    if confirming:
                        self.assertEqual(self.lib.boot_select(), B)
                    self.lib.model_fail(self.lib.model_ops() + point)
                    self.lib.model_tear()
                    if confirming:
                        self.assertFalse(self.lib.boot_confirm(B))
                        self.assertEqual(self.reset_target(), A)
                    else:
                        self.assertEqual(self.lib.boot_select(), A)
                        self.assertEqual(self.reset_target(), B)

    def test_packet_boundaries(self):
        for i in range(len(self.packets) + 1):
            self.setUp()
            self.transfer(self.packets[:i])
            self.assertEqual(self.reset_target(), B if i == len(self.packets) else A)

    def test_retries(self):
        start, data, tail, end = self.packets
        for packet in (start, start, data, data):
            self.assertEqual(self.frame(*packet), ACK)
        self.assertEqual(self.frame(*start), REJECT)
        self.assertEqual(self.frame(data[0], data[1][:-1] + b"X"), REJECT)
        self.assertEqual(self.transfer([tail, end]), COMMITTED)

    def test_invalid_packets(self):
        for size in (0, 7, SLOT_B_SIZE + 1):
            self.assertEqual(self.frame(1, struct.pack("<II", size, 0)), REJECT)
        self.assertEqual(self.frame(1, bytes(7)), REJECT)
        self.assertEqual(self.frame(*self.packets[0]), ACK)
        for offset, count in ((0, 0), (0, 7), (8, 8), (1, 8), (0, 257), (0xffffffff, 1)):
            self.assertEqual(self.frame(2, struct.pack("<I", offset) + bytes(count)), REJECT)
        self.assertEqual(self.frame(3, b""), REJECT)

    def test_crc_and_vectors(self):
        for sp, rv, bad_crc in ((0, B + 9, False), (0x20000003, B + 9, False),
                               (0x2000c000, A + 9, False), (0x2000c000, B + 8, False),
                               (0x2000c000, B + 1, False), (0x2000c000, B + 9, True)):
            self.setUp()
            data = struct.pack("<II", sp, rv) + bytes(8)
            start = struct.pack("<II", len(data), zlib.crc32(data) ^ bad_crc)
            self.assertEqual(self.transfer([(1, start), (2, bytes(4) + data), (3, b"")]), ABORT)
            self.assertEqual(self.reset_target(), A)

    def test_corruption(self):
        self.assertEqual(self.transfer(self.packets), COMMITTED)
        self.seed(B + 10, b"X")
        self.assertEqual(self.reset_target(), A)
        self.seed(BACKUP, bytes(4))
        self.assertEqual(self.reset_target(), A)
        self.seed(PRIMARY, bytes(4))
        self.assertEqual(self.reset_target(), 0)

    def test_invalid_factory(self):
        self.seed(A, bytes(8))
        self.assertEqual(self.lib.model_begin(), 0)
        self.assertEqual(self.reset_target(), 0)

    def test_invalid_active_slot(self):
        body = bytearray(self.meta[:-4])
        struct.pack_into("<I", body, 4, 3)
        self.seed(PRIMARY, bytes(body) + struct.pack("<I", zlib.crc32(body)))
        self.assertEqual(self.reset_target(), 0)

    def test_rollover_and_maximum(self):
        body = self.meta[:32] + struct.pack("<I", 0xfffffffe)
        self.seed(PRIMARY, body + struct.pack("<I", zlib.crc32(body)))
        self.assertTrue(self.lib.model_begin())
        self.assertEqual(self.transfer(firmware_packets(image(B, SLOT_B_SIZE))), COMMITTED)
        self.assertEqual(self.reset_target(), B)

    def test_one_trial(self):
        for confirm in (False, True):
            self.setUp()
            self.assertEqual(self.transfer(firmware_packets(image(B, 32), trial=True)), COMMITTED)
            self.assertEqual(self.reset_target(), B)
            self.assertFalse(self.lib.boot_confirm(A))
            if confirm:
                self.assertTrue(self.lib.boot_confirm(B))
            self.assertEqual(self.reset_target(), B if confirm else A)

