"""Exercise Soloist maintenance with a temporary install and fake process control."""
from datetime import datetime, timedelta
import io
from pathlib import Path
import sys
import tarfile
import tempfile
import time
import unittest
from unittest import mock

USR = Path(__file__).resolve().parent / "overlay/usr/local"
sys.path[:0] = [str(USR / "bin"), str(USR / "lib/smartclock")]
import clockd as clock
import soloist_update as updater


class TestUpdate(unittest.TestCase):
    def patch(self, obj, name, value):
        handle = mock.patch.object(obj, name, value)
        self.addCleanup(handle.stop)
        return handle.start()

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        base = Path(directory.name)
        self.patch(updater.soloist, "ENABLED", base / "enabled").touch()
        self.patch(updater, "BASE", base)
        self.patch(updater, "BIN", base / "bin").mkdir()
        for attr in ("LIVE", "ROLLBACK", "PREVIOUS"):
            self.patch(updater, attr, updater.BIN / getattr(updater, attr).name)
        updater.LIVE.write_bytes(b"installed")
        now = int(time.time())
        self.version = self.patch(updater, "build_time", mock.Mock(side_effect=[now - 60 * updater.DAY, now]))
        self.download = self.patch(updater, "download", mock.Mock(side_effect=lambda p: p.write_bytes(b"fresh")))
        self.kill = self.patch(updater.os, "kill", mock.Mock())
        self.patch(updater.time, "sleep", mock.Mock())
        self.patch(updater, "player_pid", lambda: 123)
        self.health = self.patch(updater, "healthy", mock.Mock(return_value=True))
        self.status = self.patch(updater.soloist, "api", mock.Mock(return_value=(200, {"stopped": True})))
        self.patch(clock, "alarm_runtime", {"state": "idle"})
        self.patch(clock, "sleeping", [])
        self.patch(clock, "pending", [])
        self.patch(clock, "config", {"alarms": []})

    def test_age_and_opt_out(self):
        self.version.side_effect = [int(time.time())]
        self.assertEqual(updater.check(clock.update_when_idle), "current")
        (updater.BASE / "disable-updates").touch()
        self.assertEqual(updater.check(clock.update_when_idle), "disabled")
        self.download.assert_not_called()

    def test_skip_old_archive(self):
        self.version.side_effect = [int(time.time()) - 60 * updater.DAY] * 2
        self.assertEqual(updater.check(clock.update_when_idle), "no newer build")
        self.kill.assert_not_called()

    def test_skip_busy_and_upcoming_alarm(self):
        for state in ("snoozed", "ringing"):
            clock.alarm_runtime["state"] = state
            self.assertFalse(clock.update_when_idle(None))
        clock.alarm_runtime["state"] = "idle"
        due = datetime.now() + timedelta(minutes=8)
        clock.config["alarms"] = [dict(enabled=True, hour=due.hour, minute=due.minute, days="Every day")]
        self.assertEqual(updater.check(clock.update_when_idle), "busy")
        self.download.assert_not_called()

    def test_music_started_while_downloading(self):
        self.status.side_effect = [(200, {"paused": True}), (200, {"paused": False, "stopped": False})]
        self.assertEqual(updater.check(clock.update_when_idle), "busy")
        self.assertEqual(updater.LIVE.read_bytes(), b"installed")
        self.kill.assert_not_called()

    def test_activate_and_keep_backup(self):
        self.assertEqual(updater.check(clock.update_when_idle), "updated")
        self.assertEqual(updater.LIVE.read_bytes(), b"fresh")
        self.assertEqual(updater.PREVIOUS.read_bytes(), b"installed")
        self.assertFalse(updater.ROLLBACK.exists())
        self.kill.assert_called_once_with(123, updater.signal.SIGTERM)

    def test_rollback_when_new_client_fails(self):
        self.health.return_value = False
        self.assertEqual(updater.check(clock.update_when_idle), "restored previous player")
        self.assertEqual(updater.LIVE.read_bytes(), b"installed")
        self.assertEqual(self.kill.call_count, 2)

    def test_interrupted_upgrade_recovers_after_alarm(self):
        updater.ROLLBACK.write_bytes(b"backup")
        self.health.return_value = False
        clock.alarm_runtime["state"] = "ringing"
        self.assertEqual(updater.check(clock.update_when_idle), "busy")
        self.kill.assert_not_called()
        clock.alarm_runtime["state"] = "idle"
        self.assertEqual(updater.check(clock.update_when_idle), "restored previous player")
        self.assertEqual(updater.LIVE.read_bytes(), b"backup")
        self.download.assert_not_called()

    def test_failed_download_leaves_installation_intact(self):
        self.download.side_effect = OSError("offline")
        with self.assertRaises(OSError):
            updater.check(clock.update_when_idle)
        self.assertEqual(list(updater.BIN.iterdir()), [updater.LIVE])
        self.kill.assert_not_called()


class TestArchive(unittest.TestCase):
    def test_size_limit(self):
        with self.assertRaises(ValueError):
            updater.bounded_copy(io.BytesIO(b"too big"), io.BytesIO(), 4)

    def test_link_rejected(self):
        archive = io.BytesIO()
        with tarfile.open(fileobj=archive, mode="w:gz") as bundle:
            link = tarfile.TarInfo("soloist")
            link.type = tarfile.SYMTYPE
            link.linkname = "/bin/sh"
            bundle.addfile(link)
        archive.seek(0)
        archive.status = 200
        archive.geturl = lambda: updater.URL
        with mock.patch.object(updater.urllib.request, "build_opener") as opener, tempfile.TemporaryDirectory() as root:
            opener.return_value.open.return_value = archive
            with self.assertRaises(ValueError):
                updater.download(Path(root) / "candidate")
            self.assertEqual(list(Path(root).iterdir()), [])


if __name__ == "__main__":
    unittest.main()
