"""Base class of the tests : each test uses its own umtprd process."""
import sys, unittest

from mtp_host import FakeUsb, Host, OK


class MtpTest(unittest.TestCase):
    extra_conf = ''
    open_session = True
    passed = finished = False

    def setUp(self):
        self.usb = FakeUsb(self.extra_conf)
        self.addCleanup(self.usb.cleanup)
        self.addCleanup(self.show_log)      # Called before usb.cleanup
        self.prepare()
        self.usb.start()
        self.host = Host(self.usb)
        if self.open_session:
            self.assertCode(self.host.open_session(), OK)
            self.main, self.readonly = self.host.storage_ids()[:2]

    def _callTestMethod(self, method):
        super()._callTestMethod(method)
        self.passed = self._outcome.success     # False if a subTest failed

    def prepare(self):
        """Files to create before the start."""

    def tearDown(self):
        # Whatever the test did : the daemon must still be there, and must exit properly.
        self.assertTrue(self.usb.running(), 'umtprd exited during the test')
        self.assertEqual(self.usb.stop(), 0, 'umtprd exit code (None : still running)')
        self.assertNotIn('Sanitizer', self.usb.log())
        self.finished = True

    def show_log(self):
        if not (self.passed and self.finished) and self.usb.process:
            lines = self.usb.log().splitlines()
            print('\n--- %s : end of the umtprd log' % self.id(), *lines[-60:], '---', sep='\n', file=sys.stderr)

    def assertCode(self, code, expected):
        self.assertEqual('0x%04X' % code, '0x%04X' % expected)

    def assertRefused(self, code):
        self.assertNotEqual('0x%04X' % code, '0x%04X' % OK)

    def assertAlive(self):
        """The next operation is executed and its answer is the right one."""
        code, _, data = self.host.operation(0x1004)
        self.assertCode(code, OK)
        self.assertTrue(data)
