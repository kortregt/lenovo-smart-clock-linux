"""Local touchscreen Wi-Fi setup via the standalone image's wpa_supplicant and udhcpc."""
import codecs
from contextlib import suppress
import hashlib
import os
from pathlib import Path
import re
import signal
import socket
import tempfile
import threading
import time

CONTROL = "/run/wpa_supplicant/wlan0"
DHCP_PID = Path("/run/udhcpc.wlan0.pid")
busy = threading.Lock()


class WifiError(Exception):
    pass


def command(sock, text):
    # Never put passphrases/keys in argv, logs, or error messages.
    sock.send(text.encode("ascii"))
    # ATTACH/DETACH can interleave replies with unsolicited scan events.
    deadline = time.monotonic() + 2
    while True:
        reply = sock.recv(65536).decode("utf-8", "replace").rstrip("\n")
        if not reply.startswith("<"):
            break
        if time.monotonic() >= deadline:
            raise WifiError("Wi-Fi request timed out.")
    if reply.startswith(("FAIL", "UNKNOWN COMMAND")) or not reply:
        raise WifiError("Wi-Fi request failed. Try again.")
    return reply


def status(sock):
    return dict(line.split("=", 1) for line in command(sock, "STATUS").splitlines() if "=" in line)


def ssid_bytes(escaped):
    # SCAN_RESULTS and STATUS use wpa_ssid_txt's printf_encode format.
    return codecs.escape_decode(escaped.encode())[0]


def networks(results):
    found = {}
    for line in results.splitlines()[1:]:
        fields = line.split("\t", 4)
        if len(fields) != 5:
            continue
        _, _, strength, flags, name = fields
        try:
            ssid = ssid_bytes(name)
            label = ssid.decode()
            level = int(strength)
        except ValueError:
            continue
        if not 1 <= len(ssid) <= 32 or not label.isprintable() or not label.strip() or "[ESS]" not in flags:
            continue
        if re.search(r"\[WPA2?-[^\]]*\bPSK\b", flags):
            mode = "psk"
        elif re.search(r"WPA|RSN|WEP|OWE|SAE|EAP|WAPI|DPP|OSEN", flags):
            continue
        else:
            mode = "open"
        key = (ssid.hex(), mode, label)
        found[key] = max(level, found.get(key, level))
    return sorted(found, key=found.get, reverse=True)[:32]


def scan(sock, get_ip):
    command(sock, "ATTACH")
    try:
        sock.send(b"SCAN")
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            sock.settimeout(max(0.1, deadline - time.monotonic()))
            event = sock.recv(4096)
            if re.match(rb"<[0-9]+>CTRL-EVENT-SCAN-RESULTS", event):
                break
            if event.startswith(b"FAIL") and not event.startswith(b"FAIL-BUSY"):
                raise WifiError("Could not scan. Try again.")
        else:
            raise WifiError("Scan timed out. Try again.")
    finally:
        sock.settimeout(2)
        command(sock, "DETACH")
    state = status(sock)
    ip = get_ip()
    summary = "Not connected"
    if state.get("wpa_state") == "COMPLETED":
        name = ssid_bytes(state.get("ssid", "")).decode("utf-8", "replace")
        summary = f"{name if name.isprintable() else 'Wi-Fi'} · {ip or 'Getting address…'}"
    rows = networks(command(sock, "SCAN_RESULTS"))
    return "LIST " + summary + "".join(f"\n{key} {mode} {name}" for key, mode, name in rows)


def dhcp(sig):
    pid = int(DHCP_PID.read_text())
    if pid <= 1 or Path(f"/proc/{pid}/comm").read_text().strip() != "udhcpc":
        raise WifiError("DHCP unavailable. Restart the clock.")
    os.kill(pid, sig)


def release_lease(get_ip):
    dhcp(signal.SIGUSR2)
    wait_for(lambda: not get_ip(), 3, "Could not release the old address.")


def wait_for(check, seconds, message):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        result = check()
        if result:
            return result
        time.sleep(0.25)
    raise WifiError(message)


def connect(sock, body, get_ip):
    key, mode, password = (body.get(k) for k in ("ssid", "mode", "password"))
    if not isinstance(key, str) or not re.fullmatch(r"(?:[0-9a-f]{2}){1,32}", key):
        raise WifiError("Choose a network again.")
    if mode == "psk" and isinstance(password, str) and re.fullmatch(r"[ -~]{8,63}", password):
        psk = hashlib.pbkdf2_hmac("sha1", password.encode(), bytes.fromhex(key), 4096, 32).hex()
    elif mode == "open" and password == "":
        psk = None
    else:
        raise WifiError("Enter an 8–63 character password.")

    # SELECT_NETWORK temporarily disables the other profiles. Restore only those
    # that were enabled before saving, and replace our own entry on a retry.
    enabled = []
    previous = []
    priority = 0
    tag = f'"clock-{key}"'
    for line in command(sock, "LIST_NETWORKS").splitlines()[1:]:
        idx, _, _, flags = line.split("\t")
        if "[DISABLED]" not in flags:
            enabled.append(idx)
            priority = max(priority, int(command(sock, f"GET_NETWORK {idx} priority")))
        sock.send(f"GET_NETWORK {idx} id_str".encode())
        if sock.recv(256).decode("utf-8", "replace").strip() == tag:
            previous.append(idx)

    idx = command(sock, "ADD_NETWORK")
    released = False
    try:
        prefix = f"SET_NETWORK {idx} "
        command(sock, prefix + "ssid " + key)
        command(sock, prefix + "key_mgmt " + ("WPA-PSK" if psk else "NONE"))
        if psk:
            command(sock, prefix + "psk " + psk)
        command(sock, prefix + "id_str " + tag)
        command(sock, prefix + f"priority {priority + 1}")
        # Release before switching, so the old lease cannot look like success.
        released = True
        release_lease(get_ip)
        command(sock, "SELECT_NETWORK " + idx)

        def associated():
            state = status(sock)
            return state.get("id") == idx and state.get("wpa_state") == "COMPLETED"

        wait_for(associated, 18, "Could not join. Check the network and password.")
        dhcp(signal.SIGUSR1)
        ip = wait_for(get_ip, 12, "No IP address received. Check the router.")
        if not associated():
            raise WifiError("Connection lost. Try again.")
        for old in previous:
            command(sock, "REMOVE_NETWORK " + old)
        for old in enabled:
            if old not in previous:
                command(sock, f"ENABLE_NETWORK {old} no-connect")
        command(sock, "SAVE_CONFIG")
        return "OK " + ip
    except Exception:
        # The on-disk configuration is still the last working one.
        if released and get_ip():
            with suppress(OSError, ValueError, WifiError):
                release_lease(get_ip)
        try:
            command(sock, "RECONFIGURE")
        finally:
            if released:
                dhcp(signal.SIGUSR1)
        raise


def request(body, get_ip):
    if not busy.acquire(blocking=False):
        return "ERROR Wi-Fi is busy. Try again shortly."
    try:
        with tempfile.TemporaryDirectory(dir="/run") as tmp, socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as sock:
            sock.settimeout(2)
            sock.bind(tmp + "/ctrl")
            sock.connect(CONTROL)
            if body.get("action") == "scan":
                return scan(sock, get_ip)
            if body.get("action") == "connect":
                return connect(sock, body, get_ip)
            return "ERROR Unknown Wi-Fi action."
    except WifiError as exc:
        return "ERROR " + str(exc)
    except (OSError, ValueError):
        return "ERROR Wi-Fi unavailable. Try again shortly."
    finally:
        busy.release()


# Only the root touchscreen may operate wpa_supplicant and signal DHCP.
# Keep this API entirely separate from the unprivileged HTTPS process.
def get_ip():
    import subprocess
    ip = subprocess.run(["ip", "-4", "addr", "show", "wlan0"], capture_output=True, text=True)
    match = re.search(r"inet (\d+\.\d+\.\d+\.\d+)", ip.stdout)
    return match[1] if match else ""


def serve(path="/run/clock/wifi.sock"):
    import http.server
    import json
    import socketserver

    class WifiHandler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_POST(self):
            self.connection.settimeout(5)
            try:
                size = int(self.headers.get("Content-Length", "0"))
                if self.path != "/api/ui/wifi" or not 0 < size <= 2048:
                    raise ValueError()
                body = json.loads(self.rfile.read(size))
                if not isinstance(body, dict):
                    raise ValueError()
                result = request(body, get_ip).encode()
            except (ValueError, OSError):
                self.send_error(400)
                return
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(result)))
            self.end_headers()
            self.wfile.write(result)

    os.umask(0o077)
    Path(path).unlink(missing_ok=True)
    with socketserver.UnixStreamServer(path, WifiHandler) as server:
        os.chmod(path, 0o600)
        server.serve_forever()


if __name__ == "__main__":
    serve()
