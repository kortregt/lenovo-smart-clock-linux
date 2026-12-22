"""Adapt Spotify Soloist's local control interface to clockd's player operations."""
import json
from pathlib import Path
import re
import subprocess

ENABLED = Path("/data/soloist/enabled")
COMMAND = "/usr/local/bin/clock-soloist"


def ctl(*args, timeout):
    result = subprocess.run([COMMAND, "ctl", *args], text=True, capture_output=True, timeout=timeout)
    if result.returncode:
        if "not logged in" in result.stderr.lower():
            raise ConnectionError("Choose Smart Clock Audio in Spotify")
        raise RuntimeError("Spotify player unavailable")
    return result.stdout


def status(state):
    item = state.get("item") or {}
    info = item.get("decorations") or {}
    covers = info.get("visual_identity", {}).get("cover", [])
    parent = info.get("parent", {}).get("entity", {})
    active = state.get("is_active", False)
    mode = state["status"] if active else "idle"
    options = state.get("options") or {}

    def name(entity):
        return entity.get("decorations", {}).get("identity", {}).get("name", "")

    return {
        "device_name": "Smart Clock Audio",
        "username": "Smart Clock Audio",
        "stopped": mode == "idle",
        "paused": mode == "paused",
        "buffering": mode == "buffering",
        "shuffle_context": options.get("shuffle", False),
        "repeat_track": options.get("repeat") == "track",
        "context_uri": (state.get("context") or {}).get("uri"),
        "volume": state.get("volume"),
        "track": {
            "uri": item.get("uri", ""),
            "name": name(item),
            "artist_names": [name(c["entity"]) for c in info.get("creators", []) if c.get("entity")],
            "album_name": name(parent),
            "album_cover_url": next((c["url"] for c in covers if c.get("size") == "default"), ""),
            "duration": info.get("playback", {}).get("duration_ms", 0),
            "position": (state.get("position") or {}).get("position_ms", 0),
        } if mode != "idle" else None,
    }


def api(path, payload, timeout):
    def run(*args):
        return ctl(*args, timeout=timeout)

    try:
        if path == "/status":
            return 200, status(json.loads(run("now", "--json")))
        if path == "/player/play":
            uri = payload.get("skip_to_uri") or payload["uri"]
            if not re.fullmatch(r"spotify:((track|playlist):[A-Za-z0-9]{1,64}|collection:tracks)", uri):
                return 400, {"error": "Invalid Spotify item"}
            run("play", uri)
        elif path == "/player/repeat_track":
            run("repeat", "track" if payload["repeat_track"] else "off")
        elif path == "/player/shuffle_context":
            run("shuffle", "on" if payload["shuffle_context"] else "off")
        elif path == "/player/volume":
            run("volume", str(payload["volume"]))
        elif path == "/player/playpause":
            state = status(json.loads(run("now", "--json")))
            run("play" if state["paused"] or state["stopped"] else "pause")
        else:
            run({"/player/pause": "pause", "/player/resume": "play", "/player/next": "next",
                 "/player/prev": "prev", "/player/stop": "deactivate"}[path])
        return 200, None
    except ConnectionError:
        return 204, None
    except (OSError, RuntimeError, subprocess.TimeoutExpired, ValueError, KeyError, TypeError, AttributeError):
        return 503, {"error": "Spotify player unavailable"}
