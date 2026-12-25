"""Run umtprd without USB hardware, and talk to it like a kernel and an MTP host would.

FakeUsb plays the FunctionFS driver and the USB bus, Host is a small MTP initiator.
Only the Python standard library is used.
"""
import ctypes, os, shutil, signal, socket, struct, subprocess, tempfile, time

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UMTPRD = os.environ.get('UMTPRD', os.path.join(TOP, 'umtprd'))
FAKE_FFS = os.environ.get('FAKE_FFS', os.path.join(TOP, 'obj', 'fake_ffs.so'))

TIMEOUT = 10            # seconds, for each USB transfer
PACKET = 512            # USB high speed bulk packet
RD_BUFFER = 16 * 512    # usb_max_rd_buffer_size

ROOT = 0xFFFFFFFF       # root folder of a storage

# Containers
COMMAND, DATA, RESPONSE, EVENT = 1, 2, 3, 4

# Responses
OK = 0x2001
SESSION_NOT_OPEN = 0x2003
OPERATION_NOT_SUPPORTED = 0x2005
INVALID_STORAGE_ID = 0x2008
INVALID_OBJECT_HANDLE = 0x2009
SESSION_ALREADY_OPEN = 0x201E
INVALID_DATASET = 0xA806

# Events
OBJECT_ADDED, OBJECT_REMOVED, STORE_ADDED, STORE_REMOVED, OBJECT_INFO_CHANGED = 0x4002, 0x4003, 0x4004, 0x4005, 0x4007

# FunctionFS events
FFS_BIND, FFS_UNBIND, FFS_ENABLE, FFS_DISABLE, FFS_SETUP = 0, 1, 2, 3, 4


class UsbTimeout(Exception):
    pass


def mtp_string(text):
    if not text:
        return b'\0'
    raw = text.encode('utf-16le')
    return bytes([len(raw) // 2 + 1]) + raw + b'\0\0'


def parse_string(data, offset):
    """Returns the string and the offset of the next field."""
    end = offset + 1 + 2 * data[offset]
    return data[offset + 1:end].decode('utf-16le').rstrip('\0'), end


def parse_array(data, offset=0, fmt='I'):
    """Returns the list and the offset of the next field."""
    count = struct.unpack_from('<I', data, offset)[0]
    end = offset + 4 + count * struct.calcsize(fmt)
    return list(struct.unpack_from('<%d%s' % (count, fmt), data, offset + 4)), end


class FakeUsb:
    """An umtprd process with its own configuration, storages and end points."""

    def __init__(self, extra_conf=''):
        self.process = None
        self.eps = []
        self.dir = tempfile.mkdtemp(prefix='umtprd-test-')
        for name in ('main', 'readonly', 'locked', 'outside'):
            os.mkdir(self.path(name))
        self.env = dict(os.environ, LD_PRELOAD=FAKE_FFS, UMTP_TEST_DIR=self.dir,
                        UMTP_TEST_QUEUE='/umtprd-test-%d' % os.getpid())
        # Needed to use LD_PRELOAD with the address sanitizer.
        self.env['ASAN_OPTIONS'] = 'verify_asan_link_order=0:' + os.environ.get('ASAN_OPTIONS', '')
        # The storages list is not freed at the exit : not a real leak, the other ones are reported.
        with open(self.path('lsan'), 'w') as suppressions:
            suppressions.write('leak:mtp_add_storage\n')
        self.env['LSAN_OPTIONS'] = 'print_suppressions=0:suppressions=' + self.path('lsan')
        self.conf = self.path('umtprd.conf')
        with open(self.conf, 'w') as conf:
            conf.write('\n'.join((
                'loop_on_disconnect 0',
                'storage "%s" "main" "rw"' % self.path('main'),
                'storage "%s" "readonly" "ro"' % self.path('readonly'),
                'storage "%s" "lockable" "rw,locked"' % self.path('locked'),
                'manufacturer "Test manufacturer"', 'product "Test product"', 'serial "0123456789"',
                'firmware_version "Rev T"', 'interface "MTP"',
                'usb_vendor_id 0x1D6B', 'usb_product_id 0x0100', 'usb_class 0x6', 'usb_subclass 0x1',
                'usb_protocol 0x1', 'usb_dev_version 0x3008', 'usb_functionfs_mode 0x1',
                'usb_dev_path "%s"' % self.path('ep0'), 'usb_epin_path "%s"' % self.path('ep1'),
                'usb_epout_path "%s"' % self.path('ep2'), 'usb_epint_path "%s"' % self.path('ep3'),
                'usb_max_packet_size 0x200', 'usb_max_rd_buffer_size 0x%X' % RD_BUFFER,
                extra_conf, '')))

    def path(self, *names):
        return os.path.join(self.dir, *names)

    def write(self, name, data=b'', storage='main'):
        with open(self.path(storage, name), 'wb') as file:
            file.write(data)

    def read(self, name, storage='main'):
        with open(self.path(storage, name), 'rb') as file:
            return file.read()

    # Life of the process

    def start(self):
        listeners = []
        try:
            for i in range(4):
                listener = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
                listeners.append(listener)
                listener.settimeout(TIMEOUT)
                listener.bind(self.path('ep%d' % i))
                listener.listen(1)

            with open(self.path('log'), 'wb') as log:
                self.process = subprocess.Popen([UMTPRD, '-conf', self.conf], env=self.env,
                                                stdin=subprocess.DEVNULL, stdout=log, stderr=log)

            self.eps = [self.accept(listeners[0])]
            self.descriptors = self.eps[0].recv(4096)
            self.strings = self.eps[0].recv(4096)
            self.ffs_event(FFS_BIND)
            self.ffs_event(FFS_ENABLE)
            # The daemon opens the other end points when it is enabled.
            self.eps += [self.accept(listener) for listener in listeners[1:]]
        finally:
            for listener in listeners:
                listener.close()

    @staticmethod
    def accept(listener):
        connection = listener.accept()[0]
        connection.settimeout(TIMEOUT)
        return connection

    def stop(self):
        """Ask the daemon to exit. Returns its exit code, None if it doesn't exit."""
        # Sent again if needed : the daemon misses a signal received just before its select() call.
        for _ in range(TIMEOUT):
            if self.process.poll() is None:
                self.process.send_signal(signal.SIGTERM)
            try:
                return self.process.wait(1)
            except subprocess.TimeoutExpired:
                pass
        return None

    def cleanup(self):
        if self.process and self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        for ep in self.eps:
            ep.close()
        try:
            ctypes.CDLL(None).mq_unlink(self.env['UMTP_TEST_QUEUE'].encode())
        except AttributeError:
            pass
        shutil.rmtree(self.dir, ignore_errors=True)

    def running(self):
        return self.process.poll() is None

    def log(self):
        with open(self.path('log'), errors='replace') as log:
            return log.read()

    def run(self, *args):
        """Run another umtprd process (-cmd:... or second instance)."""
        return subprocess.run([UMTPRD] + list(args), env=self.env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, timeout=TIMEOUT, text=True, errors='replace')

    def signal_io_thread(self, sig):
        """Send a signal to the thread waiting for the USB data."""
        for task in os.listdir('/proc/%d/task' % self.process.pid):
            with open('/proc/%d/task/%s/comm' % (self.process.pid, task)) as comm:
                if comm.read().strip() == 'io_thread':
                    # glibc >= 2.30
                    if ctypes.CDLL(None).tgkill(self.process.pid, int(task), int(sig)):
                        raise RuntimeError('tgkill failure')
                    return
        raise RuntimeError('No I/O thread')

    # USB bus

    def ffs_event(self, event, setup=b''):
        self.eps[0].send(struct.pack('=8sB3x', setup, event))

    def control(self, request_type, request, length):
        self.ffs_event(FFS_SETUP, struct.pack('<BBHHH', request_type, request, 0, 0, length))

    def bus_reset(self):
        """Disconnection and new enumeration."""
        self.ffs_event(FFS_DISABLE)
        self.ffs_event(FFS_ENABLE)
        self.drain()

    def bulk_out(self, data):
        """One transfer to the daemon, cut like the FunctionFS driver does it for its read requests."""
        for offset in range(0, len(data), RD_BUFFER):
            self.eps[2].send(data[offset:offset + RD_BUFFER])
        if data and not len(data) % RD_BUFFER:
            self.eps[2].send(b'')       # Zero length packet

    def bulk_in(self, timeout=TIMEOUT):
        """One transfer from the daemon : it ends with a short or an empty packet."""
        data = []
        self.eps[1].settimeout(timeout)
        try:
            while True:
                block = self.eps[1].recv(1 << 20)
                data.append(block)
                if len(block) % PACKET or not block:
                    return b''.join(data)
        except socket.timeout:
            raise UsbTimeout('No answer (%d bytes received)' % sum(map(len, data))) from None

    def drain(self, quiet=0.3):
        """Drop what remains of an aborted transfer."""
        self.eps[1].settimeout(quiet)
        try:
            while self.eps[1].recv(1 << 20) or self.running():
                pass
        except socket.timeout:
            pass


class Host:
    """MTP operations."""

    def __init__(self, usb):
        self.usb = usb
        self.tx = 0

    def send_command(self, code, *params):
        self.tx += 1
        self.usb.bulk_out(struct.pack('<IHHI%dI' % len(params), 12 + 4 * len(params), COMMAND, code, self.tx, *params))

    def send_data(self, code, data):
        self.usb.bulk_out(struct.pack('<IHHI', 12 + len(data), DATA, code, self.tx) + data)

    def receive(self, timeout=TIMEOUT):
        """Returns the response code, its parameters and the data (None without data phase)."""
        data = None
        while True:
            packet = self.usb.bulk_in(timeout)
            if len(packet) < 12:
                raise AssertionError('Bad container : %r' % packet)
            length, kind, code, tx = struct.unpack_from('<IHHI', packet)
            if tx != self.tx or length != len(packet):
                raise AssertionError('Bad container : length %d/%d, transaction %d/%d, type %d, code 0x%X' %
                                     (length, len(packet), tx, self.tx, kind, code))
            if kind == RESPONSE:
                return code, struct.unpack_from('<%dI' % ((length - 12) // 4), packet, 12), data
            if kind != DATA or data is not None:
                raise AssertionError('Unexpected container type %d' % kind)
            data = packet[12:]

    def operation(self, code, *params, data=None, timeout=TIMEOUT):
        self.send_command(code, *params)
        if data is not None:
            self.send_data(code, data)
        return self.receive(timeout)

    def event(self, timeout=TIMEOUT):
        """Returns the next event and its parameters, None if there is no event."""
        self.usb.eps[3].settimeout(timeout)
        try:
            packet = self.usb.eps[3].recv(64)
        except socket.timeout:
            return None
        length, kind, code, _ = struct.unpack_from('<IHHI', packet)
        if kind != EVENT or length != len(packet):
            raise AssertionError('Bad event : %r' % packet)
        return code, struct.unpack_from('<%dI' % ((length - 12) // 4), packet, 12)

    def cancel(self):
        """Cancel the current transfer, like Windows and libmtp. The transfer is ended with the status OK."""
        self.usb.control(0x21, 0x64, 6)
        for _ in range(100):
            self.usb.control(0xA1, 0x67, 32)
            self.usb.eps[0].settimeout(TIMEOUT)
            if struct.unpack('=HH', self.usb.eps[0].recv(64))[1] == OK:
                break
            time.sleep(0.01)
        else:
            raise AssertionError('Still busy after the cancel request')
        self.usb.drain()

    # Operations

    def open_session(self, session=1):
        return self.operation(0x1002, session)[0]

    def close_session(self):
        return self.operation(0x1003)[0]

    def storage_ids(self):
        return parse_array(self.operation(0x1004)[2])[0]

    def handles(self, storage, parent=ROOT):
        code, _, data = self.operation(0x1007, storage, 0, parent)
        if code != OK:
            raise AssertionError('GetObjectHandles : 0x%X' % code)
        return parse_array(data)[0]

    def object_info(self, handle):
        """Returns the response code and the name, size, parent and format of the object."""
        code, _, data = self.operation(0x1008, handle)
        if code != OK:
            return code, None
        _, fmt, _, size = struct.unpack_from('<IHHI', data)
        return code, {'name': parse_string(data, 52)[0], 'size': size, 'format': fmt,
                      'parent': struct.unpack_from('<I', data, 38)[0]}

    def names(self, storage, parent=ROOT):
        """Returns the handles of the objects of a folder, by name."""
        return {self.object_info(handle)[1]['name']: handle for handle in self.handles(storage, parent)}

    def send_object_info(self, storage, name, size=0, parent=ROOT, folder=False):
        dataset = struct.pack('<IHHIHIIIIIIIHII', storage, 0x3001 if folder else 0x3000, 0, size, 0, 0, 0, 0, 0, 0, 0,
                              0 if parent == ROOT else parent, 1 if folder else 0, 0, 0)
        dataset += mtp_string(name) + b'\0\0\0'
        code, params, _ = self.operation(0x100C, storage, parent, data=dataset)
        return code, (params[2] if code == OK else None)

    def upload(self, storage, name, data, parent=ROOT):
        """Returns the response code and the handle of the new object."""
        code, handle = self.send_object_info(storage, name, len(data), parent)
        if code == OK:
            code = self.operation(0x100D, data=data)[0]
        return code, handle

    def make_folder(self, storage, name, parent=ROOT):
        return self.send_object_info(storage, name, 0, parent, True)

    def download(self, handle):
        code, _, data = self.operation(0x1009, handle)
        return code, data

    def delete(self, handle):
        return self.operation(0x100B, handle, 0)[0]

    def rename(self, handle, name):
        return self.operation(0x9804, handle, 0xDC07, data=mtp_string(name))[0]
