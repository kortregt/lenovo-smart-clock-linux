"""Refresh Spotify's time-limited ARM64 client, independently of the alarm worker."""
import gzip
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request

import soloist

URL = "https://soloist-builds.spotifycdn.com/soloist_release_arm64.tar.gz"
BASE = Path("/data/soloist")
BIN = BASE / "bin"
LIVE = BIN / "soloist"
ROLLBACK = BIN / "soloist.rollback"
PREVIOUS = BIN / "soloist.previous"
LOADER = BASE / "lib/ld-linux-aarch64.so.1"
DAY = 86400
MIB = 1024 * 1024


def build_time(path):
    result = subprocess.run([str(LOADER), "--library-path", str(BASE / "lib"), str(path), "--version"],
                            capture_output=True, text=True, timeout=8, check=True)
    match = re.search(r"^soloist [\d.]+ build (\d+) .*\(linux/aarch64\)", result.stdout)
    if not match:
        raise ValueError("Unexpected Soloist version")
    return int(match[1])


def bounded_copy(source, dest, limit):
    while True:
        block = source.read(128 * 1024)
        if not block:
            break
        limit -= len(block)
        if limit < 0:
            raise ValueError("Soloist archive too large")
        dest.write(block)


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


def download(candidate):
    # Only trust the fixed Spotify HTTPS origin. Do not follow redirects or
    # extract arbitrary archive paths, permissions, links or special files.
    client = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    with tempfile.TemporaryFile() as archive:
        with client.open(URL, timeout=30) as response:
            if response.status != 200 or response.geturl() != URL:
                raise ValueError("Unexpected Spotify download response")
            bounded_copy(response, archive, 32 * MIB)
        archive.seek(0)
        with gzip.GzipFile(fileobj=archive) as compressed, tempfile.TemporaryFile() as raw:
            bounded_copy(compressed, raw, 80 * MIB)
            raw.seek(0)
            with tarfile.open(fileobj=raw, mode="r:") as bundle:
                member = bundle.getmember("soloist")
                if not member.isfile() or member.size > 64 * MIB:
                    raise ValueError("Invalid Soloist archive member")
                with bundle.extractfile(member) as source, candidate.open("xb") as dest:
                    bounded_copy(source, dest, member.size)
                    dest.flush()
                    os.fchmod(dest.fileno(), 0o700)
                    os.fsync(dest.fileno())


def player_pid():
    """Only signal the daemon launched by clock-soloist, never a reused PID."""
    try:
        pid = int((BASE / "state/soloist.pid").read_text())
        proc = Path("/proc") / str(pid)
        args = (proc / "cmdline").read_bytes().split(b"\0")
        if (pid <= 1 or os.readlink(proc / "exe") != str(LOADER) or
                args[1:5] != [b"--library-path", os.fsencode(BASE / "lib"), os.fsencode(LIVE), b"--device-name"]):
            raise ValueError("Unexpected Soloist process")
        return pid
    except (FileNotFoundError, ProcessLookupError):
        return None


def healthy():
    pid = player_pid()
    if not pid:
        return False
    # The process executable is the private glibc loader. Check the mapped
    # client inode as well, so the outgoing player cannot pass this check.
    inode = str(LIVE.stat().st_ino)
    with open(f"/proc/{pid}/maps") as maps:
        if not any(line.split()[4] == inode and line.rstrip().endswith(str(LIVE)) for line in maps):
            return False
    code, state = soloist.api("/status", None, 2)
    return code == 200 and isinstance(state, dict)


def sync_bin():
    fd = os.open(BIN, os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def activate(candidate, pid):
    # The hard link doubles as an unfinished-update marker across power loss.
    os.link(LIVE, ROLLBACK)
    sync_bin()
    os.replace(candidate, LIVE)
    sync_bin()
    if pid:
        os.kill(pid, signal.SIGTERM)


def restore(pid):
    os.replace(ROLLBACK, LIVE)
    sync_bin()
    if pid:
        os.kill(pid, signal.SIGTERM)


def verify_or_restore(when_idle):
    if ROLLBACK.samefile(LIVE):
        ROLLBACK.unlink()
        return "interrupted before replacement"
    for _ in range(30):
        try:
            if healthy():
                os.replace(ROLLBACK, PREVIOUS)
                sync_bin()
                return "updated"
        except (FileNotFoundError, ProcessLookupError, ValueError):
            pass
        time.sleep(2)
    return "restored previous player" if when_idle(restore) else "busy"


def check(when_idle):
    if ROLLBACK.exists():
        return verify_or_restore(when_idle)
    if not soloist.ENABLED.exists() or (BASE / "disable-updates").exists():
        return "disabled"
    now = time.time()
    installed = build_time(LIVE)
    if now < installed + 45 * DAY:
        return "current"
    if not when_idle(None):
        return "busy"
    if shutil.disk_usage(BIN).free < 96 * MIB or shutil.disk_usage(tempfile.gettempdir()).free < 128 * MIB:
        raise OSError("Insufficient space for Soloist update")
    with tempfile.TemporaryDirectory(dir=BIN, prefix=".upgrade-") as directory:
        candidate = Path(directory) / "soloist"
        download(candidate)
        newer = build_time(candidate)
        if newer <= installed or newer <= now - 75 * DAY or newer > now + DAY:
            return "no newer build"
        if not when_idle(lambda pid: activate(candidate, pid)):
            return "busy"
    return verify_or_restore(when_idle)


def run(when_idle):
    time.sleep(60)
    while True:
        try:
            result = check(when_idle)
            if result != "disabled":
                print("Soloist update:", result, file=sys.stderr, flush=True)
            delay = {"busy": 1800, "restored previous player": 12 * 3600}.get(result, DAY)
        except Exception as exc:
            # Network and archive failures must never terminate the scheduler.
            print("Soloist update failed:", type(exc).__name__, file=sys.stderr, flush=True)
            delay = 6 * 3600
        time.sleep(delay)
