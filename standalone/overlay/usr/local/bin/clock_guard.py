#!/usr/bin/env python3
"""Small privileged broker. No network server, no PINs in argv, logs or clockd."""
import datetime
import grp
import hashlib
import hmac
import ipaddress
import json
import os
from pathlib import Path
import pwd
import re
import secrets
import socket
import subprocess
import threading
import time

RUN = Path("/run/clock")
PIN = Path("/data/security/developer.json")
ADMIN = Path("/etc/clock/admin-ip")
DEV_SECONDS = 900
PAIR_SECONDS = 120
MAC = r"(?:[0-9A-F]{2}:){5}[0-9A-F]{2}"


def write(path, text):
    tmp = path.with_suffix(".new")
    with tmp.open("w") as f:
        f.write(text)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)
    fd = os.open(path.parent, os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def derive(pin, salt):
    return hashlib.scrypt(pin.encode(), salt=bytes.fromhex(salt), n=16384, r=8, p=1).hex()


class PinLock:
    def __init__(self, path):
        self.path = path
        self.until = 0
        self.record = None
        if path.exists():
            self.record = json.loads(path.read_text())
            if not isinstance(self.record, dict):
                raise ValueError("Damaged PIN file")
            self.delay()

    def delay(self):
        failures = self.record["failures"]
        if failures >= 5:
            # Restarting the daemon or power cycling restarts the full delay.
            self.until = time.monotonic() + min(900, 30 * 2 ** min(failures - 5, 5))

    def authorize(self, command):
        now = time.monotonic()
        if now < self.until:
            return False
        if self.record is None:
            match = re.fullmatch(r"create ([0-9]{6}) ([0-9]{6})", command)
            if not match or not hmac.compare_digest(*match.groups()):
                return False
            salt = secrets.token_hex(16)
            record = dict(salt=salt, digest=derive(match[1], salt), failures=0)
            write(self.path, json.dumps(record))
            self.record = record
            return True
        match = re.fullmatch(r"unlock ([0-9]{6})", command)
        if not match:
            return False
        ok = hmac.compare_digest(derive(match[1], self.record["salt"]), self.record["digest"])
        self.record["failures"] = 0 if ok else self.record["failures"] + 1
        write(self.path, json.dumps(self.record))
        self.delay()
        return ok


def run(*args):
    return subprocess.run(args, timeout=3, capture_output=True, text=True, check=True).stdout


def rule(*args):
    run("iptables-legacy", "-w", "1", *args)


def lock_ssh():
    try:
        rule("-F", "CLOCK_ADMIN")
    finally:
        # Dropbear forks a session process per connection. Stop those as well.
        subprocess.run(["killall", "-KILL", "dropbear"], stderr=subprocess.DEVNULL, timeout=2)


def open_ssh():
    if not (RUN / "firewall-ready").exists():
        raise ValueError("Network disabled")
    lock_ssh()
    sources = [("usb0", "192.168.7.1")]
    if ADMIN.exists():
        sources.append(("wlan0", str(ipaddress.IPv4Address(ADMIN.read_text().strip()))))
    end = datetime.datetime.fromtimestamp(time.time() + DEV_SECONDS, datetime.timezone.utc)
    try:
        for interface, address in sources:
            rule("-A", "CLOCK_ADMIN", "-i", interface, "-s", address, "-m", "time",
                 "--datestop", end.strftime("%Y-%m-%dT%H:%M:%S"), "-j", "ACCEPT")
        return subprocess.Popen(["/usr/sbin/dropbear", "-F", "-R", "-s", "-j", "-k",
                                 "-I", "180", "-T", "3", "-p", "0.0.0.0:22"])
    except Exception:
        lock_ssh()
        raise


def connect_ports():
    # Spotify chooses ephemeral Connect ports. Mirror only listening sockets of
    # the two actual player processes, never an entire ephemeral port range.
    inodes = set()
    uid = pwd.getpwnam("clocksvc").pw_uid
    for proc in Path("/proc").glob("[0-9]*"):
        try:
            if proc.stat().st_uid != uid:
                continue
            args = (proc / "cmdline").read_bytes().split(b"\0")
            if not (args[0] == b"/usr/local/bin/go-librespot" or
                    args[:4] == [b"/data/soloist/lib/ld-linux-aarch64.so.1", b"--library-path",
                                 b"/data/soloist/lib", b"/data/soloist/bin/soloist"]):
                continue
            for fd in (proc / "fd").iterdir():
                link = os.readlink(fd)
                if link.startswith("socket:["):
                    inodes.add(link[8:-1])
        except OSError:
            continue
    ports = set()
    for table in ("tcp", "tcp6"):
        for line in Path("/proc/net", table).read_text().splitlines()[1:]:
            row = line.split()
            addr, port = row[1].split(":")
            if row[3] == "0A" and int(addr, 16) == 0 and row[9] in inodes and int(port, 16) >= 1024:
                ports.add(int(port, 16))
    return ports


def bluetooth(*args):
    return run("bluetoothctl", *args)


def paired():
    return re.findall(r"Device (" + MAC + r") ", bluetooth("devices", "Paired"))


def stop_pairing():
    subprocess.run(["killall", "bt-agent"], stderr=subprocess.DEVNULL, timeout=2)
    bluetooth("pairable", "off")
    bluetooth("discoverable", "off")


def volume_service():
    # Media account may change only the speaker gain, never request administration.
    path = RUN / "volume.sock"
    path.unlink(missing_ok=True)
    with socket.socket(socket.AF_UNIX) as listener:
        listener.bind(str(path))
        os.chown(path, 0, grp.getgrnam("clockapp").gr_gid)
        os.chmod(path, 0o660)
        listener.listen(4)
        while True:
            with listener.accept()[0] as client:
                try:
                    client.settimeout(1)
                    with client.makefile("rb") as stream:
                        text = stream.readline(24).decode("ascii")
                    if re.fullmatch(r"(set|player) ([0-9]{1,2}|100)\n", text):
                        run("/usr/local/bin/clock-volume", *text.split())
                        client.sendall(b"ok")
                except (ValueError, OSError, subprocess.SubprocessError):
                    pass


class Guard:
    def __init__(self):
        try:
            self.pin = PinLock(PIN)
        except (OSError, ValueError, KeyError, TypeError):
            self.pin = None  # Never treat an unreadable PIN as a fresh enrollment.
        self.dev = self.bt = self.poll = 0
        self.ssh = self.agent = self.ports = None
        self.bt_ready = False
        self.devices = []
        self.message = "Developer Mode locked"
        self.last = None

    def command(self, text):
        self.last = None
        self.message = "Request failed"
        if text == "lock":
            self.dev = 0
            lock_ssh()
            self.message = "Developer Mode locked"
        elif text.startswith(("unlock ", "create ")):
            if self.pin is None:
                self.message = "PIN storage unavailable"
            elif self.pin.authorize(text):
                self.ssh = open_ssh()
                self.dev = time.monotonic() + DEV_SECONDS
                self.message = "SSH enabled for 15 minutes"
            else:
                self.message = "PIN incorrect or locked"
        elif text == "pair":
            stop_pairing()
            self.bt_ready = True
            self.agent = subprocess.Popen(["bt-agent", "-c", "NoInputNoOutput"],
                                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.bt = time.monotonic() + PAIR_SECONDS
            bluetooth("pairable", "on")
            bluetooth("discoverable", "on")
            self.message = "Bluetooth pairing open"
        elif text == "close":
            self.bt = 0
            stop_pairing()
            self.message = "Bluetooth pairing closed"
        elif re.fullmatch(r"(trust|remove) " + MAC, text):
            action, address = text.split()
            if address in paired():
                bluetooth(action, address)
                self.message = "Bluetooth device " + ("trusted" if action == "trust" else "removed")
                if action == "trust":
                    self.bt = 0
        self.poll = 0

    def tick(self):
        now = time.monotonic()
        if self.ssh is not None and (now >= self.dev or self.ssh.poll() is not None):
            lock_ssh()
            self.ssh = None
            self.message = "Developer Mode locked"
            self.dev = 0
        if self.agent is not None and (now >= self.bt or self.agent.poll() is not None):
            stop_pairing()
            self.agent = None
            self.bt = 0
            self.message = "Bluetooth pairing closed"
        if now >= self.poll:
            self.poll = now + 5
            try:
                if not self.bt_ready and not self.agent:
                    stop_pairing()
                    self.bt_ready = True
                self.devices = paired()
            except (OSError, subprocess.SubprocessError):
                self.bt_ready = False
            if (RUN / "firewall-ready").exists():
                ports = connect_ports()
                if ports != self.ports:
                    rule("-F", "CLOCK_MUSIC")
                    for port in sorted(ports):
                        rule("-A", "CLOCK_MUSIC", "-p", "tcp", "--dport", str(port), "-j", "ACCEPT")
                    self.ports = ports
        dev, bt, wait = (max(0, int(t - now + .99)) for t in (self.dev, self.bt, self.pin.until if self.pin else 0))
        status = f"{int(self.pin is None or self.pin.record is not None)} {dev} {bt} {wait}\n{self.message}\n"
        status += "".join(d + "\n" for d in self.devices)
        if status != self.last:
            write(RUN / "security", status)
            self.last = status


def main():
    os.umask(0o077)
    if not os.path.ismount("/data"):
        time.sleep(5)
        return
    threading.Thread(target=volume_service, daemon=True).start()
    if (RUN / "firewall-ready").exists():
        lock_ssh()
    guard = Guard()
    path = RUN / "admin.sock"
    path.unlink(missing_ok=True)
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as control:
        control.bind(str(path))
        os.chmod(path, 0o600)
        control.settimeout(.5)
        while True:
            try:
                guard.tick()
                guard.command(control.recv(80).decode("ascii"))
            except socket.timeout:
                continue
            except (ValueError, OSError, subprocess.SubprocessError):
                guard.message = "Check security setup"
                time.sleep(.2)


if __name__ == "__main__":
    main()
