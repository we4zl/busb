"""Exercise the real ncurses UI with synthetic events and no USB access."""

import errno
import fcntl
import os
from pathlib import Path
import pty
import select
import struct
import subprocess
import tempfile
import termios
import time
import unittest


BUSB = Path(__file__).resolve().parents[1] / "build" / "busb"


class Dashboard(unittest.TestCase):
    def setUp(self):
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.trace = folder / "demo.pcap"
        self.master, slave = pty.openpty()
        self.addCleanup(os.close, self.master)
        try:
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 150, 0, 0))
            self.app = subprocess.Popen(
                [BUSB, "--demo", "--record", self.trace],
                stdin=slave, stdout=slave, stderr=slave,
                env={**os.environ, "TERM": "xterm-256color", "LC_ALL": "C.UTF-8"},
            )
        finally:
            os.close(slave)
        self.addCleanup(self.stop)

    def stop(self):
        if self.app.poll() is None:
            self.app.kill()
            self.app.wait()

    def read(self, seconds, until=None):
        deadline = time.monotonic() + seconds
        data = bytearray()
        while (remaining := deadline - time.monotonic()) > 0:
            if not select.select([self.master], [], [], remaining)[0]:
                break
            try:
                chunk = os.read(self.master, 65536)
            except OSError as error:
                if error.errno == errno.EIO:
                    break
                raise
            if not chunk:
                break
            data += chunk
            if until and until in data:
                break
        return data

    def expect(self, text, keys=b""):
        if keys:
            os.write(self.master, keys)
        self.assertIn(text, self.read(3, until=text))

    def test_freeze_and_record(self):
        self.expect(b"overview")
        self.expect(b"DFU_")
        self.expect(b"FROZEN", b" ")
        self.read(0.1)
        frozen_size = self.trace.stat().st_size
        self.assertEqual(self.read(0.65), b"")
        self.assertGreater(self.trace.stat().st_size, frozen_size)

        self.expect(b"device", b"2")
        self.expect(b"transfers", b"3")
        self.expect(b"DFU_", b"/DFU_\n")
        self.expect(b"setup bm=", b"\n")
        self.expect(b"DEMO", b" ")
        os.write(self.master, b"q")
        self.read(2)
        self.assertEqual(self.app.wait(timeout=2), 0)

        copy = self.trace.with_name("copy.pcap")
        result = subprocess.run(
            [BUSB, "--replay", self.trace, "--headless", "--record", copy],
            capture_output=True, check=True, timeout=15,
        )
        self.assertIn(b"dropped=0 unpaired=0 expired=0", result.stdout)
        self.assertEqual(copy.read_bytes(), self.trace.read_bytes())


if __name__ == "__main__":
    unittest.main()
