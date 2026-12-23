"""Exercise the real private control socket and certificate-verified HTTPS listener."""
import http.client
import json
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parent
USR = ROOT / "overlay/usr/local"
sys.path[:0] = [str(USR / "bin"), str(USR / "lib/smartclock")]
import clock_guard as guard
import clockd


class SecurityTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)

    def patch(self, module, name, value):
        p = mock.patch.object(module, name, value)
        self.addCleanup(p.stop)
        return p.start()

    def serve(self, server):
        self.addCleanup(server.server_close)
        threading.Thread(target=server.serve_forever, args=(.01,), daemon=True).start()
        self.addCleanup(server.shutdown)
        return server

    def test_pin_enrollment_and_restart(self):
        path = self.tmp / "pin"
        lock = guard.PinLock(path)
        self.assertFalse(lock.authorize("unlock 123456"))
        self.assertFalse(lock.authorize("create 123456 123457"))
        self.assertFalse(lock.authorize("create 123 123"))
        self.assertFalse(path.exists())
        self.assertTrue(lock.authorize("create 012345 012345"))
        self.assertNotIn("012345", path.read_text())
        lock = guard.PinLock(path)
        self.assertFalse(lock.authorize("create 999999 999999"))
        self.assertTrue(lock.authorize("unlock 012345"))
        for _ in range(5):
            self.assertFalse(lock.authorize("unlock 999999"))
        lock = guard.PinLock(path)
        self.assertFalse(lock.authorize("unlock 012345"))
        self.patch(guard.time, "monotonic", lambda: lock.until + 1)
        self.assertTrue(lock.authorize("unlock 012345"))
        self.assertEqual(json.loads(path.read_text())["failures"], 0)

    def test_corrupt_pin_fails_closed(self):
        self.patch(guard, "PIN", self.tmp / "pin")
        guard.PIN.write_text("broken")
        ssh = self.patch(guard, "open_ssh", mock.Mock())
        g = guard.Guard()
        g.command("create 012345 012345")
        g.command("unlock 012345")
        ssh.assert_not_called()
        self.assertEqual(guard.PIN.read_text(), "broken")

    def test_expiry_and_manual_lock(self):
        self.patch(guard, "PIN", self.tmp / "pin")
        self.patch(guard, "RUN", self.tmp)
        start = self.patch(guard, "open_ssh", mock.Mock())
        start.return_value.poll.return_value = None
        stop = self.patch(guard, "lock_ssh", mock.Mock())
        close = self.patch(guard, "stop_pairing", mock.Mock())
        self.patch(guard, "paired", lambda: [])
        g = guard.Guard()
        g.command("unlock 123456")
        start.assert_not_called()
        g.command("create 123456 123456")
        start.assert_called_once()
        g.command("lock")
        stop.assert_called()
        g.command("unlock 123456")
        stop.reset_mock()
        g.agent = mock.Mock()
        g.bt = guard.time.monotonic() + 120
        self.patch(guard.time, "monotonic", lambda: 10 ** 12)
        g.tick()
        stop.assert_called_once()
        close.assert_called()
        self.assertEqual((g.dev, g.bt), (0, 0))
        self.assertFalse(guard.Guard().dev)

    def test_admin_allowlist(self):
        self.patch(guard, "RUN", self.tmp)
        self.patch(guard, "ADMIN", self.tmp / "admin-ip")
        self.patch(guard, "lock_ssh", mock.Mock())
        rule = self.patch(guard, "rule", mock.Mock())
        ssh = self.patch(guard.subprocess, "Popen", mock.Mock())
        with self.assertRaises(ValueError):
            guard.open_ssh()
        (self.tmp / "firewall-ready").touch()
        guard.open_ssh()
        self.assertEqual(rule.call_count, 1)
        self.assertIn("usb0", rule.call_args.args)
        self.assertIn("--datestop", rule.call_args.args)
        self.assertTrue({"-s", "-j", "-k"} <= set(ssh.call_args.args[0]))
        guard.ADMIN.write_text("0.0.0.0/0")
        with self.assertRaises(ValueError):
            guard.open_ssh()
        guard.ADMIN.write_text("192.0.2.2")
        guard.open_ssh()
        self.assertIn("192.0.2.2", rule.call_args.args)

    def test_tls_and_local_transport(self):
        cert = self.tmp / "cert"
        subprocess.run(["sh", ROOT / "make-phone-cert.sh", "127.0.0.1", cert],
                       check=True, capture_output=True)
        self.assertFalse((cert / "issuer.key").exists())
        ctx = clockd.tls_context(cert / "clock.crt", cert / "clock.key")
        server = self.serve(clockd.PhoneServer(("127.0.0.1", 0), ctx))
        client = ssl.create_default_context(cafile=str(cert / "phone-ca.crt"))
        conn = http.client.HTTPSConnection(*server.server_address, context=client, timeout=3)
        self.addCleanup(conn.close)
        conn.request("GET", "/api/state")
        self.assertEqual(conn.getresponse().status, 401)
        self.patch(clockd, "config", dict(clockd.DEFAULT_CONFIG))
        self.patch(clockd, "sessions", {})
        self.patch(clockd, "pair_attempts", [])
        self.patch(clockd, "PAIR_UNTIL", clockd.time.monotonic() + 300)
        self.patch(clockd, "PAIR_FILE", str(self.tmp / "sessions"))
        self.patch(clockd, "PHONE_LIST", str(self.tmp / "phones"))
        self.patch(clockd, "write_ui_runtime_files_locked", mock.Mock())
        host = "%s:%s" % server.server_address
        headers = {"Origin": "https://" + host, "Content-Type": "application/json"}
        conn.request("POST", "/api/pair", json.dumps({"code": clockd.PAIR_CODE}), headers)
        response = conn.getresponse()
        self.assertEqual(response.status, 200)
        headers["Cookie"] = response.getheader("Set-Cookie").split(";")[0]
        response.read()
        device = next(iter(clockd.sessions.values()))["id"]
        body = json.dumps({"id": device})
        conn.request("POST", "/api/phones/revoke", body, headers)
        self.assertEqual(conn.getresponse().status, 404)
        path = str(self.tmp / "local")
        self.serve(clockd.LocalServer(path, clockd.ClockHandler))
        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(3)
            sock.connect(path)
            sock.sendall(("POST /api/phones/revoke HTTP/1.0\r\nContent-Type: application/json\r\n"
                          f"Content-Length: {len(body)}\r\n\r\n{body}").encode())
            self.assertIn(b"200 OK", sock.makefile("rb").readline())
        self.assertFalse(clockd.sessions)
        conn.request("GET", "/api/state", headers=headers)
        self.assertEqual(conn.getresponse().status, 401)

    def test_no_insecure_boot_defaults(self):
        etc = ROOT / "overlay/etc"
        boot = (etc / "inittab").read_text()
        for banned in ("autologin", "dropbear", "clock-bt-trust", "bt-agent"):
            self.assertNotIn(banned, boot)
        self.assertEqual(boot.count("clock-service "), 3)
        self.assertNotIn("write_regs 1", (etc / "clock/audio-init.sh").read_text())
        self.assertNotIn("telnetd", (ROOT.parent / "initramfs/init").read_text())
        fw = (etc / "clock/firewall").read_text()
        self.assertLess(fw.index("--dport 22 -j DROP"), fw.index("ESTABLISHED"))
        self.assertIn("-P INPUT DROP", fw)
        self.assertNotIn("--dport 80 ", fw)
