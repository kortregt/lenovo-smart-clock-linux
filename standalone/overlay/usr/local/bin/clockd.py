#!/usr/bin/env python3
"""
SmartClockOS Daemon (clockd)
- Live standalone weather, 5-day forecast & sunrise/sunset (Open-Meteo, no API key)
- Spotify library via go-librespot and optional on-device playback via Soloist
- Alarm engine supporting uploaded custom sounds, shuffled Spotify playlists,
  smooth in-playback volume ramp, Spotify drop fallback, and Easy/Medium/Hard math challenge
- Mobile-friendly Web UI & JSON/UI API over HTTPS on port 8443
"""
import calendar
import hashlib
import socket
import ssl
import copy
import http.server
from pathlib import Path
import json
import os
import secrets
import signal
import tempfile
from http.cookies import SimpleCookie
import re
import socketserver
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from datetime import datetime, timedelta

sys.path.insert(0, "/usr/local/lib/smartclock")
import math_challenge
import soloist
import soloist_update

DATA_DIR = "/data"
SOUNDS_DIR = "/data/sounds"
SPOTIFY_DIR = "/data/spotify"
CONFIG_FILE = "/data/clock/config.json"
BUILTINS = "/usr/local/share/clock/sounds"
PAIR_FILE = "/data/clock/sessions.json"
PAIR_CODE = f"{secrets.randbelow(1000000):06d}"
PAIR_UNTIL = time.monotonic() + 300
SESSION_TTL = 30 * 86400
sessions = {}
PHONE_LIST = "/run/clock/app/phones"
LOCAL_SOCKET = "/run/clock/app/api.sock"
pair_attempts = []
upload_lock = threading.Lock()
weather_refresh = threading.Event()
RUN_DIR = "/run/clock/app"
WEATHER_FILE = "/run/clock/app/weather"
FORECAST_FILE = "/run/clock/app/forecast"
SUN_FILE = "/run/clock/app/sun"
MEDIA_FILE = "/run/clock/app/media"
COVER_FILE = "/run/clock/app/cover.jpg"
ALARM_STATE_FILE = "/run/clock/app/alarm"
ALARM_NEXT_FILE = "/run/clock/app/alarm-next"
SETTINGS_RUN_FILE = "/run/clock/app/settings.json"
ALARMS_RUN_FILE = "/run/clock/app/alarms.json"
SPOTIFY_STATE_FILE = "/run/clock/app/spotify_state.json"
SOUNDS_RUN_FILE = "/run/clock/app/sounds.json"
UI_SETTINGS_FILE = "/run/clock/app/ui_settings.txt"
UI_ALARMS_FILE = "/run/clock/app/ui_alarms.txt"
UI_SOUNDS_FILE = "/run/clock/app/ui_sounds.txt"
WEB_UI_FILE = "/usr/local/share/smartclock/web_ui.html"

LIBRESPOT_URL = "http://127.0.0.1:3678"
VOLUME_BIN = "/usr/local/bin/clock-volume"
PLAY_TIMEOUT = 10
SNOOZE_SECONDS = 540
RING_MAX_SECONDS = 1800
DUCK_VOLUME = 30
DUCK_TIMEOUT_S = 20

VALID_FACES = {
    "standby_bold", "float", "standby_night", "classic", "watch_modular",
    "numerals_duo", "watch_analog", "flip", "horizon", "orbit", "words", "nixie",
}
VALID_MATH = {"off", "easy", "medium", "hard"}
VALID_EXTS = {".wav", ".mp3", ".ogg", ".flac", ".m4a", ".aac", ".opus"}


DEFAULT_CONFIG = {
    "face": "standby_bold",
    "accent": "#ff453a",
    "time_format": 12,
    "temp_unit": "F",
    "icon_style": "ha",
    "weather_bg": True,
    "clock_anim": True,
    "numerals": "arabic",
    "night_mode_auto": True,
    "night_mode_manual": False,
    "location": {"lat": None, "lon": None, "city": ""},
    "alarms": [
        {
            "id": 1,
            "enabled": False,
            "hour": 7,
            "minute": 0,
            "days": "Weekdays",
            "label": "Morning",
            "volume": 65,
            "fade_seconds": 30,
            "source_type": "sound",
            "sound_file": "chime.wav",
            "spotify_uri": "",
            "spotify_name": "",
            "spotify_type": "playlist",
            "daily_new_song": True,
            "fallback_sound": "chime.wav",
            "math": "off",
        },
        {
            "id": 2,
            "enabled": False,
            "hour": 8,
            "minute": 30,
            "days": "Weekends",
            "label": "Weekend",
            "volume": 60,
            "fade_seconds": 30,
            "source_type": "sound",
            "sound_file": "soft-bells.wav",
            "spotify_uri": "",
            "spotify_name": "",
            "spotify_type": "playlist",
            "daily_new_song": True,
            "fallback_sound": "soft-bells.wav",
            "math": "off",
        },
        {
            "id": 3,
            "enabled": False,
            "hour": 9,
            "minute": 0,
            "days": "Once",
            "label": "Alarm 3",
            "volume": 65,
            "fade_seconds": 30,
            "source_type": "sound",
            "sound_file": "beeps.wav",
            "spotify_uri": "",
            "spotify_name": "",
            "spotify_type": "playlist",
            "daily_new_song": True,
            "fallback_sound": "chime.wav",
            "math": "off",
        },
    ],
}

config_lock = threading.Lock()
alarm_lock = threading.RLock()
config = {}


def publish_file(tmp, path, durable):
    os.replace(tmp, path)
    if durable:
        fd = os.open(os.path.dirname(path), os.O_RDONLY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)


def atomic_write(path, content, binary=False):
    durable = path in (CONFIG_FILE, CONFIG_FILE + ".good", PAIR_FILE)
    tmp = f"{path}.{threading.get_ident()}.tmp"
    try:
        with open(tmp, "wb") as f:
            f.write(content if binary else content.encode("utf-8"))
            if durable:
                f.flush()
                os.fsync(f.fileno())
        publish_file(tmp, path, durable)
    finally:
        Path(tmp).unlink(missing_ok=True)


def sanitize_pipe(s):
    return str(s or "").replace("|", "/").replace("\n", " ").replace("\r", "").strip()


def list_sounds():
    files = {}
    for folder in (SOUNDS_DIR, BUILTINS):
        for name in sorted(os.listdir(folder)):
            file = os.path.join(folder, name)
            if os.path.splitext(name)[1].lower() in VALID_EXTS and os.path.isfile(file):
                files[name] = {"name": name, "size": os.stat(file).st_size, "builtin": folder == BUILTINS}
    return list(files.values())


def refresh_sounds_runtime():
    sounds = list_sounds()
    atomic_write(SOUNDS_RUN_FILE, json.dumps(sounds))
    atomic_write(UI_SOUNDS_FILE, "\n".join(s["name"] for s in sounds) + "\n")
    return sounds


def get_wlan_ip():
    try:
        out = subprocess.check_output(["ip", "-4", "addr", "show", "wlan0"], text=True, timeout=2)
        m = re.search(r"inet (\d+\.\d+\.\d+\.\d+)", out)
        if m:
            return m.group(1)
    except Exception:
        pass
    return ""


def get_volume():
    try:
        out = subprocess.check_output([VOLUME_BIN, "get"], text=True, timeout=2).strip()
        return int(out)
    except Exception:
        return 50


def set_volume(level, from_player=False):
    level = max(0, min(100, int(level)))
    try:
        with socket.socket(socket.AF_UNIX) as conn:
            conn.settimeout(3)
            conn.connect("/run/clock/volume.sock")
            conn.sendall(f"{'player' if from_player else 'set'} {level}\n".encode())
            conn.recv(16)
    except OSError:
        pass


def write_ui_runtime_files_locked(sp_connected=None, sp_user=None):
    if sp_connected is None and os.path.exists(SPOTIFY_STATE_FILE):
        try:
            st = json.loads(Path(SPOTIFY_STATE_FILE).read_text())
            sp_connected = bool(st.get("connected"))
            sp_user = st.get("username", "")
        except Exception:
            sp_connected, sp_user = False, ""
    s_lines = [
        f"pair_code={PAIR_CODE}",
        f"face={config.get('face', 'standby_bold')}",
        f"accent={config.get('accent', '#ff453a')}",
        f"time_format={int(config.get('time_format', 12))}",
        f"temp_unit={config.get('temp_unit', 'F')}",
        f"icon_style={config.get('icon_style', 'ha')}",
        f"weather_bg={1 if config.get('weather_bg', True) else 0}",
        f"clock_anim={1 if config.get('clock_anim', True) else 0}",
        f"numerals={config.get('numerals', 'arabic')}",
        f"night_mode_auto={1 if config.get('night_mode_auto', True) else 0}",
        f"night_mode_manual={1 if config.get('night_mode_manual', False) else 0}",
        f"city={sanitize_pipe(config.get('location', {}).get('city', ''))}",
        f"ip={get_wlan_ip()}",
        f"sp_connected={1 if sp_connected else 0}",
        f"sp_user={sanitize_pipe(sp_user)}",
    ]
    atomic_write(UI_SETTINGS_FILE, "\n".join(s_lines) + "\n")

    a_lines = []
    for a in config.get("alarms", []):
        src_type = a.get("source_type", "sound")
        src_disp = a.get("spotify_name") or a.get("spotify_uri") if src_type == "spotify" else a.get("sound_file", "chime.wav")
        a_lines.append("|".join([
            str(a.get("id", 0)),
            "1" if a.get("enabled") else "0",
            str(int(a.get("hour", 7))),
            str(int(a.get("minute", 0))),
            sanitize_pipe(a.get("days", "Every day")),
            sanitize_pipe(src_type),
            sanitize_pipe(src_disp),
            "1" if a.get("daily_new_song", True) else "0",
            sanitize_pipe(a.get("sound_file", "chime.wav")),
            sanitize_pipe(a.get("spotify_uri", "")),
            sanitize_pipe(a.get("label", "Alarm")),
            sanitize_pipe(a.get("math", "off")),
            str(int(a.get("volume", 65))),
            str(int(a.get("fade_seconds", 30))),
        ]))
    atomic_write(UI_ALARMS_FILE, "\n".join(a_lines) + ("\n" if a_lines else ""))
    refresh_sounds_runtime()


def save_config_locked(candidate=None):
    global config
    if candidate is None:
        candidate = config
    encoded = json.dumps(candidate, indent=2)
    # The primary file is the commit point. Never apply a rejected edit to the scheduler.
    atomic_write(CONFIG_FILE, encoded)
    config = candidate
    try:
        atomic_write(CONFIG_FILE + ".good", encoded)
    except OSError:
        print("Could not refresh the recovery copy", file=sys.stderr)
    try:
        publish_config_locked()
    except OSError:
        print("Could not refresh the clock UI", file=sys.stderr)


def publish_config_locked():
    settings_out = {
        "face": config.get("face", "standby_bold"),
        "accent": config.get("accent", "#ff453a"),
        "time_format": int(config.get("time_format", 12)),
        "temp_unit": config.get("temp_unit", "F"),
        "icon_style": config.get("icon_style", "ha"),
        "weather_bg": bool(config.get("weather_bg", True)),
        "clock_anim": bool(config.get("clock_anim", True)),
        "numerals": config.get("numerals", "arabic"),
        "night_mode_auto": bool(config.get("night_mode_auto", True)),
        "night_mode_manual": bool(config.get("night_mode_manual", False)),
        "city": config.get("location", {}).get("city", ""),
        "ip": get_wlan_ip(),
    }
    atomic_write(SETTINGS_RUN_FILE, json.dumps(settings_out))
    atomic_write(ALARMS_RUN_FILE, json.dumps(config.get("alarms", [])))
    write_ui_runtime_files_locked()
    write_next_alarm_locked()


def read_config(path):
    loaded = json.loads(Path(path).read_text())
    if not isinstance(loaded, dict) or not isinstance(loaded.get("alarms"), list):
        raise ValueError("No alarm list")
    result = json.loads(json.dumps(DEFAULT_CONFIG))
    result.update(loaded)
    # Older releases silently populated coordinates. Require fresh consent.
    if loaded.get("weather_opt_in") is not True:
        result["location"] = dict(DEFAULT_CONFIG["location"])
    if (result["face"] not in VALID_FACES or result["time_format"] not in (12, 24)
            or not isinstance(result["location"], dict)
            or not re.fullmatch(r"#[0-9a-fA-F]{6}", result["accent"])):
        raise ValueError("Invalid clock settings")
    result["alarms"] = [validate_alarm(a) for a in loaded["alarms"]]
    return result


def load_config():
    global config
    with config_lock:
        for path in (CONFIG_FILE, CONFIG_FILE + ".good"):
            try:
                config = read_config(path)
                break
            except FileNotFoundError:
                continue
            except (ValueError, KeyError, TypeError, AttributeError):
                os.replace(path, path + ".bad-" + secrets.token_hex(4))
                print("Preserved unreadable clock configuration", file=sys.stderr)
        else:
            config = json.loads(json.dumps(DEFAULT_CONFIG))
        save_config_locked()


def valid_session(row):
    now = time.time()
    return row["expires"] - SESSION_TTL <= now < row["expires"]


def save_sessions(updated):
    global sessions
    atomic_write(PAIR_FILE, json.dumps(updated))
    sessions = updated
    publish_phones()


def publish_phones():
    atomic_write(PHONE_LIST, "".join(f"{r['id']} {r['name']}\n" for r in sessions.values() if valid_session(r)))


def load_sessions():
    global sessions
    try:
        rows = json.loads(Path(PAIR_FILE).read_text())
        if not isinstance(rows, dict) or len(rows) > 12:
            raise ValueError()
        for key, row in rows.items():
            if not (re.fullmatch("[0-9a-f]{64}", key) and re.fullmatch("[0-9a-f]{12}", row["id"])
                    and re.fullmatch("[a-zA-Z0-9 _-]{1,20}", row["name"]) and type(row["expires"]) is int):
                raise ValueError()
        sessions = rows
    except (OSError, ValueError, TypeError, KeyError):
        sessions = {}
    publish_phones()


def rotate_code():
    global PAIR_CODE, PAIR_UNTIL
    PAIR_CODE = f"{secrets.randbelow(1000000):06d}"
    PAIR_UNTIL = time.monotonic() + 300
    write_ui_runtime_files_locked()


# ---------------- HTTP Helpers ----------------

def http_json(url, method="GET", payload=None, timeout=8):
    data = None
    headers = {"User-Agent": "SmartClockOS/2.0"}
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        raw = resp.read()
        if not raw:
            return resp.status, None
        try:
            return resp.status, json.loads(raw.decode("utf-8"))
        except Exception:
            return resp.status, raw.decode("utf-8", "replace")


def spotify_api(path, method="GET", payload=None, timeout=8):
    if (path == "/status" or path.startswith("/player/")) and soloist.ENABLED.exists():
        return soloist.api(path, payload, timeout)
    return library_api(path, method, payload, timeout)


def library_api(path, method="GET", payload=None, timeout=8):
    try:
        return http_json(LIBRESPOT_URL + path, method=method, payload=payload, timeout=timeout)
    except urllib.error.HTTPError as e:
        raw = e.read().decode("utf-8", "replace") if e.fp else ""
        try:
            return e.code, json.loads(raw)
        except Exception:
            return e.code, {"error": raw or str(e)}
    except Exception as e:
        return 503, {"error": str(e)}


# ---------------- Weather (Open-Meteo + Sunrise/Sunset) ----------------

WMO_MAP = {
    0: ("sunny", "clear-night", "Clear"),
    1: ("sunny", "clear-night", "Mainly clear"),
    2: ("partlycloudy", "partlycloudy-night", "Partly cloudy"),
    3: ("cloudy", "cloudy", "Cloudy"),
    45: ("fog", "fog", "Fog"),
    48: ("fog", "fog", "Rime fog"),
    51: ("rainy", "rainy", "Light drizzle"),
    53: ("rainy", "rainy", "Drizzle"),
    55: ("rainy", "rainy", "Heavy drizzle"),
    56: ("snowy-rainy", "snowy-rainy", "Freezing drizzle"),
    57: ("snowy-rainy", "snowy-rainy", "Freezing drizzle"),
    61: ("rainy", "rainy", "Light rain"),
    63: ("rainy", "rainy", "Rain"),
    65: ("pouring", "pouring", "Heavy rain"),
    66: ("snowy-rainy", "snowy-rainy", "Freezing rain"),
    67: ("snowy-rainy", "snowy-rainy", "Freezing rain"),
    71: ("snowy", "snowy", "Light snow"),
    73: ("snowy", "snowy", "Snow"),
    75: ("snowy", "snowy", "Heavy snow"),
    77: ("snowy", "snowy", "Snow grains"),
    80: ("rainy", "rainy", "Rain showers"),
    81: ("rainy", "rainy", "Rain showers"),
    82: ("pouring", "pouring", "Heavy showers"),
    85: ("snowy", "snowy", "Snow showers"),
    86: ("snowy", "snowy", "Heavy snow"),
    95: ("lightning", "lightning", "Thunderstorm"),
    96: ("lightning-rainy", "lightning-rainy", "Thunderstorm"),
    99: ("lightning-rainy", "lightning-rainy", "Severe storm"),
}


def wmo_to_cond(code, is_day=True):
    day_c, night_c, label = WMO_MAP.get(int(code), ("cloudy", "cloudy", "Cloudy"))
    return (day_c if is_day else night_c), label


def fetch_weather_once():
    with config_lock:
        loc = dict(config.get("location") or {})
        unit = config.get("temp_unit", "F")
    if loc.get("lat") is None or loc.get("lon") is None:
        return False

    tunit = "fahrenheit" if unit == "F" else "celsius"
    sym = "°F" if unit == "F" else "°C"
    url = (
        "https://api.open-meteo.com/v1/forecast?"
        f"latitude={loc['lat']}&longitude={loc['lon']}"
        "&current=temperature_2m,weather_code,is_day"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset"
        f"&temperature_unit={tunit}&timezone=auto&forecast_days=5"
    )
    try:
        _, data = http_json(url, timeout=12)
        if not isinstance(data, dict) or "current" not in data:
            return False
        with config_lock:
            if config["location"] != loc or config["temp_unit"] != unit:
                return False
        cur = data["current"]
        cond, label = wmo_to_cond(cur.get("weather_code", 0), bool(cur.get("is_day", 1)))
        temp = round(float(cur.get("temperature_2m", 0)))

        daily = data.get("daily", {})
        times = daily.get("time", [])
        codes = daily.get("weather_code", [])
        highs = daily.get("temperature_2m_max", [])
        lows = daily.get("temperature_2m_min", [])
        sunrises = daily.get("sunrise", [])
        sunsets = daily.get("sunset", [])

        hi0 = round(float(highs[0])) if highs else temp
        lo0 = round(float(lows[0])) if lows else temp
        # Line 1: condition, Line 2: display text, Line 3: H|L|temp_num
        atomic_write(WEATHER_FILE, f"{cond}\n{temp}{sym}  {label}\n{hi0}|{lo0}|{temp}\n")

        lines = []
        for i in range(min(5, len(times), len(codes), len(highs), len(lows))):
            dcond, _ = wmo_to_cond(codes[i], True)
            if i == 0:
                dname = "Today"
            else:
                try:
                    dname = datetime.strptime(times[i], "%Y-%m-%d").strftime("%a")
                except Exception:
                    dname = times[i]
            lines.append(f"{dcond}|{dname}|{round(float(highs[i]))}|{round(float(lows[i]))}")
        if lines:
            atomic_write(FORECAST_FILE, "\n".join(lines) + "\n")

        if sunrises and sunsets:
            try:
                sr_dt = datetime.strptime(sunrises[0], "%Y-%m-%dT%H:%M")
                ss_dt = datetime.strptime(sunsets[0], "%Y-%m-%dT%H:%M")
                atomic_write(
                    SUN_FILE,
                    f"{int(sr_dt.timestamp())}|{int(ss_dt.timestamp())}|{sr_dt.strftime('%H:%M')}|{ss_dt.strftime('%H:%M')}\n",
                )
            except Exception:
                pass
        return True
    except Exception as e:
        print("Weather fetch failed:", type(e).__name__, file=sys.stderr)
        return False


def weather_loop():
    while True:
        try:
            ok = fetch_weather_once()
        except OSError:
            ok = False
        weather_refresh.wait(600 if ok else 30)
        weather_refresh.clear()


# ---------------- Spotify Sync Loop ----------------

spotify_snapshot = None
last_cover_url = ""
last_spotify_vol = -1


def spotify_sync_loop():
    global last_cover_url, last_spotify_vol, spotify_snapshot
    prev_conn = None
    prev_ip = ""
    while True:
        code, st = spotify_api("/status", timeout=4)
        connected = (code == 200 and isinstance(st, dict))
        snapshot = {k: st.get(k) for k in ("username", "stopped", "paused", "track")} if connected else None
        uname = st.get("username", "") if connected else ""
        state_obj = {
            "connected": connected,
            "username": uname,
            "device_name": st.get("device_name", "Smart Clock") if connected else "Smart Clock",
            "stopped": st.get("stopped", True) if connected else True,
            "paused": st.get("paused", False) if connected else False,
            "shuffle": st.get("shuffle_context", False) if connected else False,
            "volume": st.get("volume", 50) if connected else get_volume(),
        }
        atomic_write(SPOTIFY_STATE_FILE, json.dumps(state_obj))
        cur_ip = get_wlan_ip()
        if connected != prev_conn or cur_ip != prev_ip:
            prev_conn = connected
            prev_ip = cur_ip
            with config_lock:
                write_ui_runtime_files_locked(sp_connected=connected, sp_user=uname)

        if connected:
            svol = st.get("volume")
            if isinstance(svol, int) and svol != last_spotify_vol:
                with alarm_lock:
                    if last_spotify_vol != -1 and alarm_runtime["state"] != "ringing":
                        set_volume(svol, from_player=True)
                last_spotify_vol = svol

            track = st.get("track") or {}
            if st.get("stopped") or st.get("buffering") or not track.get("name"):
                m_state = "idle"
            elif st.get("paused"):
                m_state = "paused"
            else:
                m_state = "playing"

            title = track.get("name", "")
            artists = ", ".join(track.get("artist_names") or [])
            album = track.get("album_name", "")
            dur_s = int((track.get("duration") or 0) // 1000)
            pos_s = int((track.get("position") or 0) // 1000)
            cover_url = track.get("album_cover_url") or ""
            cover_path = ""
            if cover_url.startswith("https://") and urllib.parse.urlsplit(cover_url).hostname in ("i.scdn.co", "image-cdn-ak.spotifycdn.com", "image-cdn-fa.spotifycdn.com"):
                if cover_url != last_cover_url or not os.path.exists(COVER_FILE):
                    try:
                        req = urllib.request.Request(cover_url, headers={"User-Agent": "SmartClockOS/2.0"})
                        with urllib.request.urlopen(req, timeout=8) as r:
                            image = r.read(2097153)
                            if len(image) > 2097152:
                                raise ValueError("cover too large")
                            atomic_write(COVER_FILE, image, binary=True)
                        last_cover_url = cover_url
                    except Exception:
                        pass
                if last_cover_url == cover_url and os.path.exists(COVER_FILE):
                    cover_path = COVER_FILE

            media_txt = (
                f"state={m_state}\n"
                f"title={sanitize_pipe(title)}\n"
                f"artist={sanitize_pipe(artists)}\n"
                f"album={sanitize_pipe(album)}\n"
                f"duration={dur_s}\n"
                f"position={pos_s}\n"
                f"position_at={int(time.time())}\n"
                f"cover={cover_path}\n"
                f"uri={track.get('uri', '')}\n"
            )
            snapshot["cover_ready"] = bool(cover_path)
            atomic_write(MEDIA_FILE, media_txt)
        else:
            atomic_write(MEDIA_FILE, "state=idle\n")

        spotify_snapshot = snapshot
        time.sleep(1.0)


# ---------------- Alarm Engine + Math Challenge ----------------

alarm_runtime = {
    "state": "idle",        # idle | ringing | snoozed
    "occurrence": "",
    "alarm_id": 0,
    "label": "",
    "snooze_until": 0,
    "started_at": 0,
    "saved_volume": 50,
    "started_spotify": False,
    "stop_event": None,
    "ringer_thread": None,
    "math_level": "off",
    "math_problems": [],    # list of (text, answer)
    "math_idx": 0,
    "math_misses": 0,
    "snoozes_left": -1,     # -1 = unlimited (math off), 1 -> 0 when math on
    "duck_until": 0.0,
    "active_cfg": None,
}


def write_alarm_state():
    probs = alarm_runtime["math_problems"]
    idx = alarm_runtime["math_idx"]
    q_txt = probs[idx][0] if (probs and idx < len(probs)) else ""
    txt = (
        f"state={alarm_runtime['state']}\n"
        f"occurrence={alarm_runtime['occurrence']}\n"
        f"alarm={alarm_runtime['alarm_id']}\n"
        f"snooze_until={alarm_runtime['snooze_until']}\n"
        f"label={sanitize_pipe(alarm_runtime['label'])}\n"
        f"math={alarm_runtime['math_level']}\n"
        f"math_idx={idx}\n"
        f"math_total={len(probs)}\n"
        f"math_q={q_txt}\n"
        f"snoozes_left={alarm_runtime['snoozes_left']}\n"
    )
    atomic_write(ALARM_STATE_FILE, txt)


def alarm_matches_weekday(days_str, weekday_iso):
    d = (days_str or "Every day").replace("_", " ")
    if d == "Weekdays":
        return weekday_iso <= 5
    if d == "Weekends":
        return weekday_iso >= 6
    if d in ("Every day", "Once"):
        return True
    names = {1: "Mon", 2: "Tue", 3: "Wed", 4: "Thu", 5: "Fri", 6: "Sat", 7: "Sun"}
    return names[weekday_iso] in [x.strip() for x in d.split(",")]


def next_alarm_locked(now):
    best = None
    for a in config.get("alarms", []):
        if not a.get("enabled"):
            continue
        h, m = int(a.get("hour", 7)), int(a.get("minute", 0))
        days = a.get("days", "Every day")
        for delta in range(8):
            cand_date = (now + timedelta(days=delta)).date()
            cand = datetime(cand_date.year, cand_date.month, cand_date.day, h, m)
            if cand <= now:
                continue
            if alarm_matches_weekday(days, cand.isoweekday()):
                if best is None or cand < best:
                    best = cand
                break
    return best


def write_next_alarm_locked():
    best = next_alarm_locked(datetime.now())
    out = best.strftime("%a %H:%M") + "\n" if best else "\n"
    if not os.path.exists(ALARM_NEXT_FILE) or Path(ALARM_NEXT_FILE).read_text() != out:
        atomic_write(ALARM_NEXT_FILE, out)


def fetch_context_tracks(uri, limit=100):
    enc = urllib.parse.quote(uri, safe="")
    deadline = time.monotonic() + 7
    last_data = None
    while time.monotonic() < deadline:
        code, data = spotify_api(f"/context/tracks?uri={enc}", timeout=6)
        if code != 200 or not isinstance(data, dict):
            return []
        last_data = data
        if data.get("ready"):
            tracks = (data.get("tracks") or [])[:limit]
            if all((t.get("track") or {}).get("name") for t in tracks):
                break
        time.sleep(0.5)
    if not last_data:
        return []
    out = []
    for entry in (last_data.get("tracks") or [])[:limit]:
        if not isinstance(entry, dict):
            continue
        turi = entry.get("uri") or ""
        tmeta = entry.get("track") or {}
        if not turi.startswith("spotify:track:") or not tmeta.get("name"):
            continue
        out.append({
            "uri": turi,
            "name": tmeta["name"],
            "artist": ", ".join(tmeta.get("artist_names") or []),
            "album": tmeta.get("album_name") or "",
        })
    return out


# Playback processes are owned by their individual preview/alarm. A late Stop must
# never signal another app or the next alarm.
preview_event = threading.Event()
player_lock = threading.Lock()
formats = {".wav": "wav", ".mp3": "mp3", ".ogg": "ogg", ".opus": "ogg",
           ".m4a": "mov", ".aac": "aac", ".flac": "flac"}


def audio_command(path, ext):
    return ["ffmpeg", "-nostdin", "-v", "error", "-protocol_whitelist", "file,pipe",
            "-f", formats[ext], "-i", path, "-map", "0:a:0", "-vn", "-ar", "48000", "-ac", "2"]


def play_local_sound_once(name, stop):
    if not valid_name(name):
        return False
    builtin = os.path.join(BUILTINS, name)
    path = os.path.join(SOUNDS_DIR, name)
    processes = []
    try:
        if stop.is_set():
            return True
        if os.path.isfile(builtin):
            processes.append(subprocess.Popen(["aplay", "-q", builtin], stderr=subprocess.DEVNULL))
        else:
            ext = os.path.splitext(name)[1].lower()
            decoder = subprocess.Popen(audio_command(path, ext) + ["-f", "s16le", "-"],
                                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            processes.append(decoder)
            processes.append(subprocess.Popen(["aplay", "-q", "-t", "raw", "-f", "S16_LE",
                                                "-c", "2", "-r", "48000"], stdin=decoder.stdout,
                                               stderr=subprocess.DEVNULL))
            decoder.stdout.close()
        while processes[-1].poll() is None:
            if stop.wait(.08):
                return True
        return all(p.wait(timeout=1) == 0 for p in processes)
    except (OSError, subprocess.TimeoutExpired, KeyError):
        return False
    finally:
        for proc in processes:
            if proc.poll() is None:
                proc.kill()
            proc.wait()


def volume_ramp_worker(start_vol, target_vol, fade_s, stop_event):
    start = time.monotonic()
    last = None
    while not stop_event.is_set():
        now = time.monotonic()
        part = min(1, (now - start) / fade_s) if fade_s else 1
        desired = round(start_vol + (target_vol - start_vol) * part)
        with alarm_lock:
            if stop_event.is_set():
                return
            if now < alarm_runtime["duck_until"]:
                desired = min(desired, DUCK_VOLUME)
            if last != desired:
                set_volume(desired)
                last = desired
        stop_event.wait(.5)


def recover_player(code_when_missing):
    """A wedged player must not block the fallback. Init respawns this specific service."""
    try:
        if soloist.ENABLED.exists():
            pid = int(Path("/data/soloist/state/soloist.pid").read_text())
            executable = "/data/soloist/lib/ld-linux-aarch64.so.1"
            args = [b"--library-path", b"/data/soloist/lib", b"/data/soloist/bin/soloist"]
        else:
            result = subprocess.run(["pidof", "go-librespot"], capture_output=True, timeout=1)
            if result.returncode == 1:
                return code_when_missing
            pid = int(result.stdout)
            executable = "/usr/local/bin/go-librespot"
            args = [b"--config_dir", b"/data/spotify"]
        process = Path("/proc") / str(pid)
        if (pid <= 1 or os.readlink(process / "exe") != executable
                or (process / "cmdline").read_bytes().split(b"\0")[1:1 + len(args)] != args):
            return False
        os.kill(pid, signal.SIGTERM)
        for _ in range(15):
            if not process.exists():
                return True
            time.sleep(.1)
    except FileNotFoundError:
        return code_when_missing
    except (OSError, ValueError, subprocess.TimeoutExpired):
        pass
    return False


def ensure_quiet():
    """Under player_lock, verify playback before releasing ownership or changing volume."""
    if soloist.ENABLED.exists():
        code, state = spotify_api("/status", timeout=.7)
        if code == 204 or (code == 200 and (state.get("stopped") or state.get("paused"))):
            return True
    for endpoint in ("/player/pause", "/player/stop"):
        spotify_api(endpoint, "POST", timeout=.7)
        code, state = spotify_api("/status", timeout=.7)
        if code == 204 or (code == 200 and isinstance(state, dict)
                           and (state.get("stopped") or state.get("paused"))):
            return True
    return recover_player(code == 503)


def spotify_uri(uri):
    if uri and uri.startswith("spotify:user:"):
        parts = uri.split(":")
        if len(parts) == 4 and parts[3] == "collection":
            return "spotify:collection:tracks"
        if len(parts) == 5 and parts[3] == "playlist":
            return "spotify:playlist:" + parts[4]
    return uri


def search_error(code):
    return {204: "Choose Smart Clock in your Spotify app first.",
            404: "Search is disabled in the Spotify player.",
            429: "Too many searches. Try again shortly.",
            503: "Spotify is unavailable. Check Wi-Fi and Spotify Connect."}.get(
                code, "Spotify search failed. Try again.")


def soloist_selection(uri, shuffle):
    """Soloist resets shuffle on play and does not accept collection URIs."""
    if uri.startswith("spotify:track:") or (not shuffle and uri != "spotify:collection:tracks"):
        return uri
    enc = urllib.parse.quote(uri, safe="")
    # A cold library returns an empty page while it prepares the URI list.
    # No need to wait for the much slower artwork and metadata sweep.
    deadline = time.monotonic() + 3
    while (remaining := deadline - time.monotonic()) > 0:
        code, data = spotify_api(f"/context/tracks?uri={enc}", timeout=remaining)
        if code != 200 or not isinstance(data, dict):
            break
        tracks = [t["uri"] for t in data.get("tracks") or [] if isinstance(t, dict)
                  and re.fullmatch(r"spotify:track:[A-Za-z0-9]{1,64}", t.get("uri") or "")]
        if tracks:
            return secrets.choice(tracks) if shuffle else tracks[0]
        if data.get("ready"):
            break
        time.sleep(.25)
    # A playlist can still play in order if the library service is down.
    return uri


def confirm_playback(uri, skip, deadline):
    """A play acknowledgement only means the request was dispatched."""
    expected = skip or (uri if uri.startswith("spotify:track:") else None)
    previous = None
    while time.monotonic() < deadline:
        if alarm_runtime["state"] == "ringing":
            raise ValueError("An alarm is ringing")
        code, state = spotify_api("/status", timeout=.8)
        if code == 204:
            break
        if code == 200 and isinstance(state, dict):
            track = state.get("track") or {}
            current, position = track.get("uri"), track.get("position")
            context = spotify_uri(state.get("context_uri"))
            matches = current == expected if expected else context == uri
            if (matches and current and not state.get("paused") and not state.get("stopped")
                    and not state.get("buffering") and isinstance(position, int)):
                if previous and previous[0] == current and position > previous[1]:
                    return {"ok": True}
                previous = current, position
            else:
                previous = None
        time.sleep(.25)
    # Files refused by Spotify can leave go-librespot skipping through a
    # station forever. Only stop our own queue, never a Connect transfer.
    if alarm_runtime["state"] != "ringing" and not soloist.ENABLED.exists():
        code, state = spotify_api("/status", timeout=.7)
        if (code == 200 and isinstance(state, dict) and state.get("play_origin") == "go-librespot"
                and spotify_uri(state.get("context_uri")) in (uri, uri.replace("spotify:track:", "spotify:station:track:"))
                and not state.get("paused") and not state.get("stopped")):
            spotify_api("/player/stop", "POST", timeout=.7)
    return {"ok": False, "error": "Spotify playback did not start"}


def spotify_alarm(a, stop):
    uri = spotify_uri(a["spotify_uri"])
    official = soloist.ENABLED.exists()
    if official:
        uri = soloist_selection(uri, a.get("daily_new_song", False))
    with player_lock:
        if stop.is_set():
            return
        song = uri.startswith("spotify:track:")
        if not official:
            spotify_api("/player/repeat_track", "POST", {"repeat_track": song}, timeout=1)
        if stop.is_set():
            return
        # go-librespot selects a random first song only if shuffle precedes play.
        if not song and not official:
            code, _ = spotify_api("/player/shuffle_context", "POST",
                                  {"shuffle_context": a["daily_new_song"]}, timeout=2)
            if code != 200 or stop.is_set():
                return
        alarm_runtime["started_spotify"] = True
        code, _ = spotify_api("/player/play", "POST", {"uri": uri}, timeout=PLAY_TIMEOUT)
    # A cold connection can buffer before the first audible sample.
    deadline = time.monotonic() + 14
    previous = None
    repeat_pending = official and song
    while code == 200 and not stop.wait(1):
        status, state = spotify_api("/status", timeout=2)
        if status == 200 and isinstance(state, dict) and not state.get("stopped") and not state.get("paused") and not state.get("buffering"):
            track = state.get("track") or {}
            current = track.get("uri"), track.get("position")
            context = spotify_uri(state.get("context_uri"))
            matching = uri == track.get("uri") if song else context in (None, uri)
            if matching and current[0] and previous != current:
                if repeat_pending:
                    with player_lock:
                        if stop.is_set():
                            return
                        result, _ = spotify_api("/player/repeat_track", "POST", {"repeat_track": True}, timeout=1)
                        repeat_pending = result != 200
                previous = current
                deadline = time.monotonic() + 6
        if time.monotonic() >= deadline:
            break


def prepare_local_audio(stop):
    # A local alarm may interrupt an existing session, or a late Spotify start.
    # Keep ownership if we had to take over a player that refused to pause.
    # A frozen status must not prevent the fallback from ever sounding.
    last_sample = None
    last_progress = time.monotonic()
    while not stop.is_set():
        with player_lock:
            if stop.is_set():
                return False
            if ensure_quiet():
                return True
            alarm_runtime["started_spotify"] = True
            code, state = spotify_api("/status", timeout=1)
            if (code != 200 or not isinstance(state, dict) or state.get("paused")
                    or state.get("stopped") or state.get("buffering")):
                return True
            track = state.get("track") or {}
            sample = (track.get("uri"), track.get("position"))
            if sample != last_sample:
                last_progress = time.monotonic()
                last_sample = sample
            if time.monotonic() - last_progress >= 6:
                return True
        stop.wait(.5)
    return False


def watch_fallback(stop):
    while not stop.wait(1):
        with player_lock:
            if stop.is_set():
                return
            code, status = spotify_api("/status", timeout=1)
            if code == 200 and isinstance(status, dict) and not status.get("paused") and not status.get("stopped"):
                ensure_quiet()


def ring_worker(a, stop):
    target = a["volume"]
    threading.Thread(target=volume_ramp_worker,
                     args=(min(15, target), target, a["fade_seconds"], stop), daemon=True).start()
    sound = a["sound_file"]
    if a["source_type"] == "spotify":
        sound = a["fallback_sound"]
        try:
            spotify_alarm(a, stop)
        except Exception as exc:
            print("Spotify unavailable:", type(exc).__name__, file=sys.stderr)
    if not prepare_local_audio(stop):
        return
    if alarm_runtime["started_spotify"]:
        threading.Thread(target=watch_fallback, args=(stop,), daemon=True).start()
    while not stop.is_set():
        if not play_local_sound_once(sound, stop):
            sound = "chime.wav"
        stop.wait(.25)


def trigger_alarm(alarm_cfg, is_snooze_rering=False):
    with alarm_lock:
        if not is_snooze_rering and alarm_runtime["state"] != "idle":
            return False
        preview_event.set()
        prev_snoozes = alarm_runtime["snoozes_left"]
        alarm_runtime["saved_volume"] = get_volume()
        mlv = alarm_cfg.get("math", "off")
        if mlv not in VALID_MATH:
            mlv = "off"
        try:
            probs = math_challenge.make_challenge(mlv) if mlv != "off" else []
        except Exception:
            mlv = "off"
            probs = []

        alarm_runtime["state"] = "ringing"
        alarm_runtime["occurrence"] = secrets.token_hex(8)
        set_volume(min(15, alarm_cfg["volume"]))
        alarm_runtime["alarm_id"] = int(alarm_cfg.get("id", 0))
        alarm_runtime["label"] = alarm_cfg.get("label") or f"Alarm {alarm_cfg.get('id', '')}"
        alarm_runtime["snooze_until"] = 0
        alarm_runtime["started_at"] = int(time.time())
        alarm_runtime["started_spotify"] = False
        alarm_runtime["math_level"] = mlv
        alarm_runtime["math_problems"] = probs
        alarm_runtime["math_idx"] = 0
        alarm_runtime["math_misses"] = 0
        alarm_runtime["duck_until"] = 0.0
        alarm_runtime["active_cfg"] = dict(alarm_cfg)
        if is_snooze_rering:
            alarm_runtime["snoozes_left"] = prev_snoozes
        else:
            alarm_runtime["snoozes_left"] = 1 if mlv != "off" else -1

        ev = threading.Event()
        alarm_runtime["stop_event"] = ev
        write_alarm_state()
        t = threading.Thread(target=ring_worker, args=(dict(alarm_cfg), ev), daemon=True)
        alarm_runtime["ringer_thread"] = t
        t.start()
        return True


def silence_locked(expired=False):
    # The event is one-way. Set it only after a successful transition so a
    # rejected snooze leaves the sound, watchdog and volume ramp alive.
    with player_lock:
        if alarm_runtime["started_spotify"]:
            if not ensure_quiet():
                if not expired:
                    return False
                print("Spotify did not confirm stop before alarm timeout", file=sys.stderr)
            alarm_runtime["started_spotify"] = False
            if (alarm_runtime["active_cfg"].get("spotify_uri", "").startswith("spotify:track:")
                    or (soloist.ENABLED.exists() and alarm_runtime["active_cfg"]["source_type"] == "spotify")):
                spotify_api("/player/repeat_track", "POST", {"repeat_track": False}, timeout=.7)
        event = alarm_runtime.get("stop_event")
        if event is not None:
            event.set()
    return True


def finish_alarm_locked(expired=False):
    if not silence_locked(expired):
        return False
    if alarm_runtime["state"] == "ringing":
        set_volume(alarm_runtime.get("saved_volume", 50), from_player=False)
    alarm_runtime["state"] = "idle"
    alarm_runtime["occurrence"] = ""
    alarm_runtime["alarm_id"] = 0
    alarm_runtime["snooze_until"] = 0
    alarm_runtime["math_level"] = "off"
    alarm_runtime["math_problems"] = []
    alarm_runtime["math_idx"] = 0
    alarm_runtime["math_misses"] = 0
    alarm_runtime["snoozes_left"] = -1
    alarm_runtime["duck_until"] = 0.0
    restore_snooze()
    write_alarm_state()
    return True


def snooze_alarm():
    with alarm_lock:
        if alarm_runtime["state"] != "ringing":
            return False, "not ringing"
        if alarm_runtime["snoozes_left"] == 0:
            return False, "no snoozes left"
        if not silence_locked():
            return False, "Spotify is still playing. Try again."
        if alarm_runtime["snoozes_left"] > 0:
            alarm_runtime["snoozes_left"] -= 1
        set_volume(alarm_runtime.get("saved_volume", 50), from_player=False)
        alarm_runtime["state"] = "snoozed"
        alarm_runtime["snooze_until"] = int(time.time()) + SNOOZE_SECONDS
        alarm_runtime["math_idx"] = 0
        alarm_runtime["math_misses"] = 0
        alarm_runtime["duck_until"] = 0.0
        write_alarm_state()
        return True, "snoozed"


def stop_alarm(allow_math_bypass=False):
    with alarm_lock:
        if alarm_runtime["state"] not in ("ringing", "snoozed"):
            return {"ok": False, "error": "not active"}
        if not allow_math_bypass and alarm_runtime["math_level"] != "off" and alarm_runtime["math_problems"]:
            return {"ok": False, "math": True, "error": "solve math challenge to stop"}
        if not finish_alarm_locked():
            return {"ok": False, "error": "Spotify is still playing. Try again."}
        return {"ok": True}


def submit_math_answer(value):
    with alarm_lock:
        if alarm_runtime["state"] not in ("ringing", "snoozed") or not alarm_runtime["math_problems"]:
            return {"ok": False, "error": "no active math challenge"}
        idx = alarm_runtime["math_idx"]
        total = len(alarm_runtime["math_problems"])
        q_txt, expected = alarm_runtime["math_problems"][idx]
        alarm_runtime["duck_until"] = time.monotonic() + DUCK_TIMEOUT_S
        if int(value) == int(expected):
            alarm_runtime["math_idx"] = idx + 1
            alarm_runtime["math_misses"] = 0
            if alarm_runtime["math_idx"] >= total:
                if not finish_alarm_locked():
                    alarm_runtime["math_idx"] = idx
                    return {"ok": False, "error": "Spotify is still playing. Try again."}
                return {"ok": True, "correct": True, "done": True, "idx": total, "total": total, "q": ""}
            write_alarm_state()
            nxt_q = alarm_runtime["math_problems"][alarm_runtime["math_idx"]][0]
            return {
                "ok": True, "correct": True, "done": False,
                "idx": alarm_runtime["math_idx"], "total": total, "q": nxt_q,
            }
        else:
            alarm_runtime["math_misses"] += 1
            rotated = False
            if alarm_runtime["math_misses"] >= 3:
                # Fresh problem of same difficulty after 3 misses
                alarm_runtime["math_misses"] = 0
                new_p = math_challenge.make_problem(alarm_runtime["math_level"])
                while any(new_p[1] == p[1] for p in alarm_runtime["math_problems"]):
                    new_p = math_challenge.make_problem(alarm_runtime["math_level"])
                alarm_runtime["math_problems"][idx] = new_p
                q_txt = new_p[0]
                rotated = True
                write_alarm_state()
            return {
                "ok": True, "correct": False, "done": False, "rotated": rotated,
                "idx": idx, "total": total, "q": q_txt,
            }


pending = []
fired = set()
sleeping = []


def park_snooze():
    # Only one sound plays at a time, but each alarm keeps its own snooze deadline.
    sleeping.append(dict(alarm_runtime))
    alarm_runtime["state"] = "idle"


def restore_snooze():
    if sleeping and alarm_runtime["state"] == "idle":
        sleeping.sort(key=lambda item: item["snooze_until"], reverse=True)
        alarm_runtime.update(sleeping.pop())
        write_alarm_state()


def scheduler_tick(now):
    now_ts = int(now.timestamp())
    with config_lock:
        for a in config["alarms"]:
            key = (now.date(), a["id"], a["hour"], a["minute"])
            if (a["enabled"] and key not in fired and (a["hour"], a["minute"]) == (now.hour, now.minute)
                    and alarm_matches_weekday(a["days"], now.isoweekday())):
                fired.add(key)
                pending.append((key, a["days"]))
        fired.difference_update({k for k in fired if k[0] < now.date()})
        write_next_alarm_locked()

    with alarm_lock:
        if alarm_runtime["state"] == "ringing" and now_ts - alarm_runtime["started_at"] >= RING_MAX_SECONDS:
            finish_alarm_locked(expired=True)
        if alarm_runtime["state"] == "snoozed" and any(
                a["snooze_until"] < alarm_runtime["snooze_until"] for a in sleeping):
            park_snooze()
        restore_snooze()
        if alarm_runtime["state"] == "snoozed" and now_ts >= alarm_runtime["snooze_until"]:
            trigger_alarm(alarm_runtime["active_cfg"], True)

        while pending and alarm_runtime["state"] != "ringing":
            (_, aid, hour, minute), days = pending.pop(0)
            with config_lock:
                due = next((a for a in config["alarms"] if a["id"] == aid and a["enabled"]
                            and (a["hour"], a["minute"], a["days"]) == (hour, minute, days)), None)
                if due is None:
                    continue
                if alarm_runtime["state"] == "snoozed":
                    park_snooze()
                trigger_alarm(dict(due))
                if due["days"] == "Once":
                    updated = [dict(a, enabled=False) if a is due else a for a in config["alarms"]]
                    save_config_locked(dict(config, alarms=updated))

    try:
        with open(SUN_FILE) as f:
            rise = int(f.read().split("|")[0])
        with config_lock:
            if config.get("night_mode_manual") and config.get("night_since", 0) < rise <= now_ts:
                save_config_locked(dict(config, night_mode_manual=False))
    except (OSError, ValueError):
        pass


def limit_logs(directory="/var/log/smartclock"):
    # Both services have open append descriptors. Truncate the same inode.
    for name in ("clockd.log", "librespot.log", "soloist.log"):
        path = Path(directory) / name
        try:
            if path.stat().st_size > 512 * 1024:
                with path.open("rb") as source:
                    source.seek(-128 * 1024, os.SEEK_END)
                    atomic_write(str(path) + ".prev", source.read(), binary=True)
                os.truncate(path, 0)
        except OSError:
            continue


def alarm_scheduler_loop():
    write_alarm_state()
    while True:
        try:
            now = datetime.now()
            # This board boots in 2009 until NTP sets the wall clock.
            if now.year >= 2025:
                scheduler_tick(now)
        except Exception as exc:
            print("Scheduler error:", type(exc).__name__, file=sys.stderr)
        time.sleep(1)


# ---------------- Web UI & REST API ----------------

def valid_name(name):
    return (isinstance(name, str) and re.fullmatch(r"[A-Za-z0-9_ -][A-Za-z0-9._ -]{0,94}", name)
            and os.path.splitext(name)[1].lower() in VALID_EXTS)


def validate_alarm(fields, old=None):
    a = dict(old if old else DEFAULT_CONFIG["alarms"][0])
    if old is None:
        a["label"] = "Alarm"
    for k, v in fields.items():
        if k not in DEFAULT_CONFIG["alarms"][0] or type(v) is not type(DEFAULT_CONFIG["alarms"][0][k]):
            raise ValueError("Invalid alarm field")
        if isinstance(v, str) and (len(v.encode()) > 240 or any(ord(ch) < 32 for ch in v)):
            raise ValueError("Invalid text")
        a[k] = v
    for key, low, high in (("hour", 0, 23), ("minute", 0, 59), ("volume", 10, 100), ("fade_seconds", 0, 180)):
        if not low <= a[key] <= high:
            raise ValueError("Invalid " + key)
    if a["math"] not in VALID_MATH or a["source_type"] not in ("spotify", "sound"):
        raise ValueError("Invalid challenge or source")
    if a["days"] not in ("Every day", "Weekdays", "Weekends", "Once"):
        days = a["days"].split(",")
        if len(days) > 7 or not set(days) <= {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"}:
            raise ValueError("Invalid repeat days")
    if not valid_name(a["sound_file"]) or not valid_name(a["fallback_sound"]):
        raise ValueError("Select an alarm sound")
    a["spotify_uri"] = spotify_uri(a["spotify_uri"])
    if a["spotify_uri"].startswith("spotify:track:"):
        a["daily_new_song"] = False
    if a["source_type"] == "spotify" and not re.fullmatch(r"spotify:((track|playlist):[A-Za-z0-9]{1,64}|collection:tracks)", a["spotify_uri"]):
        raise ValueError("Choose a Spotify song or playlist")
    return a


MAX_AUDIO_SIZE = 50 * 1024 * 1024


class UploadBody:
    """Track unread bytes so refused uploads still get a usable HTTP response."""

    def __init__(self, stream, length):
        self.stream = stream
        self.remaining = length

    def read(self, count, *, line=False):
        read = self.stream.readline if line else self.stream.read
        block = read(min(count, self.remaining))
        self.remaining -= len(block)
        return block

    def discard(self):
        # Closing a TCP connection with unread data can hide the error behind a reset.
        while self.remaining and self.read(65536):
            pass


def save_upload(name, stream, size, suffix):
    if not valid_name(name) or size <= len(suffix):
        raise ValueError("Use a short audio filename, e.g. Morning.mp3")
    if os.path.exists(os.path.join(BUILTINS, name)):
        raise ValueError("Choose a name different from the built-in sounds")
    if len(list_sounds()) >= 64:
        raise ValueError("Sound library full")
    space = os.statvfs(SOUNDS_DIR)
    if space.f_bavail * space.f_frsize < size + 32 * 1024 * 1024:
        raise ValueError("Insufficient space")
    dest = os.path.join(SOUNDS_DIR, name)
    if os.path.exists(dest):
        raise ValueError("A file with this name already exists")
    with tempfile.NamedTemporaryFile(dir=SOUNDS_DIR, delete=False) as f:
        temp = f.name
        try:
            # Keep the closing delimiter in memory. The audio itself goes straight to disk.
            remaining = size
            while remaining > len(suffix) + 2:
                block = stream.read(min(65536, remaining - len(suffix) - 2))
                if not block:
                    raise ValueError("Incomplete audio upload")
                f.write(block)
                remaining -= len(block)
            end = stream.read(remaining)
            if len(end) != remaining or not end.endswith((suffix, suffix + b"\r\n")):
                raise ValueError("Invalid upload boundary")
            if end.endswith(suffix):
                f.write(end[:-len(suffix)])
            if f.tell() >= MAX_AUDIO_SIZE:
                raise ValueError("Choose an audio file smaller than 50 MB")
            f.flush()
            os.fsync(f.fileno())
            f.close()
            cmd = audio_command(temp, os.path.splitext(name)[1].lower())
            with subprocess.Popen(cmd + ["-t", "0.2", "-f", "s16le", "-"], stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL) as check:
                try:
                    pcm = check.communicate(timeout=8)[0]
                except subprocess.TimeoutExpired:
                    check.kill()
                    raise ValueError("Audio decoding timed out")
            if check.returncode or not pcm:
                raise ValueError("This audio cannot be decoded")
            publish_file(temp, dest, True)
        finally:
            if os.path.exists(temp):
                os.unlink(temp)


class LocalServer(socketserver.ThreadingMixIn, socketserver.UnixStreamServer):
    daemon_threads = True
    local = True


class ReusableTCPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    allow_reuse_address = True
    daemon_threads = True
    local = False


class PhoneServer(ReusableTCPServer):
    # Perform TLS negotiation inside a bounded worker, never on the accept loop.
    def __init__(self, address, context):
        self.slots = threading.BoundedSemaphore(12)
        self.context = context
        super().__init__(address, ClockHandler)

    def process_request(self, request, address):
        if not self.slots.acquire(False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, address)
        except Exception:
            self.slots.release()
            raise

    def process_request_thread(self, request, address):
        try:
            request.settimeout(10)
            with self.context.wrap_socket(request, server_side=True) as secure:
                self.finish_request(secure, address)
        except OSError:
            pass
        finally:
            request.close()
            self.slots.release()


class ClockHandler(http.server.BaseHTTPRequestHandler):
    @property
    def local(self):
        return self.server.local

    def log_message(self, fmt, *args):
        pass

    def send_json(self, obj, status=200):
        raw = json.dumps(obj).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def send_text(self, txt, status=200):
        raw = txt.encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("X-Content-Type-Options", "nosniff")
        super().end_headers()

    def read_json(self):
        length = int(self.headers.get("Content-Length", "0"))
        if not 0 < length <= 8192 or self.headers.get_content_type() != "application/json":
            raise ValueError("Expected a JSON request")
        body = json.loads(self.rfile.read(length))
        if not isinstance(body, dict):
            raise ValueError("Invalid request")
        return body

    def paired(self):
        if self.local:
            return True
        cookies = SimpleCookie(self.headers.get("Cookie", ""))
        token = cookies.get("__Host-clock")
        if token:
            self.session_id = hashlib.sha256(token.value.encode()).hexdigest()
            with config_lock:
                row = sessions.get(self.session_id)
                if row and valid_session(row):
                    return True
        self.send_json({"error": "Pair your phone in Settings"}, 401)
        return False

    def pair_phone(self):
        body = self.read_json()
        name = str(body.get("name") or "Phone").strip()
        if not re.fullmatch("[a-zA-Z0-9 _-]{1,20}", name):
            raise ValueError("Choose a short device name using letters or numbers")
        with config_lock:
            now = time.monotonic()
            pair_attempts[:] = [t for t in pair_attempts if now - t < 60]
            if len(pair_attempts) >= 6:
                self.send_json({"error": "Try again in one minute"}, 429)
                return
            pair_attempts.append(now)
            if now >= PAIR_UNTIL or not secrets.compare_digest(str(body.get("code", "")).encode(), PAIR_CODE.encode()):
                self.send_json({"error": "Check the code on your clock"}, 403)
                return
            updated = {k: r for k, r in sessions.items() if valid_session(r)}
            if len(updated) >= 12:
                raise ValueError("Remove a paired phone on the clock first")
            token = secrets.token_urlsafe(32)
            device = secrets.token_hex(6)
            updated[hashlib.sha256(token.encode()).hexdigest()] = {
                "id": device, "name": name, "expires": int(time.time()) + SESSION_TTL}
            save_sessions(updated)
            rotate_code()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", "11")
        self.send_header("Set-Cookie", f"__Host-clock={token}; Secure; HttpOnly; SameSite=Strict; Path=/; Max-Age={SESSION_TTL}")
        self.end_headers()
        self.wfile.write(b'{"ok":true}')

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)

        if path in ("/", "/index.html"):
            raw = Path(WEB_UI_FILE).read_bytes() if os.path.exists(WEB_UI_FILE) else b"<h1>SmartClockOS</h1>"
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)
            return

        if not self.paired():
            return
        if path.startswith("/thumb/") and path[7:] in VALID_FACES:
            try:
                thumb = Path("/usr/local/share/clock/thumbs/" + path[7:] + ".png").read_bytes()
            except OSError:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(thumb)))
            self.end_headers()
            self.wfile.write(thumb)
            return
        if path == "/api/state":
            with config_lock:
                cfg_copy = json.loads(json.dumps(config))
            sp_st = spotify_snapshot
            weather_txt = Path(WEATHER_FILE).read_text().splitlines() if os.path.exists(WEATHER_FILE) else []
            with alarm_lock:
                runtime = dict(alarm_runtime)
            probs = runtime["math_problems"]
            idx = runtime["math_idx"]
            self.send_json({
                "config": cfg_copy,
                "sounds": list_sounds(),
                "volume": get_volume(),
                "ip": get_wlan_ip(),
                "time": datetime.now().strftime("%H:%M:%S"),
                "weather": weather_txt,
                "alarm_runtime": {
                    "state": runtime["state"],
                    "alarm_id": runtime["alarm_id"],
                    "occurrence": runtime["occurrence"],
                    "label": runtime["label"],
                    "snooze_until": runtime["snooze_until"],
                    "snoozes_left": runtime["snoozes_left"],
                    "math": runtime["math_level"],
                    "math_idx": idx,
                    "math_total": len(probs),
                    "math_q": probs[idx][0] if (probs and idx < len(probs)) else "",
                },
                "spotify": sp_st,
            })
            return

        if path == "/api/sounds":
            self.send_json({"sounds": list_sounds()})
            return

        if path == "/api/spotify/playlists":
            code, data = spotify_api("/library/playlists?limit=50", timeout=8)
            if code != 200 or not isinstance(data, dict):
                self.send_json({"connected": False, "items": []}, 200)
                return
            st_c, st = library_api("/status", timeout=3)
            me = (st.get("username") or "").lower() if (st_c == 200 and isinstance(st, dict)) else ""
            items = [{"uri": "spotify:collection:tracks", "name": "Liked Songs", "track_count": 0, "can_edit": False}]
            for p in data.get("items") or []:
                owner = (p.get("owner_username") or "").lower()
                can_edit = p.get("can_edit", bool(p.get("collaborative")) or (bool(me) and owner == me))
                items.append({
                    "uri": spotify_uri(p.get("uri", "")),
                    "name": p.get("name", "Untitled"),
                    "track_count": p.get("length", p.get("track_count", 0)),
                    "owner": p.get("owner_username", ""),
                    "can_edit": can_edit,
                })
            self.send_json({"connected": True, "items": items})
            return

        if path == "/api/spotify/tracks":
            uri = (qs.get("uri") or [""])[0]
            if not uri:
                self.send_json({"error": "missing uri"}, 400)
                return
            tracks = fetch_context_tracks(uri)
            self.send_json({"uri": uri, "tracks": tracks[:100]})
            return

        if path == "/api/spotify/search":
            q = (qs.get("q") or [""])[0].strip()
            kind = (qs.get("type") or ["tracks"])[0]
            if not q:
                self.send_json({"items": []})
                return
            enc = urllib.parse.quote(q)
            ep = "/search/playlists" if kind == "playlists" else "/search/tracks"
            code, data = spotify_api(f"{ep}?q={enc}&limit=25", timeout=8)
            if code != 200 or not isinstance(data, dict):
                self.send_json({"ok": False, "error": search_error(code)}, 503)
                return
            items = []
            for it in data.get("items") or []:
                items.append({
                    "uri": it.get("uri", ""),
                    "name": it.get("name", ""),
                    "artist": ", ".join(it.get("artist_names") or []) if "artist_names" in it else it.get("owner_username", ""),
                    "album": it.get("album_name", ""),
                })
            self.send_json({"items": items})
            return

        if path == "/api/spotify/playlist/contains":
            pl = (qs.get("playlist_uri") or [""])[0]
            tr = (qs.get("track_uri") or [""])[0]
            if not pl or not tr:
                self.send_json({"contains": False})
                return
            c, d = spotify_api(f"/library/playlists/contains?playlist_uri={urllib.parse.quote(pl)}&uris={urllib.parse.quote(tr)}", timeout=6)
            contains = False
            if c == 200 and isinstance(d, dict):
                contains = any(t.get("contained") and t.get("uri") == tr for t in d.get("items", []))
            self.send_json({"contains": contains})
            return

        if path == "/api/geocode":
            q = (qs.get("q") or [""])[0].strip()
            if not q:
                self.send_json({"results": []})
                return
            enc = urllib.parse.quote(q)
            try:
                _, data = http_json(f"https://geocoding-api.open-meteo.com/v1/search?name={enc}&count=5&language=en&format=json", timeout=8)
                self.send_json({"results": (data or {}).get("results") or []})
            except Exception as e:
                self.send_json({"results": [], "error": str(e)})
            return

        if path == "/api/cover":
            if os.path.exists(COVER_FILE):
                raw = Path(COVER_FILE).read_bytes()
                self.send_response(200)
                self.send_header("Content-Type", "image/jpeg")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
                return
            self.send_response(404)
            self.end_headers()
            return

        # Plain-text pipe-delimited endpoints for LVGL clockface UI
        if path == "/api/ui/playlists":
            editable_only = (qs.get("editable") or ["0"])[0] == "1"
            code, data = spotify_api("/library/playlists?limit=40", timeout=8)
            if code != 200 or not isinstance(data, dict):
                self.send_text("DISCONNECTED\n")
                return
            st_c, st = library_api("/status", timeout=3)
            me = (st.get("username") or "").lower() if (st_c == 200 and isinstance(st, dict)) else ""
            lines = ["CONNECTED"]
            if not editable_only:
                lines.append("spotify:collection:tracks|Liked Songs|Collection")
            for p in data.get("items") or []:
                owner = (p.get("owner_username") or "").lower()
                can_edit = p.get("can_edit", bool(p.get("collaborative")) or (bool(me) and owner == me))
                if editable_only and not can_edit:
                    continue
                cnt = p.get("length", p.get("track_count", 0))
                sub = f"{cnt} tracks" if cnt else "Playlist"
                lines.append(f"{sanitize_pipe(spotify_uri(p.get('uri','')))}|{sanitize_pipe(p.get('name','Untitled'))}|{sub}")
            self.send_text("\n".join(lines) + "\n")
            return

        if path == "/api/ui/tracks":
            uri = (qs.get("uri") or [""])[0]
            tracks = fetch_context_tracks(uri, 60) if uri else []
            lines = [f"{sanitize_pipe(t['uri'])}|{sanitize_pipe(t['name'])}|{sanitize_pipe(t['artist'])}" for t in tracks[:60]]
            self.send_text("\n".join(lines) + ("\n" if lines else ""))
            return

        if path == "/api/ui/search":
            q = (qs.get("q") or [""])[0].strip()
            lines = []
            if q:
                enc = urllib.parse.quote(q)
                code, data = spotify_api(f"/search/tracks?q={enc}&limit=18", timeout=8)
                if code != 200 or not isinstance(data, dict):
                    self.send_text("ERROR " + search_error(code))
                    return
                if code == 200 and isinstance(data, dict):
                    for it in data.get("items") or []:
                        art = ", ".join(it.get("artist_names") or [])
                        lines.append(f"{sanitize_pipe(it.get('uri',''))}|{sanitize_pipe(it.get('name',''))}|{sanitize_pipe(art)}")
                code2, data2 = spotify_api(f"/search/playlists?q={enc}&limit=6", timeout=8)
                if code2 != 200 and not lines:
                    self.send_text("ERROR " + search_error(code2))
                    return
                if code2 == 200 and isinstance(data2, dict):
                    for it in data2.get("items") or []:
                        lines.append(f"{sanitize_pipe(it.get('uri',''))}|{sanitize_pipe(it.get('name',''))}|{sanitize_pipe(it.get('owner_username','Spotify'))}")
            self.send_text("\n".join(lines) + ("\n" if lines else ""))
            return

        self.send_json({"error": "not found"}, 404)

    def do_POST(self):
        try:
            origin = self.headers.get("Origin")
            if origin and origin != "https://" + self.headers.get("Host", ""):
                self.send_json({"error": "Invalid origin"}, 403)
                return
            if self.path == "/api/pair":
                self.pair_phone()
            elif self.paired():
                self.handle_post()
        except (ValueError, TypeError, OverflowError) as e:
            self.send_json({"error": str(e)[:128]}, 400)
        except OSError:
            self.send_json({"error": "Storage or network error"}, 503)

    def handle_post(self):
        global preview_event
        path = urllib.parse.urlparse(self.path).path
        if path == "/api/ui/wifi":
            self.send_json({"error": "Use the clock touchscreen"}, 403)
            return
        if path == "/api/sounds/upload":
            length = int(self.headers.get("Content-Length", "0"))
            # Allow for form headers and the boundary in addition to the file itself.
            if not 0 < length <= MAX_AUDIO_SIZE + 16384:
                raise ValueError("Choose an audio file smaller than 50 MB")
            self.connection.settimeout(20)
            upload = UploadBody(self.rfile, length)
            if not upload_lock.acquire(blocking=False):
                upload.discard()
                self.send_json({"error": "Another upload is running"}, 409)
                return
            try:
                self.upload(upload)
            finally:
                upload_lock.release()
                upload.discard()
            return

        body = self.read_json()
        if path == "/api/phones/revoke" and self.local:
            with config_lock:
                save_sessions({k: r for k, r in sessions.items() if r["id"] != body["id"]})
            self.send_json({"ok": True})
            return
        if path == "/api/logout" and not self.local:
            with config_lock:
                save_sessions({k: r for k, r in sessions.items() if k != self.session_id})
            self.send_json({"ok": True})
            return
        if path == "/api/settings":
            if "location" in body:
                loc = body["location"]
                if (not isinstance(loc, dict) or not isinstance(loc.get("city"), str)
                        or len(loc["city"]) > 80 or set(loc) != {"city", "lat", "lon"}
                        or not -90 <= loc.get("lat") <= 90 or not -180 <= loc.get("lon") <= 180):
                    raise ValueError("Invalid location")
            weather_changed = False
            with config_lock:
                candidate = copy.deepcopy(config)
                if "face" in body and body["face"] in VALID_FACES:
                    candidate["face"] = body["face"]
                if "accent" in body and isinstance(body["accent"], str) and re.fullmatch(r"#[0-9a-fA-F]{6}", body["accent"]):
                    candidate["accent"] = body["accent"].lower()
                if "time_format" in body and int(body["time_format"]) in (12, 24):
                    candidate["time_format"] = int(body["time_format"])
                if "temp_unit" in body and body["temp_unit"] in ("F", "C"):
                    if body["temp_unit"] != candidate.get("temp_unit"):
                        weather_changed = True
                    candidate["temp_unit"] = body["temp_unit"]
                if "icon_style" in body and body["icon_style"] in ("ha", "meteocons"):
                    candidate["icon_style"] = body["icon_style"]
                if "numerals" in body and body["numerals"] in ("arabic", "california"):
                    candidate["numerals"] = body["numerals"]
                for bk in ("weather_bg", "clock_anim", "night_mode_auto", "night_mode_manual"):
                    if bk in body:
                        candidate[bk] = bool(body[bk])
                if body.get("night_mode_manual"):
                    candidate["night_since"] = int(time.time())
                if "location" in body and isinstance(body["location"], dict):
                    candidate["location"] = dict(body["location"], lat=round(loc["lat"], 2), lon=round(loc["lon"], 2))
                    candidate["weather_opt_in"] = True
                    weather_changed = True
                if body.get("weather_off") is True:
                    candidate["location"] = dict(DEFAULT_CONFIG["location"])
                    candidate["weather_opt_in"] = False
                    weather_changed = True
                save_config_locked(candidate)
            if weather_changed:
                weather_refresh.set()
            self.send_json({"ok": True})
            return

        if path == "/api/alarms":
            aid = int(body.get("id", 0))
            with config_lock:
                candidate = copy.deepcopy(config)
                alarms = candidate["alarms"]
                if aid == 0:
                    if len(alarms) >= 6:
                        raise ValueError("This clock supports six alarms")
                    aid = candidate.get("next_id", max((a["id"] for a in alarms), default=0) + 1)
                    body["id"] = aid
                    alarms.append(validate_alarm(body))
                    candidate["next_id"] = aid + 1
                else:
                    index = next((i for i, a in enumerate(alarms) if a["id"] == aid), None)
                    if index is None:
                        raise ValueError("Alarm was removed")
                    alarms[index] = validate_alarm(body, alarms[index])
                save_config_locked(candidate)
            self.send_json({"ok": True, "id": aid, "alarms": config["alarms"]})
            return

        if path == "/api/alarms/delete":
            aid = int(body.get("id", 0))
            with config_lock:
                candidate = copy.deepcopy(config)
                candidate["alarms"] = [a for a in candidate.get("alarms", []) if a["id"] != aid]
                save_config_locked(candidate)
            self.send_json({"ok": True, "alarms": config["alarms"]})
            return

        if path == "/api/alarms/action":
            act = body.get("action", "")
            if act != "ring":
                with alarm_lock:
                    if not body.get("occurrence") or body["occurrence"] != alarm_runtime["occurrence"]:
                        raise ValueError("Alarm changed. Refresh and try again.")
                    if act == "snooze":
                        ok, msg = snooze_alarm()
                        result = {"ok": ok, "message": msg}
                    elif act == "stop":
                        bypass = not self.local and body.get("source") == "web"
                        result = stop_alarm(allow_math_bypass=bypass)
                    elif act == "answer":
                        result = submit_math_answer(int(body.get("value")))
                    elif act == "duck":
                        if alarm_runtime["state"] == "ringing":
                            alarm_runtime["duck_until"] = time.monotonic() + DUCK_TIMEOUT_S
                        result = {"ok": True}
                    else:
                        raise ValueError("Unknown action")
                self.send_json(result)
            else:
                aid = int(body.get("id", 1))
                with config_lock:
                    target = next((dict(a) for a in config["alarms"] if a["id"] == aid), None)
                if not target:
                    raise ValueError("Unknown alarm")
                if not trigger_alarm(target):
                    raise ValueError("An alarm is already active")
                self.send_json({"ok": True})
            return

        if path == "/api/sounds/preview":
            name = body.get("name", "")
            if not valid_name(name):
                raise ValueError("Invalid filename")
            with alarm_lock:
                if alarm_runtime["state"] == "ringing":
                    raise ValueError("An alarm is ringing")
                preview_event.set()
                preview_event = threading.Event()
                timer = threading.Timer(8, preview_event.set)
                timer.daemon = True
                timer.start()
                threading.Thread(target=play_local_sound_once, args=(name, preview_event), daemon=True).start()
            self.send_json({"ok": True})
            return

        if path == "/api/sounds/delete":
            name = os.path.basename(body.get("name", ""))
            full = os.path.join(SOUNDS_DIR, name)
            if valid_name(name) and not os.path.exists(os.path.join(BUILTINS, name)) and os.path.isfile(full):
                with config_lock:
                    candidate = copy.deepcopy(config)
                    for alarm in candidate["alarms"]:
                        for field in ("sound_file", "fallback_sound"):
                            if alarm[field] == name:
                                alarm[field] = "chime.wav"
                    save_config_locked(candidate)
                    os.remove(full)
                    sounds = refresh_sounds_runtime()
                self.send_json({"ok": True, "sounds": sounds})
            else:
                self.send_json({"error": "file not found"}, 404)
            return

        if path in ("/api/volume", "/api/spotify/control", "/api/spotify/play"):
            with player_lock:
                if alarm_runtime["state"] == "ringing":
                    raise ValueError("An alarm is ringing")
                result = self.player_command(path, body)
            self.send_json(result)
            return

        if path == "/api/spotify/playlist/add":
            pl_uri = body.get("playlist_uri", "")
            track_uri = body.get("track_uri", "")
            if not pl_uri or not track_uri:
                self.send_json({"ok": False, "error": "missing playlist_uri or track_uri"}, 400)
                return
            code, res = spotify_api(
                "/library/playlists/add_tracks",
                method="POST",
                payload={"playlist_uri": pl_uri, "uris": [track_uri]},
                timeout=8,
            )
            self.send_json({"ok": code == 200, "result": res})
            return

        if path == "/api/spotify/like":
            track_uri = body.get("track_uri", "")
            liked = bool(body.get("liked", True))
            code, res = spotify_api(
                "/library/liked",
                method="POST",
                payload={"uris": [track_uri], "liked": liked},
                timeout=8,
            )
            self.send_json({"ok": code == 200, "result": res})
            return

        self.send_json({"error": "not found"}, 404)


    def player_command(self, path, body):
        if path == "/api/volume":
            set_volume(int(body.get("volume", 50)), from_player=False)
            spotify_api("/player/volume", method="POST", payload={"volume": get_volume()}, timeout=2)
            return {"ok": True, "volume": get_volume()}

        if path == "/api/spotify/play":
            uri = body.get("uri", "")
            skip = body.get("skip_to_uri")
            shuffle = body.get("shuffle")
            if soloist.ENABLED.exists():
                uri = skip or soloist_selection(uri, shuffle)
                skip = None
            else:
                spotify_api("/player/repeat_track", "POST", {"repeat_track": False}, timeout=1)
                if shuffle is not None and not uri.startswith("spotify:track:"):
                    spotify_api("/player/shuffle_context", method="POST", payload={"shuffle_context": bool(shuffle)}, timeout=2)
            if alarm_runtime["state"] == "ringing":
                raise ValueError("An alarm is ringing")
            payload = {"uri": uri}
            if skip:
                payload["skip_to_uri"] = skip
            deadline = time.monotonic() + PLAY_TIMEOUT + 1
            code, _ = spotify_api("/player/play", method="POST", payload=payload, timeout=PLAY_TIMEOUT)
            if code != 200:
                return {"ok": False, "error": "Spotify player unavailable"}
            return confirm_playback(uri, skip, deadline)

        if path == "/api/spotify/control":
            cmd = body.get("cmd", "")
            ep_map = {
                "play_pause": "/player/playpause",
                "playpause": "/player/playpause",
                "pause": "/player/pause",
                "resume": "/player/resume",
                "next": "/player/next",
                "previous": "/player/prev",
                "prev": "/player/prev",
                "stop": "/player/stop",
            }
            ep = ep_map.get(cmd)
            if not ep:
                raise ValueError("Unknown command")
            code, res = spotify_api(ep, method="POST", timeout=2)
            return {"ok": code == 200, "result": res}

    def upload(self, upload):
        boundary = self.headers.get_boundary()
        if not boundary or len(boundary) > 100:
            raise ValueError("Invalid upload boundary")
        marker = b"--" + boundary.encode("ascii")
        head = bytearray()
        while len(head) < 8192:
            line = upload.read(8192 - len(head), line=True)
            if not line:
                break
            head.extend(line)
            if line == b"\r\n":
                break
        match = re.search(rb'filename="([^"]+)"', head)
        if not head.startswith(marker + b"\r\n") or not head.endswith(b"\r\n\r\n") or not match:
            raise ValueError("Invalid file upload")
        name = re.sub(r"[^A-Za-z0-9._ -]", "_", os.path.basename(match[1].decode())).strip()
        save_upload(name, upload, upload.remaining, b"\r\n" + marker + b"--")
        with config_lock:
            sounds = refresh_sounds_runtime()
        self.send_json({"ok": True, "name": name, "sounds": sounds})


def update_when_idle(action):
    # Never wait for a network download or a new process while holding these
    # locks. Recheck the schedule and the player after staging a release.
    with player_lock:
        pid = soloist_update.player_pid()
        if pid:
            code, state = soloist.api("/status", None, 1)
            if code == 200:
                if not (state.get("stopped") or state.get("paused")):
                    return False
            elif action is not soloist_update.restore:
                return False
        # Alarm dismissal can already hold alarm_lock while waiting for the
        # player. Never wait for that lock in the opposite order.
        if not alarm_lock.acquire(blocking=False):
            return False
        try:
            with config_lock:
                if alarm_runtime["state"] != "idle" or sleeping or pending:
                    return False
                now = datetime.now()
                due = next_alarm_locked(now - timedelta(minutes=1))
                if due and due <= now + timedelta(minutes=15):
                    return False
                if action:
                    action(pid)
                return True
        finally:
            alarm_lock.release()


def tls_context(cert, key):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(cert, key)
    return ctx


def phone_maintenance():
    # Wall time jumps at boot. Never prune persisted sessions before NTP.
    next_update = 0
    while True:
        try:
            if time.monotonic() >= next_update:
                limit_logs()
                with config_lock:
                    publish_phones()
                next_update = time.monotonic() + 60
            with config_lock:
                if time.monotonic() >= PAIR_UNTIL:
                    rotate_code()
        except OSError:
            pass
        time.sleep(1)


def phone_loop():
    # Never let a bad certificate or missing network time stop local alarms.
    while True:
        if time.time() >= 1735689600:
            try:
                ctx = tls_context("/etc/clock/tls/clock.crt", "/etc/clock/tls/clock.key")
                with PhoneServer(("0.0.0.0", 8443), ctx) as server:
                    with config_lock:
                        publish_phones()
                        write_ui_runtime_files_locked()
                    server.serve_forever()
            except OSError:
                print("HTTPS unavailable, check certificate and port", file=sys.stderr)
        time.sleep(30)


def main():
    os.umask(0o077)
    os.makedirs(RUN_DIR, exist_ok=True)
    os.makedirs(SOUNDS_DIR, exist_ok=True)
    load_sessions()
    load_config()
    Path(LOCAL_SOCKET).unlink(missing_ok=True)
    server = LocalServer(LOCAL_SOCKET, ClockHandler)
    threading.Thread(target=phone_maintenance, daemon=True).start()
    threading.Thread(target=phone_loop, daemon=True).start()
    threading.Thread(target=weather_loop, daemon=True).start()
    threading.Thread(target=spotify_sync_loop, daemon=True).start()
    threading.Thread(target=alarm_scheduler_loop, daemon=True).start()
    threading.Thread(target=soloist_update.run, args=(update_when_idle,), daemon=True).start()
    server.serve_forever()


if __name__ == "__main__":
    main()
