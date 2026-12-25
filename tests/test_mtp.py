"""General tests of the responder. Run them with "make test"."""
import os, random, struct, time, unittest

from base import MtpTest
from mtp_host import *


def pattern(size, seed=1):
    return random.Random(seed).randbytes(size)


class Startup(MtpTest):
    open_session = False

    def test_descriptors(self):
        magic, length = struct.unpack_from('<II', self.usb.descriptors)
        self.assertIn(magic, (1, 3))        # Old and current formats
        self.assertEqual(length, len(self.usb.descriptors))
        self.assertEqual(struct.unpack_from('<IIII', self.usb.strings), (2, len(self.usb.strings), 1, 1))
        self.assertEqual(self.usb.strings[16:], b'\x09\x04MTP\0')

    def test_device_info_without_session(self):
        code, _, data = self.host.operation(0x1001)
        self.assertCode(code, OK)
        extensions, offset = parse_string(data, 8)
        operations, offset = parse_array(data, offset + 2, 'H')
        for _ in range(4):
            _, offset = parse_array(data, offset, 'H')
        strings = []
        for _ in range(4):
            text, offset = parse_string(data, offset)
            strings.append(text)
        self.assertEqual(strings, ['Test manufacturer', 'Test product', 'Rev T', '0123456789'])
        self.assertEqual(offset, len(data))
        for operation in (0x1001, 0x1002, 0x1007, 0x1009, 0x100C, 0x100D, 0x9804):
            self.assertIn(operation, operations)

    def test_sessions(self):
        self.assertCode(self.host.operation(0x1004)[0], SESSION_NOT_OPEN)
        self.assertCode(self.host.operation(0x1007, ROOT, 0, ROOT)[0], SESSION_NOT_OPEN)
        self.assertCode(self.host.open_session(), OK)
        self.assertCode(self.host.open_session(), SESSION_ALREADY_OPEN)
        self.assertCode(self.host.close_session(), OK)
        self.assertCode(self.host.operation(0x1004)[0], SESSION_NOT_OPEN)
        self.assertCode(self.host.open_session(), OK)
        self.assertAlive()

    def test_second_instance_is_refused(self):
        self.usb.run('-conf', self.usb.conf)
        self.assertCode(self.host.open_session(), OK)
        self.assertAlive()


class Files(MtpTest):

    def prepare(self):
        self.usb.write('hello.txt', b'hello')
        self.usb.write('secret', b'secret', 'outside')
        self.usb.write('ro.txt', b'read only', 'readonly')
        os.mkdir(self.usb.path('main', 'folder'))
        self.usb.write('folder/inside', b'12345678')

    def test_list(self):
        names = self.host.names(self.main)
        self.assertEqual(sorted(names), ['folder', 'hello.txt'])
        self.assertEqual(self.host.object_info(names['hello.txt'])[1],
                         {'name': 'hello.txt', 'size': 5, 'format': 0x3000, 'parent': 0})
        self.assertEqual(self.host.object_info(names['folder'])[1]['format'], 0x3001)

    def test_transfer_sizes(self):
        # Around the limits of the packets, of the buffers, and of the headers (12 bytes).
        sizes = {0, 1, 1 << 20, 3000000}
        for limit in (512, 1024, 8192, 16384, 65536):
            sizes.update((limit - 13, limit - 12, limit - 11, limit - 1, limit, limit + 1))
        for size in sorted(sizes):
            with self.subTest(size=size):
                data = pattern(size, size)
                code, handle = self.host.upload(self.main, 'file%d' % size, data)
                self.assertCode(code, OK)
                self.assertTrue(self.usb.read('file%d' % size) == data, 'different data on the storage')
                code, received = self.host.download(handle)
                self.assertCode(code, OK)
                self.assertTrue(received == data, 'different data received')
                self.assertEqual(self.host.object_info(handle)[1]['size'], size)

    def test_partial_read_and_write(self):
        data = pattern(100000)
        handle = self.host.upload(self.main, 'partial', data)[1]
        for offset, size in ((0, 10), (99990, 100), (4096, 8192), (5, 500), (20000, 80000)):
            with self.subTest(offset=offset, size=size):
                code, _, received = self.host.operation(0x101B, handle, offset, size)
                self.assertCode(code, OK)
                self.assertTrue(received == data[offset:offset + size])
                self.assertTrue(self.host.operation(0x95C1, handle, offset, 0, size)[2] == data[offset:offset + size])
        # Edition : BeginEdit, SendPartialObject, Truncate, EndEdit
        self.assertCode(self.host.operation(0x95C4, handle)[0], OK)
        self.assertCode(self.host.operation(0x95C2, handle, 1000, 0, 5, data=b'EDIT!')[0], OK)
        self.assertCode(self.host.operation(0x95C3, handle, 2000, 0)[0], OK)
        self.assertCode(self.host.operation(0x95C5, handle)[0], OK)
        self.assertTrue(self.usb.read('partial') == data[:1000] + b'EDIT!' + data[1005:2000])

    def test_overwrite_with_a_smaller_file(self):
        self.assertCode(self.host.upload(self.main, 'again', b'x' * 10000)[0], OK)
        self.assertCode(self.host.upload(self.main, 'again', b'small')[0], OK)
        self.assertEqual(self.usb.read('again'), b'small')

    def test_folders(self):
        code, folder = self.host.make_folder(self.main, 'new')
        self.assertCode(code, OK)
        code, sub = self.host.make_folder(self.main, 'sub', folder)
        self.assertCode(code, OK)
        self.assertCode(self.host.upload(self.main, 'deep', b'deep', sub)[0], OK)
        self.assertEqual(self.usb.read('new/sub/deep'), b'deep')
        self.assertEqual(list(self.host.names(self.main, sub)), ['deep'])
        self.assertCode(self.host.delete(folder), OK)
        self.assertFalse(os.path.exists(self.usb.path('main', 'new')))

    def test_rename(self):
        handle = self.host.upload(self.main, 'before', b'data')[1]
        self.assertCode(self.host.rename(handle, 'after'), OK)
        self.assertEqual(self.usb.read('after'), b'data')
        self.assertFalse(os.path.exists(self.usb.path('main', 'before')))
        self.assertEqual(self.host.object_info(handle)[1]['name'], 'after')

    def test_unicode_names(self):
        for name in ('\u00e9t\u00e9.txt', '\u4e2d\u6587', '\U0001F600.jpg', 'x' * 254):
            with self.subTest(name=name):
                code, handle = self.host.upload(self.main, name, b'data')
                self.assertCode(code, OK)
                self.assertTrue(os.path.exists(self.usb.path('main', name)))
                self.assertEqual(self.host.object_info(handle)[1]['name'], name)

    def test_names_cannot_leave_the_storage(self):
        handle = self.host.upload(self.main, 'file', b'data')[1]
        for name in ('..', '../outside/evil', '/../../outside/evil'):
            with self.subTest(name=name):
                self.assertRefused(self.host.upload(self.main, name, b'evil')[0])
                self.assertRefused(self.host.rename(handle, name))
        self.assertEqual(os.listdir(self.usb.path('outside')), ['secret'])

    def test_links_cannot_leave_the_storage(self):
        os.symlink(self.usb.path('outside', 'secret'), self.usb.path('main', 'link'))
        for handle in self.host.handles(self.main):
            self.assertNotEqual(self.host.download(handle)[1], b'secret')
        self.assertRefused(self.host.send_object_info(self.main, 'link', 4)[0])
        self.assertEqual(self.usb.read('secret', 'outside'), b'secret')

    def test_read_only_storage(self):
        handle = self.host.names(self.readonly)['ro.txt']
        self.assertEqual(self.host.download(handle), (OK, b'read only'))
        self.assertRefused(self.host.send_object_info(self.readonly, 'new', 4)[0])
        self.assertRefused(self.host.make_folder(self.readonly, 'new')[0])
        self.assertRefused(self.host.delete(handle))
        self.assertRefused(self.host.operation(0x95C3, handle, 0, 0)[0])
        self.assertEqual(os.listdir(self.usb.path('readonly')), ['ro.txt'])
        self.assertEqual(self.usb.read('ro.txt', 'readonly'), b'read only')

    def test_invalid_requests(self):
        self.assertCode(self.host.operation(0x9999)[0], OPERATION_NOT_SUPPORTED)
        for operation in (0x1008, 0x1009, 0x100B, 0x95C3, 0x95C4):
            with self.subTest(operation=hex(operation)):
                self.assertCode(self.host.operation(operation, 0x12345, 0, 0)[0], INVALID_OBJECT_HANDLE)
        self.assertRefused(self.host.operation(0x1005, 0x12345)[0])
        self.assertAlive()

    def test_random_commands(self):
        # Always the same sequence, to be able to replay a failure.
        generator = random.Random(1234)
        operations = [0x1001, 0x1004, 0x1005, 0x1006, 0x1007, 0x1008, 0x1009, 0x100A, 0x100F, 0x1014, 0x1015, 0x1017,
                      0x101B, 0x9801, 0x9802, 0x9803, 0x9805, 0x9810, 0x95C1, 0x95C3, 0x95C4, 0x95C5]
        values = [0, 1, 2, 3, 4, 5, ROOT, ROOT - 1, 1 << 31, 0x3000, 0x3001, 0xDC01, 0xDC04, 0xDC07, 0x5001, 0xD402,
                  self.main, self.readonly]
        for count in range(1500):
            command = [generator.choice(operations)]
            command += [generator.choice(values) for _ in range(generator.randrange(6))]
            with self.subTest(count=count, command=[hex(value) for value in command]):
                self.host.operation(*command)


class Transfers(MtpTest):
    """Aborted transfers."""

    def prepare(self):
        self.data = pattern(4000000)
        self.usb.write('big', self.data)

    def check_transfers(self):
        self.assertAlive()
        code, received = self.host.download(self.host.names(self.main)['big'])
        self.assertCode(code, OK)
        self.assertTrue(received == self.data)
        self.assertCode(self.host.upload(self.main, 'next', self.data)[0], OK)
        self.assertTrue(self.usb.read('next') == self.data)

    def test_cancel_download(self):
        handle = self.host.names(self.main)['big']
        for blocks in (1, 5, 50, 200):
            with self.subTest(blocks=blocks):
                self.host.send_command(0x1009, handle)
                for _ in range(blocks):
                    self.usb.eps[1].recv(1 << 20)
                self.host.cancel()
                self.assertAlive()
        self.check_transfers()

    def test_cancel_upload(self):
        for blocks in (1, 5, 50, 200):
            with self.subTest(blocks=blocks):
                self.assertCode(self.host.send_object_info(self.main, 'cancelled', len(self.data))[0], OK)
                self.host.send_command(0x100D)
                block = struct.pack('<IHHI', len(self.data) + 12, DATA, 0x100D, self.host.tx) + self.data
                for i in range(blocks):
                    self.usb.eps[2].send(block[i * RD_BUFFER:(i + 1) * RD_BUFFER])
                # Let the daemon read all the blocks : the kernel would drop the other ones.
                path = self.usb.path('main', 'cancelled')
                limit = time.time() + TIMEOUT
                while os.path.getsize(path) < blocks * RD_BUFFER - 12 and time.time() < limit:
                    time.sleep(0.005)
                time.sleep(0.05)
                self.host.cancel()
                self.assertAlive()
        self.check_transfers()

    def test_bus_reset(self):
        self.usb.bus_reset()
        self.assertCode(self.host.operation(0x1004)[0], SESSION_NOT_OPEN)
        self.assertCode(self.host.open_session(), OK)
        # During a download
        self.host.send_command(0x1009, self.host.names(self.main)['big'])
        self.usb.eps[1].recv(1 << 20)
        self.usb.bus_reset()
        self.assertCode(self.host.open_session(), OK)
        self.check_transfers()

    def test_exit_during_a_download(self):
        self.host.send_command(0x1009, self.host.names(self.main)['big'])
        self.usb.eps[1].recv(1 << 20)
        # tearDown checks that the daemon exits.


class Events(MtpTest):

    def wait_event(self, code, *params):
        """Wait an event, the other ones are ignored. Returns its parameters."""
        limit = time.time() + TIMEOUT
        while time.time() < limit:
            event = self.host.event(max(0.01, limit - time.time()))
            if event and event[0] == code and (not params or event[1] == params):
                return event[1]
        self.fail('Event 0x%X not received' % code)

    def test_file_changes(self):
        self.host.handles(self.main)        # The listed folders are monitored
        self.usb.write('new', b'')
        handle = self.wait_event(OBJECT_ADDED)[0]
        self.assertEqual(self.host.object_info(handle)[1]['name'], 'new')
        self.usb.write('new', b'content')
        self.wait_event(OBJECT_INFO_CHANGED, handle)
        self.assertEqual(self.host.download(handle), (OK, b'content'))
        os.unlink(self.usb.path('main', 'new'))
        self.wait_event(OBJECT_REMOVED, handle)
        self.assertNotIn(handle, self.host.handles(self.main))

    def test_lock_and_unlock(self):
        self.usb.write('private', b'private', 'locked')
        before = self.host.storage_ids()
        self.assertEqual(len(before), 2)
        self.usb.run('-cmd:unlock')
        storage = self.wait_event(STORE_ADDED)[0]
        self.assertEqual(set(self.host.storage_ids()) - set(before), {storage})
        handle = self.host.names(storage)['private']
        self.assertEqual(self.host.download(handle), (OK, b'private'))
        self.usb.run('-cmd:lock')
        self.wait_event(STORE_REMOVED, storage)
        self.assertEqual(self.host.storage_ids(), before)
        self.assertRefused(self.host.download(handle)[0])

    def test_add_and_remove_storage(self):
        def wait_storages(count):
            limit = time.time() + TIMEOUT
            while len(self.host.storage_ids()) != count and time.time() < limit:
                time.sleep(0.02)
            self.assertEqual(len(self.host.storage_ids()), count)
        self.usb.run('-cmd:addstorage:%s added rw' % self.usb.path('outside'))
        wait_storages(3)
        self.assertCode(self.host.upload(self.host.storage_ids()[-1], 'file', b'data')[0], OK)
        self.assertEqual(self.usb.read('file', 'outside'), b'data')
        self.usb.run('-cmd:rmstorage:added')
        wait_storages(2)


if __name__ == '__main__':
    unittest.main()
