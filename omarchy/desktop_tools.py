"""Omarchy desktop controls. Commands are argv-only and changes require confirmation."""

import base64
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
import tomllib
from functools import lru_cache
from pathlib import Path

ROUTES = {
    "appearance.theme": "Themes",
    "appearance.background": "Backgrounds",
    "settings": "Settings",
    "audio": "Audio",
    "bluetooth": "Bluetooth",
    "wifi": "Wi-Fi",
    "monitor": "System monitor",
    "services": "Services",
    "notifications": "Notifications",
    "doctor": "System diagnostics",
    "install": "Install software",
    "remove": "Remove software",
    "updates": "System updates",
}

# These are complete, fixed commands. No submitted text becomes a terminal command.
SOFTWARE = {
    "browser": ("chromium", "chrome", "brave", "edge", "firefox", "zen"),
    "editor": ("emacs", "helix", "zed"),
    "terminal": ("alacritty", "foot", "ghostty", "kitty"),
    "service": ("1password", "dropbox", "microsoft", "nordvpn", "signal", "sunshine", "tailscale"),
    "gaming": ("steam", "epic", "lutris", "heroic", "retroarch"),
}
REMOVE_SOFTWARE = {
    "browser": ("chromium", "chrome", "brave", "edge", "firefox", "zen"),
    "service": ("1password", "dropbox", "microsoft", "nordvpn", "signal", "sunshine", "tailscale"),
    "gaming": ("steam", "epic", "lutris", "heroic", "retroarch"),
}
SOFTWARE_COMMANDS = {
    verb: {
        category + "/" + name: f"omarchy {verb} {category} {name}"
        for category, names in groups.items()
        for name in names
    }
    for verb, groups in (("install", SOFTWARE), ("remove", REMOVE_SOFTWARE))
}
SETTINGS = {
    "nightlight": ("Night light", ("toggle", "nightlight")),
    "screensaver": ("Screensaver", ("toggle", "screensaver")),
    "touchpad": ("Touchpad", ("device", "touchpad", "toggle")),
    "idle": ("Keep awake", ("toggle", "idle", "stay-awake")),
    "allow-idle": ("Allow idle", ("toggle", "idle", "allow-idle")),
    "text-small": ("Text size 11", ("display", "text", "size", "11")),
    "text-default": ("Text size 12", ("display", "text", "size", "12")),
    "text-large": ("Text size 16", ("display", "text", "size", "16")),
}


class ToolError(Exception):
    pass


def run(args, *, stdin=None, timeout=8):
    """Run a known command without a shell or interactive privilege prompts."""
    try:
        result = subprocess.run(
            args, input=stdin, capture_output=True, text=True, timeout=timeout,
            env={**os.environ, "LC_ALL": "C", "NO_COLOR": "1"},
        )
    except FileNotFoundError as exc:
        raise ToolError(f"{args[0]} is not installed.") from exc
    except subprocess.TimeoutExpired as exc:
        raise ToolError(f"{args[0]} did not respond in time.") from exc
    except OSError as exc:
        raise ToolError(f"Could not run {args[0]}: {exc}") from exc
    if result.returncode:
        message = (result.stderr or result.stdout or "Command failed.").strip()
        raise ToolError(message[:1200])
    return result.stdout


def json_run(args, **kwargs):
    try:
        return json.loads(run(args, **kwargs))
    except json.JSONDecodeError as exc:
        raise ToolError(f"{args[0]} returned invalid data.") from exc


def om(*args, **kwargs):
    return run(["omarchy", *args], **kwargs)


def action(label, op, *, data=None, route=None, confirm=None):
    item = {"label": label, "op": op}
    if data is not None:
        item["data"] = data
    if route is not None:
        item["route"] = route
    if confirm:
        item["confirm"] = confirm
    return item


def view(route, **values):
    return {"title": ROUTES.get(route, "Desktop controls"), **values}


def require(value, pattern, label):
    if not isinstance(value, str) or not re.fullmatch(pattern, value):
        raise ToolError(f"Invalid {label}.")
    return value


def roots():
    home = Path.home()
    config = Path(os.environ.get("XDG_CONFIG_HOME") or home / ".config")
    state = Path(os.environ.get("XDG_STATE_HOME") or home / ".local/state")
    package = Path(os.environ.get("OMARCHY_PATH") or "/usr/share/omarchy")
    return config / "omarchy", state / "omarchy/current", package / "themes"


def theme_names():
    return [
        name for name in om("theme", "list", "--folders").splitlines()
        if re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,100}", name)
    ]


def theme_colors(name):
    config, current, stock = roots()
    values = {}
    for folder in (stock / name, config / "themes" / name):
        try:
            with (folder / "colors.toml").open("rb") as file:
                values.update(tomllib.load(file))
        except (OSError, ValueError):
            pass
    return values


def palette(colors):
    keys = ("background", "foreground", "accent", "red", "yellow", "green", "blue", "magenta")
    swatches = []
    for index, key in enumerate(keys):
        color = colors.get(key, "")
        if isinstance(color, str) and re.fullmatch(r"#[0-9a-fA-F]{6}", color):
            swatches.append(f'<rect x="{index * 32}" y="0" width="32" height="48" fill="{color}"/>')
    if not swatches:
        return ""
    svg = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 48">' + "".join(swatches) + "</svg>"
    return "data:image/svg+xml;base64," + base64.b64encode(svg.encode()).decode()


def themes():
    names = theme_names()
    current = roots()[1] / "theme.name"
    selected = current.read_text().strip() if current.is_file() else ""
    rows = []
    for name in names:
        rows.append({
            "title": name.replace("-", " ").title(), "image": palette(theme_colors(name)),
            "badge": "Current" if name == selected else "",
            "action": action("Apply", "apply", data={"name": name}, confirm="Apply this theme?"),
        })
    return view("appearance.theme", grid=True, rows=rows, note="Choose a theme to preview its colors and apply it." if rows else "No themes are available.")


MEDIA = {".jpg", ".jpeg", ".png", ".webp", ".gif", ".bmp", ".mp4", ".m4v", ".mov", ".webm", ".mkv", ".avi"}
VIDEO = {".mp4", ".m4v", ".mov", ".webm", ".mkv", ".avi"}


def backgrounds():
    config, current, _ = roots()
    try:
        name = (current / "theme.name").read_text().strip()
    except OSError:
        return {}
    require(name, r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,100}", "theme name")
    folders = (config / "backgrounds" / name, current / "theme/backgrounds")
    found = {}
    for folder in folders:
        try:
            candidates = sorted(folder.iterdir())
        except OSError:
            continue
        for path in candidates:
            if path.suffix.lower() not in MEDIA or not path.is_file():
                continue
            resolved = path.resolve()
            if not resolved.is_relative_to(folder.resolve()):
                continue
            key = hashlib.sha256(str(resolved).encode()).hexdigest()
            found[key] = (path.name, resolved)
    return found


@lru_cache(maxsize=128)
def thumbnail(path_string, modified, size):
    path = Path(path_string)
    if size > 256 * 1024 * 1024:
        return ""
    try:
        if path.suffix.lower() == ".webp" and shutil.which("ffmpeg"):
            # ImageMagick's full-resolution pixel cache can exceed its limits on 4K WebP.
            with path.open("rb") as source:
                result = subprocess.run(
                    ["ffmpeg", "-v", "error", "-protocol_whitelist", "pipe", "-threads", "1",
                     "-f", "webp_pipe", "-i", "pipe:0", "-frames:v", "1", "-filter_threads", "1",
                     "-vf", "scale=384:216:force_original_aspect_ratio=decrease",
                     "-f", "image2pipe", "-vcodec", "mjpeg", "pipe:1"],
                    stdin=source, capture_output=True, timeout=5,
                )
        elif path.suffix.lower() in VIDEO:
            if not shutil.which("ffmpeg"):
                return ""
            args = ["ffmpeg", "-v", "error", "-protocol_whitelist", "file,pipe", "-i", str(path),
                    "-frames:v", "1", "-vf", "scale=384:216:force_original_aspect_ratio=decrease",
                    "-f", "image2pipe", "-vcodec", "mjpeg", "pipe:1"]
            result = subprocess.run(args, capture_output=True, timeout=5)
        else:
            executable = shutil.which("magick") or shutil.which("convert")
            if not executable:
                return ""
            with path.open("rb") as source:
                result = subprocess.run(
                    [executable, "-limit", "memory", "64MiB", "-limit", "disk", "128MiB",
                     "-[0]", "-thumbnail", "384x216", "-strip", "jpeg:-"],
                    stdin=source, capture_output=True, timeout=5,
                )
        if result.returncode == 0 and result.stdout.startswith(b"\xff\xd8") and len(result.stdout) < 200000:
            return "data:image/jpeg;base64," + base64.b64encode(result.stdout).decode()
    except (OSError, subprocess.TimeoutExpired):
        pass
    return ""


def background_preview(key):
    item = backgrounds().get(key)
    if not item:
        return ""
    path = item[1]
    try:
        stat = path.stat()
    except OSError:
        return ""
    root = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache")
    folder = root / "pulse" / "backgrounds"
    cache = folder / key
    stamp = f"v1:{stat.st_mtime_ns}:{stat.st_size}\n".encode()
    try:
        with cache.open("rb") as f:
            if f.readline(100) == stamp:
                data = f.read(270000)
                if data.startswith(b"data:image/jpeg;base64,"):
                    return data.decode("ascii")
    except (OSError, UnicodeError):
        pass
    image = thumbnail(str(path), stat.st_mtime_ns, stat.st_size)
    if image:
        try:
            folder.mkdir(mode=0o700, parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=folder, delete_on_close=False) as f:
                f.write(stamp + image.encode("ascii"))
                f.close()
                os.replace(f.name, cache)
        except OSError:
            pass  # Previews still work with a read-only cache.
    return image


def background_view():
    items = backgrounds()
    current = roots()[1] / "background"
    selected = current.resolve() if current.exists() else None
    rows = []
    for key, (name, path) in list(items.items())[:80]:
        title = re.sub(r"^\d+[-_ ]+", "", Path(name).stem)
        title = re.sub(r"[-_]+", " ", title).strip() or name
        rows.append({
            "title": title.title() if title.islower() else title,
            "filename": name, "preview": key, "badge": "Current" if path == selected else "",
            "action": action("Set background", "apply", data={"id": key}, confirm="Set this background?"),
        })
    return view("appearance.background", grid=True, rows=rows,
                note="" if rows else "No backgrounds found for the current theme.")


def settings_view():
    rows = [
        {"title": title, "action": action("Open", "open", route=route)}
        for route, title in ROUTES.items() if route != "settings"
    ]
    rows.extend({
        "title": title, "action": action("Apply", "set", data={"setting": key}, confirm=f"Apply {title}?"),
    } for key, (title, _) in SETTINGS.items())
    return view("settings", rows=rows)


def audio_devices():
    sinks = json_run(["pactl", "-f", "json", "list", "sinks"])
    sources = json_run(["pactl", "-f", "json", "list", "sources"])
    sink = run(["pactl", "get-default-sink"]).strip()
    source = run(["pactl", "get-default-source"]).strip()
    nodes = {}
    try:
        for node in json_run(["pw-dump"]):
            props = node.get("info", {}).get("props", {})
            if isinstance(props, dict) and "node.name" in props:
                nodes[props["node.name"]] = node.get("id")
    except ToolError:
        pass
    return sinks, sources, sink, source, nodes


def audio_view():
    sinks, sources, sink, source, nodes = audio_devices()
    rows = []
    for kind, devices, default in (("output", sinks, sink), ("input", sources, source)):
        for item in devices:
            name = item.get("name", "")
            if kind == "input" and name.endswith(".monitor"):
                continue
            node_id = nodes.get(name)
            row = {"title": item.get("description") or name, "subtitle": kind.title(),
                   "badge": "Default" if name == default else ""}
            if name != default and isinstance(node_id, int):
                row["action"] = action("Make default", "default", data={"kind": kind, "name": name},
                                       confirm="Change the default audio device?")
            rows.append(row)
    actions = [
        action("Mute or unmute output", "mute-output", confirm="Toggle output mute?"),
        action("Mute or unmute microphone", "mute-input", confirm="Toggle microphone mute?"),
        action("Raise volume", "raise", confirm="Raise output volume by 5%?"),
        action("Lower volume", "lower", confirm="Lower output volume by 5%?"),
    ]
    try:
        volume = run(["pactl", "get-sink-volume", sink]).splitlines()[0]
        mute = run(["pactl", "get-sink-mute", sink]).strip()
        note = f"{volume}\n{mute}"
    except (ToolError, IndexError):
        note = "Output volume unavailable."
    return view("audio", rows=rows, actions=actions, note=note)


def wifi_status():
    value = json.loads(om("network", "wifi", "status", "--json"))
    if not isinstance(value, dict):
        raise ToolError("Invalid Wi-Fi status.")
    return value


def wifi_view():
    status = wifi_status()
    enabled = status.get("radio") == "on"
    rows = []
    if enabled:
        networks = json.loads(om("network", "wifi", "list", "--json", timeout=15))
        for item in networks if isinstance(networks, list) else []:
            ssid = item.get("ssid")
            if not isinstance(ssid, str) or not ssid or len(ssid) > 128:
                continue
            security = str(item.get("security") or "open")
            rows.append({
                "title": ssid, "subtitle": f"{security} · {item.get('signal', 0)}%",
                "badge": "Connected" if item.get("connected") else "Saved" if item.get("known") else "",
                "action": action("Disconnect", "disconnect", confirm="Disconnect from Wi-Fi?") if item.get("connected")
                else action("Connect", "select", data={"ssid": ssid}),
            })
    return view("wifi", note="Wi-Fi is on." if enabled else "Wi-Fi is off.", rows=rows,
                actions=[
                    action("Turn off" if enabled else "Turn on", "off" if enabled else "on",
                           confirm="Change Wi-Fi radio state?"),
                    action("Scan for networks", "scan") if enabled else action("Refresh", "open"),
                ])


def wifi_network(ssid):
    if not isinstance(ssid, str) or not ssid or len(ssid) > 128 or any(ord(c) < 32 for c in ssid):
        raise ToolError("Invalid network name.")
    networks = json.loads(om("network", "wifi", "list", "--json", timeout=15))
    network = next((n for n in networks if isinstance(n, dict) and n.get("ssid") == ssid), None)
    if not network:
        raise ToolError("Network is no longer available. Scan again.")
    return network


def bluetooth_devices():
    output = run(["bluetoothctl", "devices"])
    devices = []
    for line in output.splitlines():
        match = re.match(r"Device ((?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}) (.+)", line)
        if not match:
            continue
        address, name = match.groups()
        info = run(["bluetoothctl", "info", address])
        devices.append({"address": address, "name": name, "connected": "Connected: yes" in info,
                        "paired": "Paired: yes" in info})
    return devices


def bluetooth_view():
    show = run(["bluetoothctl", "show"])
    enabled = "Powered: yes" in show
    rows = []
    if enabled:
        for device in bluetooth_devices():
            op = "disconnect" if device["connected"] else "connect" if device["paired"] else "pair"
            rows.append({
                "title": device["name"], "subtitle": device["address"],
                "badge": "Connected" if device["connected"] else "Paired" if device["paired"] else "",
                "action": action(op.title(), op, data={"address": device["address"]}, confirm=f"{op.title()} this device?"),
                "actions": [action("Forget", "forget", data={"address": device["address"]},
                                   confirm="Forget this Bluetooth device?")] if device["paired"] else [],
            })
    return view("bluetooth", rows=rows, note="Bluetooth is on." if enabled else "Bluetooth is off.",
                actions=[action("Turn off" if enabled else "Turn on", "off" if enabled else "on",
                                confirm="Change Bluetooth power?")])


def read_text(path, limit=4096):
    try:
        with Path(path).open() as file:
            return file.read(limit).strip()
    except (OSError, UnicodeError):
        return ""


def monitor_view():
    memory = {}
    for line in read_text("/proc/meminfo").splitlines():
        key, _, value = line.partition(":")
        if value.strip().split() and value.strip().split()[0].isdigit():
            memory[key] = int(value.strip().split()[0]) * 1024
    rows = []
    try:
        load = ", ".join(f"{n:.2f}" for n in os.getloadavg())
    except OSError:
        load = "Unavailable"
    rows.append({"title": "CPU", "subtitle": f"{os.cpu_count() or '?'} logical cores",
                 "detail": f"Load averages (1, 5, 15 min): {load}"})
    total = memory.get("MemTotal", 0)
    available = memory.get("MemAvailable", 0)
    rows.append({"title": "Memory", "subtitle": f"{(total - available) / 2**30:.1f} GiB used",
                 "detail": f"{available / 2**30:.1f} GiB available of {total / 2**30:.1f} GiB"})
    try:
        gpu = run(["lspci", "-nn"]).splitlines()
        for line in gpu:
            if re.search(r"VGA compatible controller|3D controller|Display controller", line, re.I):
                rows.append({"title": "GPU", "subtitle": line.split(": ", 1)[-1]})
    except ToolError:
        rows.append({"title": "GPU", "subtitle": "lspci unavailable"})
    try:
        disks = json_run(["lsblk", "-J", "-b", "-o", "NAME,SIZE,TYPE,MOUNTPOINTS"])
        def add_disk(device):
            if device.get("type") in ("disk", "part", "lvm", "crypt"):
                size = int(device.get("size") or 0) / 2**30
                mounts = ", ".join(m for m in device.get("mountpoints", []) or [] if m)
                rows.append({"title": device.get("name", "Disk"), "subtitle": f"{size:.1f} GiB",
                             "detail": mounts or device.get("type", "")})
            for child in device.get("children", []) or []:
                add_disk(child)
        for device in disks.get("blockdevices", []):
            add_disk(device)
    except (ToolError, ValueError):
        rows.append({"title": "Disk", "subtitle": "Disk information unavailable"})
    battery = False
    for path in sorted(Path("/sys/class/power_supply").glob("*")):
        if read_text(path / "type") == "Battery":
            battery = True
            rows.append({"title": f"Battery {path.name}", "subtitle": read_text(path / "capacity") + "%",
                         "detail": read_text(path / "status")})
    if not battery:
        rows.append({"title": "Battery", "subtitle": "No battery detected"})
    return view("monitor", rows=rows, refresh=10)


UNIT = r"[A-Za-z0-9_.@:\\-]+\.service"


def services():
    value = json_run(["systemctl", "--user", "list-units", "--type=service", "--all",
                      "--output=json", "--no-pager"])
    if not isinstance(value, list):
        raise ToolError("Invalid service list.")
    return {item["unit"]: item for item in value
            if isinstance(item, dict) and isinstance(item.get("unit"), str)
            and re.fullmatch(UNIT, item["unit"])}


def services_view():
    rows = []
    for name, item in services().items():
        state = str(item.get("active", "unknown"))
        rows.append({"title": name, "subtitle": item.get("description", ""),
                     "badge": state,
                     "action": action("View log", "log", data={"unit": name}),
                     "actions": [action("Restart", "restart", data={"unit": name},
                                        confirm=f"Restart {name}? Active work in this service may be interrupted.")]})
    return view("services", rows=rows, note="User services only. Restarting can interrupt active work.")


def notifications_view():
    dnd = run(["omarchy-shell", "notifications", "isDnd"]).strip()
    if dnd not in ("on", "off"):
        raise ToolError("The Omarchy notification service is unavailable.")
    rows = []
    path = Path.home() / ".local/state/omarchy/notifications/history.json"
    try:
        with path.open() as file:
            records = json.load(file)
        if isinstance(records, list):
            for item in reversed(records[-50:]):
                if isinstance(item, dict):
                    rows.append({"title": str(item.get("summary") or "Notification")[:160],
                                 "subtitle": str(item.get("app") or "")[:160],
                                 "detail": str(item.get("body") or "")[:500]})
    except (OSError, ValueError):
        pass
    return view("notifications", note=f"Do not disturb is {dnd}. Recent notification history follows.",
                rows=rows, actions=[action("Turn off do not disturb" if dnd == "on" else "Turn on do not disturb",
                                           "dnd", confirm="Change do not disturb?"),
                                   action("Dismiss visible notifications", "dismiss",
                                          confirm="Dismiss all visible notifications?")])


def software_view(verb):
    groups = SOFTWARE if verb == "install" else REMOVE_SOFTWARE
    rows = []
    for category, names in groups.items():
        if not shutil.which(f"omarchy-{verb}-{category}"):
            continue
        for name in names:
            rows.append({"title": name.replace("-", " ").title(), "subtitle": category.title(),
                         "action": action("Review", "review", data={"key": category + "/" + name})})
    return view(verb, rows=rows, note="Choose an item to review its Omarchy command." if rows else
                f"No curated {verb} commands are available.")


def terminal_view(route, command):
    return view(route, note="This command may ask for your password in the terminal. Review the pre-filled command and press Enter to run it.",
                terminal=command)


def dispatch(route, op="open", data=None):
    """Return a fresh view. Only fixed operations can invoke system tools."""
    data = data if isinstance(data, dict) else {}
    if route not in ROUTES:
        return {"title": "Desktop controls", "error": "Unknown desktop control."}
    try:
        if op == "open":
            if route == "appearance.theme":
                return themes()
            if route == "appearance.background":
                return background_view()
            if route == "settings":
                return settings_view()
            if route == "audio":
                return audio_view()
            if route == "wifi":
                return wifi_view()
            if route == "bluetooth":
                return bluetooth_view()
            if route == "monitor":
                return monitor_view()
            if route == "services":
                return services_view()
            if route == "notifications":
                return notifications_view()
            if route in ("install", "remove"):
                return software_view(route)
            if route == "doctor":
                return view(route, note="Collects system information and recent journal warnings. Review the output before sharing.",
                            actions=[action("Run diagnostics", "diagnose")])
            if route == "updates":
                return view(route, note="Omarchy updates system packages and runs its migrations. A terminal may request authorization.",
                            actions=[action("Review update command", "review", confirm="Prepare the system update command?")])
        if route == "appearance.theme" and op == "apply":
            name = require(data.get("name"), r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,100}", "theme")
            if name not in theme_names():
                raise ToolError("Theme is no longer available.")
            om("theme", "set", name, timeout=90)
            return {**themes(), "note": "Theme applied."}
        if route == "appearance.background" and op == "apply":
            key = require(data.get("id"), r"[0-9a-f]{64}", "background")
            item = backgrounds().get(key)
            if not item:
                raise ToolError("Background is no longer available.")
            om("theme", "bg", "set", str(item[1]), timeout=30)
            return {**background_view(), "note": "Background set."}
        if route == "settings" and op == "set":
            key = data.get("setting")
            if key not in SETTINGS:
                raise ToolError("Unknown setting.")
            om(*SETTINGS[key][1], timeout=30)
            return {**settings_view(), "note": f"{SETTINGS[key][0]} applied."}
        if route == "audio":
            if op == "default":
                kind, name = data.get("kind"), data.get("name")
                if kind not in ("input", "output") or not isinstance(name, str):
                    raise ToolError("Invalid audio device.")
                sinks, sources, _, _, nodes = audio_devices()
                devices = sources if kind == "input" else sinks
                if not any(item.get("name") == name for item in devices) or not isinstance(nodes.get(name), int):
                    raise ToolError("Audio device is no longer available.")
                om("audio", kind, "set", "default", str(nodes[name]), name)
            elif op in ("raise", "lower"):
                om("audio", "output", "volume", op)
            elif op == "mute-output":
                om("audio", "output", "volume", "mute-toggle")
            elif op == "mute-input":
                om("audio", "input", "mute")
            else:
                raise ToolError("Unknown audio action.")
            return audio_view()
        if route == "wifi":
            if op in ("on", "off", "disconnect"):
                om("network", "wifi", op, timeout=35)
                return wifi_view()
            if op == "scan":
                om("network", "wifi", "scan", "--json", timeout=30)
                return wifi_view()
            if op in ("select", "connect"):
                ssid = data.get("ssid")
                network = wifi_network(ssid)
                if op == "select":
                    security = str(network.get("security") or "open")
                    secured = security.upper() not in ("OPEN", "OWE", "")
                    fields = []
                    if secured and not network.get("known"):
                        fields.append({"key": "password", "label": "Password", "type": "password"})
                        if "802.1X" in security.upper() or "ENTERPRISE" in security.upper():
                            fields.append({"key": "identity", "label": "Username", "type": "text"})
                    return view(route, title=f"Connect to {ssid}", subtitle=security, fields=fields,
                                actions=[action("Connect", "connect", data={"ssid": ssid},
                                                confirm=f"Connect to {ssid}?")])
                password = data.get("password", "")
                identity = data.get("identity", "")
                if not isinstance(password, str) or len(password) > 256 or any(c in password for c in "\r\n\0"):
                    raise ToolError("Invalid Wi-Fi password.")
                if not isinstance(identity, str) or len(identity) > 256 or any(c in identity for c in "\r\n\0"):
                    raise ToolError("Invalid Wi-Fi username.")
                args = ["network", "wifi", "connect"]
                if password:
                    args += ["--password-stdin"]
                if identity:
                    args += ["--identity", identity]
                args += ["--", ssid]
                try:
                    om(*args, stdin=password + "\n" if password else None, timeout=75)
                except ToolError as exc:
                    message = str(exc)
                    if password:
                        message = message.replace(password, "[redacted]")
                    raise ToolError(message) from exc
                return {**wifi_view(), "note": "Wi-Fi connection completed."}
        if route == "bluetooth":
            if op in ("on", "off"):
                om("bluetooth", "power", op, timeout=30)
                return bluetooth_view()
            if op in ("pair", "connect", "disconnect", "forget"):
                address = require(data.get("address"), r"(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}", "Bluetooth address")
                if not any(device["address"] == address for device in bluetooth_devices()):
                    raise ToolError("Bluetooth device is no longer available.")
                om("bluetooth", "device", op, address, timeout=60)
                return bluetooth_view()
        if route == "services" and op in ("log", "restart"):
            unit = require(data.get("unit"), UNIT, "service")
            if unit not in services():
                raise ToolError("Service is no longer available.")
            if op == "log":
                output = run(["journalctl", "--user", "-u", unit, "-n", "150", "--no-pager", "-o", "short"])
                return view(route, title=unit, subtitle="Recent user service journal", text=output[-60000:] or "No journal entries.")
            run(["systemctl", "--user", "restart", unit], timeout=45)
            return {**services_view(), "note": f"{unit} restarted."}
        if route == "notifications":
            if op == "dnd":
                run(["omarchy-shell", "notifications", "toggleDnd"])
                return notifications_view()
            if op == "dismiss":
                run(["omarchy-shell", "notifications", "dismissAll"])
                return notifications_view()
        if route == "doctor" and op == "diagnose":
            output = run(["omarchy-debug", "--no-sudo", "--print"], timeout=120)
            return view(route, subtitle="Review for private information before sharing.", text=output[-100000:])
        if route in ("install", "remove") and op == "review":
            command = SOFTWARE_COMMANDS[route].get(data.get("key"))
            if not command:
                raise ToolError("Unknown software selection.")
            return terminal_view(route, command)
        if route == "updates" and op == "review":
            return terminal_view(route, "omarchy update")
        raise ToolError("Unknown action.")
    except (ToolError, OSError, ValueError, TypeError) as exc:
        return view(route, error=str(exc)[:1200], actions=[action("Try again", "open")])
