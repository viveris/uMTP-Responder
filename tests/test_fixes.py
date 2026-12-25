"""Non-regression tests of the fixed bugs."""
import os, signal, struct, time, unittest

from base import MtpTest
from mtp_host import *


class Fixes(MtpTest):

    def test_rename_does_not_replace_a_file(self):
        handle = self.host.upload(self.main, 'source', b'source')[1]
        self.host.upload(self.main, 'target', b'precious')
        self.assertRefused(self.host.rename(handle, 'target'))
        self.assertEqual((self.usb.read('source'), self.usb.read('target')), (b'source', b'precious'))
        self.assertCode(self.host.rename(handle, 'source'), OK)     # Same name

    def test_long_names_are_not_truncated(self):
        # 255 bytes in UTF-8, then 258
        self.assertCode(self.host.upload(self.main, '\u4e2d' * 85, b'first')[0], OK)
        self.assertRefused(self.host.upload(self.main, '\u4e2d' * 86, b'second')[0])
        handle = self.host.upload(self.main, 'short', b'third')[1]
        self.assertRefused(self.host.rename(handle, '\u4e2d' * 86))
        self.assertEqual(self.usb.read('\u4e2d' * 85), b'first')
        self.assertEqual(len(os.listdir(self.usb.path('main'))), 2)

    def test_data_of_a_refused_upload_are_dropped(self):
        victim = self.host.upload(self.main, 'victim', b'precious')[1]
        delete = struct.pack('<IHHIII', 20, COMMAND, 0x100B, 99, victim, 0)
        for size in (0, 100, RD_BUFFER - 13, RD_BUFFER - 12, RD_BUFFER - 11, 500000):
            with self.subTest(size=size):
                self.assertRefused(self.host.operation(0x100D, data=b'\xA5' * size)[0])
                self.assertAlive()
        # A file with an MTP command at the beginning of a block
        self.assertRefused(self.host.operation(0x100D, data=b'\0' * (RD_BUFFER * 4 - 12) + delete)[0])
        self.assertAlive()
        self.assertEqual(self.usb.read('victim'), b'precious')

    def test_data_of_other_refused_operations_are_dropped(self):
        for command in ((0x95C2, 0x7777, 0, 0, 20000), (0x1016, 0xD402), (0x9811, 1), (0x9804, 0x7777, 0xDC07)):
            with self.subTest(command=[hex(value) for value in command]):
                self.assertRefused(self.host.operation(*command, data=b'\0' * 20000)[0])
                self.assertAlive()

    def test_incomplete_datasets(self):
        handle = self.host.upload(self.main, 'first', b'hello')[1]
        header = struct.pack('<IHH', self.main, 0x3000, 0) + b'\0' * 44
        for dataset in (b'', b'\1\2\3', b'\0' * 52, header + b'\xFF' + b'A\0' * 5):
            with self.subTest(size=len(dataset)):
                self.assertRefused(self.host.operation(0x100C, self.main, ROOT, data=dataset)[0])
        for name in (b'', b'\x05a\0'):
            with self.subTest(name=name):
                self.assertRefused(self.host.operation(0x9804, handle, 0xDC07, data=name)[0])
        self.assertEqual(os.listdir(self.usb.path('main')), ['first'])
        self.assertEqual(self.usb.read('first'), b'hello')

    def test_rename_does_not_use_the_previous_data(self):
        handle = self.host.upload(self.main, 'first', b'hello')[1]
        for name in (b'\0', b'\3' + 'abc'.encode('utf-16le'), b'\1a\0'):     # Empty, then without terminator
            with self.subTest(name=name):
                # A longer packet, still in the buffer when the name is received.
                self.assertRefused(self.host.operation(0x9804, handle, 0xDC01, data=mtp_string('Z' * 100))[0])
                self.assertCode(self.host.operation(0x9804, handle, 0xDC07, data=name)[0], INVALID_DATASET)
                self.assertEqual(os.listdir(self.usb.path('main')), ['first'])
        self.assertCode(self.host.rename(handle, 'abc'), OK)
        self.assertEqual(os.listdir(self.usb.path('main')), ['abc'])

    def test_set_property_errors(self):
        handle = self.host.upload(self.main, 'first', b'hello')[1]
        # The value is not a string : its first byte is not a length.
        self.assertCode(self.host.operation(0x9804, handle, 0xDC03, data=b'\1\0')[0], INVALID_OBJECT_PROP_CODE)
        self.assertCode(self.host.operation(0x9804, 0xFFFFFFFF, 0xDC07, data=b'\1')[0], INVALID_OBJECT_HANDLE)

    def test_short_packets_are_ignored(self):
        for size in (1, 4, 11):
            with self.subTest(size=size):
                self.assertAlive()
                self.usb.bulk_out(struct.pack('<IHHI', 12, COMMAND, 0x1004, 0)[:size])
                with self.assertRaises(UsbTimeout):
                    self.usb.bulk_in(0.3)

    def test_links_outside_of_the_storage_are_not_listed(self):
        self.usb.write('good', b'good')
        for name, target in (('inside', 'good'), ('dangling', '/nonexistent'), ('outside', self.usb.path('outside'))):
            os.symlink(target, self.usb.path('main', name))
        self.assertEqual([self.host.operation(0x1008, handle)[0] for handle in self.host.handles(self.main)], [OK, OK])
        self.assertEqual(sorted(self.host.names(self.main)), ['good', 'inside'])

    def test_special_files_are_not_opened(self):
        os.mkfifo(self.usb.path('main', 'fifo'))
        handle = self.host.names(self.main)['fifo']
        self.assertRefused(self.host.operation(0x1009, handle, timeout=2)[0])
        self.assertRefused(self.host.send_object_info(self.main, 'fifo', 5)[0])
        self.assertAlive()

    def test_interrupted_read(self):
        for _ in range(5):
            self.usb.signal_io_thread(signal.SIGUSR1)
            time.sleep(0.05)
            self.assertAlive()


class Shutdown(unittest.TestCase):

    def test_signal_is_not_missed(self):
        # Received while the daemon handles the first USB events, just before it waits for the next ones.
        for count in range(50):
            usb = FakeUsb()
            try:
                usb.start()
                time.sleep(count % 5 * 0.0002)
                self.assertEqual(usb.stop(), 0, 'umtprd exit code (None : still running)')
            finally:
                usb.cleanup()


if __name__ == '__main__':
    unittest.main()
