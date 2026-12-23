"""Exercise the supplicant protocol without a radio or real network profiles."""
from pathlib import Path
import signal
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).parent / "overlay/usr/local/lib/smartclock"))
import wifi


class Supplicant:
    def __init__(self):
        self.sent = []
        self.replies = {
            "LIST_NETWORKS": b"header\n0\tOther\tany\t[CURRENT]\n1\tOff\tany\t[DISABLED]\n2\tIEEE\tany\t\n",
            "GET_NETWORK 0 priority": b"5",
            "GET_NETWORK 2 priority": b"3",
            "GET_NETWORK 0 id_str": b"FAIL\n",
            "GET_NETWORK 1 id_str": b"FAIL\n",
            "GET_NETWORK 2 id_str": b'"clock-49454545"',
            "ADD_NETWORK": b"3\n",
            "STATUS": b"id=3\nwpa_state=COMPLETED\nssid=IEEE\n",
        }

    def send(self, data):
        self.sent.append(data.decode())

    def recv(self, size):
        reply = self.replies.get(self.sent[-1], b"OK\n")
        return reply.pop(0) if isinstance(reply, list) else reply

    def settimeout(self, seconds):
        pass


class TestWifi(unittest.TestCase):
    def setUp(self):
        self.sock = Supplicant()
        self.body = dict(ssid="49454545", mode="psk", password="password")
        self.ip = "192.0.2.1"
        self.patch("dhcp", self.signal)
        self.patch("time", mock.Mock(monotonic=mock.Mock(side_effect=range(100))))

    def patch(self, name, value):
        patch = mock.patch.object(wifi, name, value)
        patch.start()
        self.addCleanup(patch.stop)

    def signal(self, sig):
        self.ip = "" if sig == signal.SIGUSR2 else "192.0.2.2"

    def connect(self):
        return wifi.connect(self.sock, self.body, lambda: self.ip)

    def test_scan(self):
        self.sock.replies.update({
            "SCAN": [b"FAIL-BUSY\n", b"<3>CTRL-EVENT-SCAN-RESULTS "],
            "DETACH": [b"<3>CTRL-EVENT-OTHER", b"OK\n"],
            "SCAN_RESULTS": (b"header\n"
                             b"a\t2412\t-60\t[WPA2-PSK-CCMP][ESS]\tIEEE\n"
                             b"b\t2412\t-40\t[ESS]\tCaf\\xc3\\xa9 | 1\n"
                             b"c\t2412\t-30\t[WPA2-PSK+SAE-CCMP][ESS]\tIEEE\n"
                             b"d\t2412\t-25\t[WEP][ESS]\tLegacy\n"
                             b"e\t2412\t-25\t[WPA2-EAP-CCMP][ESS]\tOffice\n"
                             b"f\t2412\t-25\t[WPA2-SAE-CCMP][ESS]\tSAE\n"
                             b"g\t2412\t-25\t[ESS]\tBad\\nRow\n"
                             b"h\t2412\t-25\t[ESS]\t\n"),
        })
        self.assertEqual(wifi.scan(self.sock, lambda: self.ip),
                         "LIST IEEE · 192.0.2.1\n49454545 psk IEEE\n436166c3a9207c2031 open Café | 1")

    def test_saved_only_after_new_lease(self):
        self.assertEqual(self.connect(), "OK 192.0.2.2")
        sent = self.sock.sent
        self.assertIn("SET_NETWORK 3 psk f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e", sent)
        self.assertNotIn("password", str(sent))
        self.assertIn("SET_NETWORK 3 priority 6", sent)
        self.assertEqual(sent[-3:], ["REMOVE_NETWORK 2", "ENABLE_NETWORK 0 no-connect", "SAVE_CONFIG"])

    def test_open(self):
        self.body.update(mode="open", password="")
        self.connect()
        self.assertIn("SET_NETWORK 3 key_mgmt NONE", self.sock.sent)
        self.assertFalse(any(" psk " in cmd for cmd in self.sock.sent))

    def test_invalid_input_does_not_change_network(self):
        for values in (dict(password="short"), dict(password="x"*64), dict(ssid="00\nSAVE_CONFIG"),
                       dict(mode="open"), dict(mode="other"), dict(password=None)):
            with self.assertRaises(wifi.WifiError):
                wifi.connect(self.sock, {**self.body, **values}, lambda: self.ip)
        self.assertFalse(self.sock.sent)

    def test_wrong_network(self):
        self.sock.replies["STATUS"] = b"id=0\nwpa_state=COMPLETED\n"
        with self.assertRaisesRegex(wifi.WifiError, "password"):
            self.connect()
        self.assertNotIn("SAVE_CONFIG", self.sock.sent)
        self.assertEqual(self.sock.sent[-1], "RECONFIGURE")

    def test_stale_ip(self):
        self.patch("dhcp", lambda sig: None)
        with self.assertRaisesRegex(wifi.WifiError, "old address"):
            self.connect()
        self.assertNotIn("SELECT_NETWORK 3", self.sock.sent)
        self.assertEqual(self.sock.sent[-1], "RECONFIGURE")

    def test_no_lease(self):
        self.ip = ""
        self.patch("dhcp", lambda sig: None)
        with self.assertRaisesRegex(wifi.WifiError, "IP address"):
            self.connect()
        self.assertNotIn("SAVE_CONFIG", self.sock.sent)
        self.assertEqual(self.sock.sent[-1], "RECONFIGURE")

    def test_save_failure_restores_network_and_renews(self):
        self.sock.replies["SAVE_CONFIG"] = b"FAIL\n"
        with self.assertRaises(wifi.WifiError):
            self.connect()
        self.assertEqual(self.sock.sent[-1], "RECONFIGURE")
        self.assertTrue(self.ip)
