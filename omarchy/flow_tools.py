"""Reviewable workspace, automation and preference tools for the Pulse panel."""
import configparser
import contextlib
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess as sp
import sys
import tempfile
import time
import uuid

ROUTES = {
    "workspaces": "Workspaces",
    "workflows": "Workflows",
    "focus": "Focus",
    "bindings": "Shortcuts",
    "extensions": "Extensions",
    "sync": "Settings backup",
}
CONFIG = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
STATE = Path(os.environ.get("XDG_STATE_HOME") or Path.home() / ".local/state") / "pulse/flows"
BIN = Path.home() / ".local/bin"
DESKTOP_DIRS = (Path.home() / ".local/share/applications", Path("/usr/local/share/applications"), Path("/usr/share/applications"))
ACTIONS = {
    "browser": ("Browser", "{ omarchy = \"browser\" }"),
    "files": ("File manager", "{ omarchy = \"files\" }"),
    "editor": ("Editor", "{ omarchy = \"editor\" }"),
    "terminal": ("Terminal", '"xdg-terminal-exec"'),
}
MANAGED = "-- Pulse managed shortcuts. Changes are overwritten by Pulse.\n"
INCLUDE = "-- Pulse managed shortcuts\ndofile(%s)\n"


def run(args, *, input=None, timeout=8, **kwargs):
    try:
        result = sp.run(args, input=input, capture_output=True, text=not isinstance(input, bytes), timeout=timeout, **kwargs)
    except FileNotFoundError as exc:
        raise ValueError(f"{args[0]} is unavailable") from exc
    except sp.TimeoutExpired as exc:
        raise ValueError(f"{args[0]} timed out") from exc
    if result.returncode:
        message = result.stderr or result.stdout or "Command failed"
        if isinstance(message, bytes):
            message = message.decode(errors="replace")
        raise ValueError(str(message).strip()[:400])
    return result.stdout


def hypr_json(kind):
    try:
        result = json.loads(run(["hyprctl", "-j", kind]))
        if not isinstance(result, list):
            raise ValueError("Unexpected Hyprland response")
        return result
    except json.JSONDecodeError as exc:
        raise ValueError("Hyprland returned invalid data") from exc


def dispatch_expression(action, arg):
    """Build the current Hyprland Lua dispatcher only from validated operands."""
    addr = r"address:0x[0-9a-fA-F]+"
    ws = r"[1-9][0-9]{0,3}"
    if action == "workspace" and re.fullmatch(ws, arg):
        return f'hl.dsp.focus({{ workspace = "{arg}" }})'
    if action == "movetoworkspacesilent":
        match = re.fullmatch(fr"({ws}|special:pulse-focus),({addr})", arg)
        if match:
            target, window = match.groups()
            return f'hl.dsp.window.move({{ workspace = "{target}", follow = false, window = "{window}" }})'
    if action == "togglefloating" and re.fullmatch(addr, arg):
        return f'hl.dsp.window.float({{ window = "{arg}", action = "toggle" }})'
    if action in ("movewindowpixel", "resizewindowpixel"):
        match = re.fullmatch(fr"exact (-?[0-9]{{1,6}}) (-?[0-9]{{1,6}}),({addr})", arg)
        if match:
            x, y, window = match.groups()
            verb = "move" if action == "movewindowpixel" else "resize"
            return f'hl.dsp.window.{verb}({{ window = "{window}", x = {int(x)}, y = {int(y)} }})'
    raise ValueError("Invalid Hyprland action")


def hypr_dispatch(action, arg):
    expression = dispatch_expression(action, str(arg))
    try:
        result = run(["hyprctl", "dispatch", expression]).strip()
    except ValueError as exc:
        # Older compositors have no Lua dispatcher. Never retry an ambiguous
        # timeout or a failed window operation (especially a floating toggle).
        if not re.search(r"unknown dispatcher|invalid dispatcher|dispatcher .+not found", str(exc), re.I):
            raise
        result = run(["hyprctl", "dispatch", action, str(arg)]).strip()
    if result != "ok":
        raise ValueError(result or "Hyprland did not confirm the action.")
    return result


def atomic(path, content, mode=0o600):
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    fd, name = tempfile.mkstemp(dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as file:
            file.write(content if isinstance(content, bytes) else content.encode())
            file.flush()
            os.fsync(file.fileno())
        os.chmod(name, mode)
        os.replace(name, path)
    finally:
        if os.path.exists(name):
            os.unlink(name)


@contextlib.contextmanager
def locked():
    STATE.mkdir(parents=True, exist_ok=True, mode=0o700)
    with (STATE / "lock").open("a") as file:
        fcntl.flock(file, fcntl.LOCK_EX)
        yield


def load():
    try:
        data = json.loads((STATE / "settings.json").read_text())
        if isinstance(data, dict):
            return data
    except FileNotFoundError:
        pass
    return {}


def save(data):
    atomic(STATE / "settings.json", json.dumps(data, indent=2))


def name(value):
    value = str(value or "").strip()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9 _-]{0,47}", value):
        raise ValueError("Use a name of 1–48 letters, numbers, spaces, underscores or hyphens.")
    return value


def slug(value):
    return re.sub(r"[^a-z0-9]+", "-", name(value).lower()).strip("-")


def options(items):
    return [{"value": str(k), "label": str(v)} for k, v in items]


def field(key, label, value="", kind="text", opts=None, **extra):
    out = dict(key=key, label=label, value=value, type=kind, **extra)
    if opts is not None:
        out["options"] = options(opts)
    return out


def action(label, op, data=None, confirm=None):
    out = dict(label=label, op=op)
    if data:
        out["data"] = data
    if confirm:
        out["confirm"] = confirm
    return out


def row(title, subtitle="", actions=None, **extra):
    out = dict(title=str(title), subtitle=str(subtitle), **extra)
    if actions:
        out["actions"] = actions
    return out


def apps():
    """Discover desktop IDs without executing desktop files or parsing Exec."""
    found = {}
    for directory in DESKTOP_DIRS:
        if not directory.is_dir():
            continue
        for path in sorted(directory.glob("*.desktop")):
            ident = path.name
            if ident in found or not re.fullmatch(r"[A-Za-z0-9_.+-]+\.desktop", ident):
                continue
            try:
                cfg = configparser.ConfigParser(interpolation=None, strict=False)
                cfg.read(path, encoding="utf-8")
                entry = cfg["Desktop Entry"]
                if entry.get("Type") != "Application" or entry.get("Hidden", "").lower() == "true" or entry.get("NoDisplay", "").lower() == "true":
                    continue
                found[ident] = (entry.get("Name", ident)[:100], entry.get("StartupWMClass", "").lower()[:128])
            except (OSError, KeyError, configparser.Error):
                continue
    return found


def app_id(value):
    if value not in apps():
        raise ValueError("Choose an installed application.")
    return value


def launch(ident):
    app_id(ident)
    try:
        sp.Popen(["gtk-launch", ident], stdin=sp.DEVNULL, stdout=sp.DEVNULL, stderr=sp.DEVNULL, start_new_session=True)
    except FileNotFoundError as exc:
        raise ValueError("gtk-launch is unavailable") from exc


def client_app(client, installed):
    klass = str(client.get("class") or "").lower()
    for ident, (_, startup) in installed.items():
        if klass and klass in (startup, ident[:-8].lower()):
            return ident
    return ""


def clients():
    return [c for c in hypr_json("clients") if c.get("mapped", True)]


def address(client):
    addr = str(client.get("address", ""))
    if not re.fullmatch(r"0x[0-9a-fA-F]+", addr):
        raise ValueError("Invalid window address")
    return addr


def workspace_id(client):
    value = (client.get("workspace") or {}).get("id")
    return value if isinstance(value, int) and 0 < value < 10000 else None


def workspace_view(op, data, prefs):
    installed = apps()
    if op == "save":
        label = name(data.get("name"))
        snapshot = []
        for c in clients():
            ws = workspace_id(c)
            ident = client_app(c, installed)
            if not ws or not ident:
                continue
            pos, size = c.get("at"), c.get("size")
            snapshot.append(dict(app=ident, workspace=ws, floating=bool(c.get("floating")),
                                 at=pos if valid_pair(pos) else None, size=size if valid_pair(size) else None))
        if not snapshot:
            raise ValueError("No windows matched installed desktop applications.")
        prefs.setdefault("layouts", {})[label] = snapshot
        save(prefs)
    elif op == "restore":
        snapshot = prefs.get("layouts", {}).get(name(data.get("layout")))
        if not snapshot:
            raise ValueError("Layout not found")
        available = list(clients())
        placed = set()
        pending = []
        for item in snapshot:
            ident, ws = app_id(item["app"]), item["workspace"]
            if not isinstance(ws, int) or not 0 < ws < 10000:
                raise ValueError("Invalid workspace")
            match = next((c for c in available if client_app(c, installed) == ident), None)
            if not match:
                launch(ident)
                pending.append(item)
                continue
            available.remove(match)
            placed.add(address(match))
            place_window(match, item)
        # Applications may take time to create windows. Bound the wait for all of them.
        deadline = time.monotonic() + 4
        while pending and time.monotonic() < deadline:
            time.sleep(0.25)
            available = [c for c in clients() if address(c) not in placed]
            for item in pending[:]:
                match = next((c for c in available if client_app(c, installed) == item["app"]), None)
                if match:
                    available.remove(match)
                    placed.add(address(match))
                    place_window(match, item)
                    pending.remove(item)
        return dict(title="Layout restored", note=(
            f"{len(pending)} launched windows did not appear in time and may use default placement."
            if pending else "Matched windows were moved to their saved workspaces. Floating geometry was restored."
        ))
    elif op == "launch":
        launch(data.get("app"))
    elif op == "switch":
        ws = str(data.get("workspace", ""))
        if not re.fullmatch(r"[1-9][0-9]{0,3}", ws):
            raise ValueError("Invalid workspace")
        hypr_dispatch("workspace", ws)
    elif op != "open":
        raise ValueError("Unknown action")
    rows = []
    try:
        active = (json.loads(run(["hyprctl", "-j", "activeworkspace"])) or {}).get("id")
        for ws in sorted(hypr_json("workspaces"), key=lambda w: w.get("id", 0)):
            wid = ws.get("id", 0)
            if isinstance(wid, int) and 0 < wid < 10000:
                rows.append(row(f"Workspace {wid}", f"{ws.get('windows', 0)} windows",
                                [action("Switch", "switch", {"workspace": wid})], badge="Active" if wid == active else ""))
        note = "Save captures matched applications and workspace placement. Floating window geometry is restored for existing windows."
    except ValueError as exc:
        note = str(exc)
    for label, snapshot in prefs.get("layouts", {}).items():
        rows.append(row(label, f"Saved layout · {len(snapshot)} windows",
                        [action("Restore", "restore", {"layout": label}, "Move existing windows and launch missing applications?")]))
    return dict(title="Workspaces", subtitle="Live Hyprland workspaces and saved layouts", note=note,
                fields=[field("name", "Layout name"), field("app", "Application", opts=[("", "Choose an application")] + [(k, v[0]) for k, v in installed.items()], kind="select")],
                actions=[action("Save current layout", "save", confirm="Save this layout, replacing a layout with the same name?"), action("Launch application", "launch", confirm="Launch the selected application?")], rows=rows)


def valid_pair(pair):
    return isinstance(pair, list) and len(pair) == 2 and all(type(n) is int and -100000 <= n <= 100000 for n in pair)


def place_window(client, item):
    addr = address(client)
    hypr_dispatch("movetoworkspacesilent", f"{item['workspace']},address:{addr}")
    if bool(client.get("floating")) != bool(item.get("floating")):
        hypr_dispatch("togglefloating", f"address:{addr}")
    if item.get("floating") and valid_pair(item.get("at")) and valid_pair(item.get("size")):
        for cmd, pair in (("move", item["at"]), ("resize", item["size"])):
            hypr_dispatch(cmd + "windowpixel", f"exact {pair[0]} {pair[1]},address:{addr}")


STEP_TYPES = [("launch", "Launch application"), ("workspace", "Switch workspace"), ("notify", "Show completion notice")]


def step_from(data):
    kind = data.get("kind")
    if kind == "launch":
        return dict(kind=kind, app=app_id(data.get("stepApp")))
    if kind == "workspace":
        ws = str(data.get("stepWorkspace", ""))
        if not re.fullmatch(r"[1-9][0-9]{0,3}", ws):
            raise ValueError("Workspace must be between 1 and 9999.")
        return dict(kind=kind, workspace=int(ws))
    if kind == "notify":
        return dict(kind=kind)
    raise ValueError("Choose a supported step.")


def step_label(step):
    if step.get("kind") == "launch":
        return "Launch " + str(step.get("app", ""))
    if step.get("kind") == "workspace":
        return "Switch to workspace " + str(step.get("workspace", ""))
    if step.get("kind") == "notify":
        return "Show completion notice"
    raise ValueError("Invalid workflow step")


def validate_steps(steps):
    if not isinstance(steps, list) or not 1 <= len(steps) <= 20:
        raise ValueError("Add between 1 and 20 steps.")
    for step in steps:
        if not isinstance(step, dict):
            raise ValueError("Invalid workflow step")
        kind = step.get("kind")
        if kind == "launch":
            app_id(step.get("app"))
        elif kind == "workspace":
            if type(step.get("workspace")) is not int or not 0 < step["workspace"] < 10000:
                raise ValueError("Invalid workspace")
        elif kind != "notify":
            raise ValueError("Invalid workflow step")


def workflow_view(op, data, prefs):
    draft = prefs.setdefault("draft", [])
    if op == "append":
        if len(draft) >= 20:
            raise ValueError("A workflow can have at most 20 steps.")
        draft.append(step_from(data))
        save(prefs)
    elif op == "remove":
        index = str(data.get("index", ""))
        if not re.fullmatch(r"[0-9]{1,2}", index) or int(index) >= len(draft):
            raise ValueError("Step not found")
        draft.pop(int(index))
        save(prefs)
    elif op == "move":
        index = str(data.get("index", ""))
        if not re.fullmatch(r"[0-9]{1,2}", index) or not 0 < int(index) < len(draft):
            raise ValueError("Step cannot be moved")
        i = int(index)
        draft[i - 1], draft[i] = draft[i], draft[i - 1]
        save(prefs)
    elif op == "save":
        label = name(data.get("name"))
        validate_steps(draft)
        prefs.setdefault("workflows", {})[label] = list(draft)
        save(prefs)
    elif op == "load":
        steps = prefs.get("workflows", {}).get(name(data.get("workflow")))
        if not steps:
            raise ValueError("Workflow not found")
        prefs["draft"] = draft = list(steps)
        save(prefs)
    elif op == "new":
        prefs["draft"] = draft = []
        save(prefs)
    elif op == "review":
        validate_steps(draft)
        digest = hashlib.sha256(json.dumps(draft, sort_keys=True).encode()).hexdigest()
        return dict(title="Review workflow", subtitle="These steps run in order.",
                    rows=[row(f"{i + 1}. {step_label(s)}") for i, s in enumerate(draft)],
                    actions=[action("Run workflow", "run", {"digest": digest}, "Run the reviewed steps now?")])
    elif op == "run":
        validate_steps(draft)
        digest = hashlib.sha256(json.dumps(draft, sort_keys=True).encode()).hexdigest()
        if data.get("digest") != digest:
            raise ValueError("Workflow changed. Review it again.")
        done = []
        for step in draft:
            try:
                if step["kind"] == "launch":
                    launch(step["app"])
                elif step["kind"] == "workspace":
                    hypr_dispatch("workspace", step["workspace"])
                else:
                    run(["notify-send", "Pulse", "Workflow complete"])
                done.append(step_label(step))
            except ValueError as exc:
                return dict(title="Workflow stopped", error=str(exc), text="Completed steps:\n" + "\n".join(done))
        return dict(title="Workflow complete", text="\n".join(done), actions=[action("Edit workflow", "open")])
    elif op != "open":
        raise ValueError("Unknown action")
    installed = apps()
    rows = []
    for i, step in enumerate(draft):
        buttons = [action("Remove", "remove", {"index": i}, "Remove this step?")]
        if i:
            buttons.insert(0, action("Move up", "move", {"index": i}))
        rows.append(row(f"{i + 1}. {step_label(step)}", "Workflow step", buttons))
    for label, steps in prefs.get("workflows", {}).items():
        rows.append(row(label, f"Saved workflow · {len(steps)} steps", [action("Edit", "load", {"workflow": label}, "Replace the current draft with this workflow?")]))
    fields = [field("kind", "Step type", "launch", "select", STEP_TYPES),
              field("stepApp", "Application", "", "select", [("", "Choose an application")] + [(k, v[0]) for k, v in installed.items()]),
              field("stepWorkspace", "Workspace number", "1", "number"), field("name", "Workflow name")]
    actions = [action("Add step", "append"), action("Save draft", "save", confirm="Save this workflow, replacing one with the same name?"), action("New draft", "new", confirm="Clear the current draft?")]
    if draft:
        actions.append(action("Review and run", "review"))
    return dict(title="Workflows", subtitle="Build an ordered sequence of supported actions", fields=fields, actions=actions, rows=rows)


def matches_focus(client, classes):
    return str(client.get("class", "")).lower() in classes


def focus_classes(value):
    items = [v.strip().lower() for v in str(value or "").split(",") if v.strip()]
    if len(items) > 30 or any(not re.fullmatch(r"[a-z0-9_.+-]{1,100}", v) for v in items):
        raise ValueError("Enter comma-separated application classes using letters, numbers, dots, plus signs or hyphens.")
    return sorted(set(items))


def identity(client):
    return [client.get("pid"), str(client.get("class", "")).lower()]


def hide_distractions(focus):
    windows = clients()
    for client in windows:
        ws = workspace_id(client)
        if ws and matches_focus(client, focus["classes"]):
            addr = address(client)
            saved = focus["windows"].get(addr)
            if not saved or saved["identity"] != identity(client):
                hypr_dispatch("movetoworkspacesilent", f"special:pulse-focus,address:{addr}")
                focus["windows"][addr] = dict(workspace=ws, identity=identity(client))
            else:
                hypr_dispatch("movetoworkspacesilent", f"special:pulse-focus,address:{addr}")


def restore_distractions(focus):
    if not focus.get("windows"):
        return
    windows = {address(c): c for c in clients()}
    for addr, saved in list(focus["windows"].items()):
        client = windows.get(addr)
        if client and identity(client) == saved["identity"] and (client.get("workspace") or {}).get("name") == "special:pulse-focus":
            hypr_dispatch("movetoworkspacesilent", f"{saved['workspace']},address:{addr}")
        del focus["windows"][addr]


def focus_tick(prefs, now=None):
    focus = prefs.get("focus", {})
    if focus.get("status") != "running":
        return False
    now = time.time() if now is None else now
    if now >= focus["until"]:
        focus["status"] = "finished"
        focus["remaining"] = 0
        restore_distractions(focus)
        return False
    hide_distractions(focus) if focus["classes"] else None
    return True


def focus_watch(token):
    while True:
        try:
            with locked():
                prefs = load()
                focus = prefs.get("focus", {})
                if focus.get("token") != token or focus.get("status") != "running":
                    return
                try:
                    active = focus_tick(prefs)
                    focus.pop("error", None)
                except ValueError as exc:
                    focus["error"] = str(exc)
                    active = focus.get("status") == "running"
                save(prefs)
                if not active:
                    return
        except (OSError, ValueError):
            return
        time.sleep(2)


def spawn_watch(focus):
    process = sp.Popen([sys.executable, "-I", str(Path(__file__).resolve()), "--focus-watch", focus["token"]],
                       stdin=sp.DEVNULL, stdout=sp.DEVNULL, stderr=sp.DEVNULL, start_new_session=True)
    focus["watchPid"] = process.pid


def focus_view(op, data, prefs):
    focus = prefs.get("focus", {})
    status = focus.get("status", "idle")
    now = time.time()
    if op == "start":
        if status in ("running", "paused"):
            raise ValueError("End the current session first.")
        if focus.get("windows"):
            restore_distractions(focus)
            save(prefs)
        try:
            minutes = int(str(data.get("minutes", "")))
        except ValueError as exc:
            raise ValueError("Enter a duration in minutes.") from exc
        if not 1 <= minutes <= 180:
            raise ValueError("Duration must be between 1 and 180 minutes.")
        classes = focus_classes(data.get("classes"))
        if classes:
            # Confirm Hyprland is reachable before starting a blocking session.
            clients()
        focus = prefs["focus"] = dict(status="running", until=now + minutes * 60, classes=classes,
                                       windows={}, token=uuid.uuid4().hex)
        spawn_watch(focus)
        save(prefs)
        status = "running"
    elif op == "pause":
        if status != "running":
            raise ValueError("No running session.")
        focus["remaining"] = max(0, focus["until"] - now)
        focus["status"] = status = "paused"
        try:
            restore_distractions(focus)
        finally:
            save(prefs)
    elif op == "resume":
        if status != "paused":
            raise ValueError("No paused session.")
        focus["status"] = status = "running"
        focus["until"] = now + focus["remaining"]
        focus["token"] = uuid.uuid4().hex
        spawn_watch(focus)
        save(prefs)
    elif op == "stop":
        focus["status"] = status = "finished"
        focus["remaining"] = 0
        try:
            restore_distractions(focus)
        finally:
            save(prefs)
    elif op == "recover":
        restore_distractions(focus)
        save(prefs)
    elif op == "open":
        if status == "running":
            try:
                active = focus_tick(prefs, now)
            finally:
                save(prefs)
            status = focus["status"]
            if active:
                try:
                    pid = focus.get("watchPid")
                    if type(pid) is not int or pid <= 1:
                        raise ProcessLookupError()
                    os.kill(pid, 0)
                except (ProcessLookupError, PermissionError):
                    focus["token"] = uuid.uuid4().hex
                    spawn_watch(focus)
                    save(prefs)
        elif focus.get("windows"):
            # An earlier restore may have failed while Hyprland was offline.
            restore_distractions(focus)
            save(prefs)
    else:
        raise ValueError("Unknown focus action")
    if status in ("running", "paused"):
        seconds = max(0, int(focus.get("until", now) - now)) if status == "running" else int(focus.get("remaining", 0))
        minutes, seconds = divmod(seconds, 60)
        return dict(title="Focus", subtitle=f"{minutes:02d}:{seconds:02d} remaining",
                    note=focus.get("error") or ("Selected application windows move to a hidden workspace while focus is running." if focus["classes"] else "Timer only."),
                    rows=[row(c, "Blocked during focus") for c in focus["classes"]],
                    actions=[action("Pause" if status == "running" else "Resume", "pause" if status == "running" else "resume"),
                             action("End session", "stop", confirm="End the focus session and restore its windows?")],
                    **({"refresh": 2, "replace": True} if status == "running" else {}))
    return dict(title="Focus", subtitle="Session finished" if status == "finished" else "Start a focus session",
                note="Enter application classes to hide their windows during the session. Pausing restores them.",
                fields=[field("minutes", "Duration in minutes", "25", "number"),
                        field("classes", "Application classes to hide", "", placeholder="e.g. discord, spotify")],
                actions=[action("Start focus", "start", confirm="Start the timer and hide windows of the listed applications?")],
                rows=[row(str(c.get("class", "Unknown")), "Currently open") for c in safe_clients()
                      if c.get("class")], **{"replace": True})


def safe_clients():
    try:
        return clients()
    except ValueError:
        return []


MODS = {"SUPER": 64, "CTRL": 4, "ALT": 8, "SHIFT": 1}
KEYS = {"SPACE": "space", "RETURN": "Return", "TAB": "Tab", "ESCAPE": "Escape", "BACKSPACE": "BackSpace",
        "LEFT": "Left", "RIGHT": "Right", "UP": "Up", "DOWN": "Down"}


def parse_key(value):
    parts = [p.strip().upper() for p in str(value or "").split("+")]
    if len(parts) < 2 or len(parts) > 5 or len(set(parts)) != len(parts) or any(p not in MODS for p in parts[:-1]):
        raise ValueError("Use modifiers and a key, such as SUPER + SHIFT + K.")
    key = parts[-1]
    if not (re.fullmatch(r"[A-Z0-9]|F(?:[1-9]|1[0-2])", key) or key in KEYS):
        raise ValueError("Use a letter, number, F1–F12, or a named navigation key.")
    mods = [m for m in MODS if m in parts[:-1]]
    return " + ".join(mods + [key]), sum(MODS[m] for m in mods), KEYS.get(key, key.lower() if len(key) == 1 else key)


def live_conflicts(key):
    _, mask, sym = parse_key(key)
    return [b for b in hypr_json("binds")
            if b.get("modmask") == mask and str(b.get("key", "")).lower() == sym.lower()]


def shortcut_digest(key, choice, conflicts, shortcuts):
    return hashlib.sha256(json.dumps([key, choice, conflicts, shortcuts], sort_keys=True).encode()).hexdigest()


def lua_quote(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\r", "\\r") + '"'


def apply_shortcuts(shortcuts):
    main = CONFIG / "hypr/bindings.lua"
    managed = CONFIG / "hypr/pulse-bindings.lua"
    if main.is_symlink() or managed.is_symlink() or not main.is_file():
        raise ValueError("A regular Hyprland bindings.lua file is required.")
    old_main = main.read_bytes()
    old_managed = managed.read_bytes() if managed.exists() else None
    if old_managed is not None and not old_managed.startswith(MANAGED.encode()):
        raise ValueError("The managed shortcut file contains unrelated content.")
    include = INCLUDE % lua_quote(str(managed))
    # Keep the include at the end so managed shortcuts take precedence.
    if b"-- Pulse managed shortcuts\n" in old_main and include.encode() not in old_main:
        raise ValueError("The existing Pulse include was edited. Review bindings.lua first.")
    lines = [MANAGED]
    for key, choice in sorted(shortcuts.items()):
        canonical, _, _ = parse_key(key)
        if canonical != key or choice not in ACTIONS:
            raise ValueError("Invalid managed shortcut")
        label, dispatcher = ACTIONS[choice]
        lines.append(f"o.rebind({lua_quote(key)}, {lua_quote(label)}, {dispatcher})\n")
    stamp = str(time.time_ns())
    atomic(STATE / "backups" / (stamp + "-bindings.lua"), old_main)
    if old_managed is not None:
        atomic(STATE / "backups" / (stamp + "-pulse-bindings.lua"), old_managed)
    mode = main.stat().st_mode & 0o777
    try:
        atomic(managed, "".join(lines))
        if include.encode() not in old_main:
            atomic(main, old_main + b"\n" + include.encode(), mode)
        run(["hyprctl", "reload"])
        errors = run(["hyprctl", "configerrors"]).strip()
        if errors and errors.lower() != "no errors":
            raise ValueError("Hyprland configuration error: " + errors[:300])
    except (ValueError, OSError):
        atomic(main, old_main, mode)
        if old_managed is None:
            managed.unlink(missing_ok=True)
        else:
            atomic(managed, old_managed)
        try:
            run(["hyprctl", "reload"])
        except ValueError:
            pass
        raise


def binding_view(op, data, prefs):
    shortcuts = prefs.setdefault("shortcuts", {})
    if op in ("review", "review-remove"):
        key = parse_key(data.get("key"))[0]
        choice = data.get("choice") if op == "review" else ""
        if choice and choice not in ACTIONS:
            raise ValueError("Choose a supported action.")
        if not choice and key not in shortcuts:
            raise ValueError("This shortcut is not managed by Pulse.")
        conflicts = live_conflicts(key)
        previous = [str(c.get("description") or c.get("dispatcher") or c.get("arg") or "Existing shortcut") for c in conflicts]
        digest = shortcut_digest(key, choice, conflicts, shortcuts)
        return dict(title="Review shortcut", subtitle=key,
                    note=("Remove the Pulse override and reload Hyprland." if not choice else "Apply a managed override and reload Hyprland."),
                    rows=[row("Current binding", ", ".join(previous) or "Unbound"),
                          row("Proposed action", ACTIONS[choice][0] if choice else "Remove override")],
                    actions=[action("Apply shortcut", "apply", dict(key=key, choice=choice, digest=digest),
                                    "Update the managed Hyprland shortcuts and reload?")])
    if op == "apply":
        key = parse_key(data.get("key"))[0]
        choice = data.get("choice", "")
        conflicts = live_conflicts(key)
        if data.get("digest") != shortcut_digest(key, choice, conflicts, shortcuts):
            raise ValueError("Shortcuts changed. Review the shortcut again.")
        updated = dict(shortcuts)
        if choice in ACTIONS:
            updated[key] = choice
        elif choice == "" and key in updated:
            del updated[key]
        else:
            raise ValueError("Invalid shortcut action")
        apply_shortcuts(updated)
        prefs["shortcuts"] = updated
        save(prefs)
    elif op != "open":
        raise ValueError("Unknown shortcut action")
    rows = [row(k, ACTIONS[v][0], [action("Review removal", "review-remove", {"key": k})])
            for k, v in shortcuts.items() if v in ACTIONS]
    try:
        live = hypr_json("binds")
        note = f"{len(live)} live bindings available for conflict checks. Only Pulse overrides are editable here."
    except ValueError as exc:
        note = str(exc)
    return dict(title="Shortcuts", subtitle="Review conflicts before applying managed overrides", note=note,
                fields=[field("key", "Key combination", "", placeholder="SUPER + SHIFT + K"),
                        field("choice", "Action", "browser", "select", [(k, v[0]) for k, v in ACTIONS.items()])],
                actions=[action("Review shortcut", "review")], rows=rows)


SCRIPT_HEADER = "#!/bin/sh\n# Pulse managed launcher\n"


def plugin_list():
    try:
        result = json.loads(run(["omarchy", "plugin", "list", "--json"]))
        if not isinstance(result, list):
            raise ValueError("Unexpected plugin list")
        return [p for p in result if isinstance(p, dict) and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,100}", str(p.get("id", "")))]
    except json.JSONDecodeError as exc:
        raise ValueError("Omarchy returned an invalid plugin list") from exc


def launcher_path(label):
    return BIN / ("pulse-launch-" + slug(label))


def managed_launcher(path):
    if path.is_symlink() or not path.is_file():
        return False
    try:
        return path.read_text().startswith(SCRIPT_HEADER)
    except (OSError, UnicodeError):
        return False


def extension_view(op, data, prefs):
    if op == "create":
        path = launcher_path(data.get("name"))
        ident = app_id(data.get("app"))
        if path.exists() or path.is_symlink():
            raise ValueError("A launcher with this name already exists.")
        atomic(path, SCRIPT_HEADER + f"exec gtk-launch '{ident}'\n", 0o700)
    elif op == "remove":
        path = launcher_path(data.get("name"))
        if not managed_launcher(path):
            raise ValueError("This launcher is not managed by Pulse.")
        path.unlink()
    elif op in ("enable", "disable"):
        ident = data.get("plugin")
        plugins = plugin_list()
        if not any(p["id"] == ident for p in plugins):
            raise ValueError("Plugin not found.")
        run(["omarchy", "plugin", op, ident])
    elif op != "open":
        raise ValueError("Unknown extension action")
    rows = []
    if BIN.is_dir():
        for path in sorted(BIN.glob("pulse-launch-*")):
            if managed_launcher(path):
                label = path.name.removeprefix("pulse-launch-").replace("-", " ")
                rows.append(row(path.name, str(path), [action("Remove", "remove", {"name": label}, "Remove this managed launcher?")]))
    try:
        plugins = plugin_list()
        for plugin in sorted(plugins, key=lambda p: str(p.get("name") or p["id"])):
            enabled = bool(plugin.get("enabled"))
            verb = "disable" if enabled else "enable"
            rows.append(row(plugin.get("name") or plugin["id"], f"{plugin['id']} · {'Enabled' if enabled else 'Disabled'}",
                            [action(verb.title(), verb, {"plugin": plugin["id"]}, f"{verb.title()} this Omarchy plugin?")]))
        note = "Launchers are executable files in ~/.local/bin. Omarchy manages shell plugins."
    except ValueError as exc:
        note = f"Launcher management is available. Plugin list unavailable: {exc}"
    installed = apps()
    return dict(title="Extensions", subtitle="Manage launcher scripts and Omarchy shell plugins", note=note,
                fields=[field("name", "Launcher name"), field("app", "Application", "", "select",
                        [("", "Choose an application")] + [(k, v[0]) for k, v in installed.items()])],
                actions=[action("Create launcher", "create", confirm="Create this executable launcher script?")], rows=rows)


BACKUP_NAME = "pulse-flows.gpg"


def backup_path(value):
    path = Path(str(value or "")).expanduser()
    if not path.is_absolute() or not path.is_dir():
        raise ValueError("Choose an existing absolute path to your synced folder.")
    path = path.resolve(strict=True) / BACKUP_NAME
    if path.is_symlink() or (path.exists() and not path.is_file()):
        raise ValueError("The backup path must be a regular file.")
    return path


def gpg_crypt(payload, password, decrypt=False):
    if not isinstance(password, str) or not 1 <= len(password.encode()) <= 256 or "\n" in password or "\r" in password:
        raise ValueError("Enter a passphrase of up to 256 bytes without line breaks.")
    if not decrypt and len(password) < 8:
        raise ValueError("Use a passphrase of at least 8 characters.")
    read_fd, write_fd = os.pipe()
    try:
        os.write(write_fd, password.encode() + b"\n")
        os.close(write_fd)
        write_fd = -1
        args = ["gpg", "--batch", "--yes", "--no-tty", "--pinentry-mode", "loopback", "--passphrase-fd", str(read_fd),
                "--output", "-"]
        args += ["--decrypt"] if decrypt else ["--symmetric", "--cipher-algo", "AES256", "--compress-algo", "none"]
        return run(args, input=payload, pass_fds=(read_fd,), timeout=30)
    finally:
        os.close(read_fd)
        if write_fd != -1:
            os.close(write_fd)


def portable(prefs):
    """Copy only structured layouts and workflows. Drop all unrecognized keys."""
    out = dict(format="pulse-flow-settings", version=1, layouts={}, workflows={})
    for category in ("layouts", "workflows"):
        collection = prefs.get(category, {})
        if not isinstance(collection, dict) or len(collection) > 100:
            raise ValueError("Invalid settings collection.")
        for label, items in collection.items():
            name(label)
            if not isinstance(items, list) or not 1 <= len(items) <= 100:
                raise ValueError("Invalid settings entries.")
            cleaned = []
            for item in items:
                if not isinstance(item, dict):
                    raise ValueError("Invalid settings entry.")
                if category == "layouts":
                    app = item.get("app")
                    ws = item.get("workspace")
                    if not isinstance(app, str) or not re.fullmatch(r"[A-Za-z0-9_.+-]+\.desktop", app) or type(ws) is not int or not 0 < ws < 10000:
                        raise ValueError("Invalid layout entry.")
                    cleaned.append(dict(app=app, workspace=ws, floating=bool(item.get("floating")),
                                        at=item.get("at") if valid_pair(item.get("at")) else None,
                                        size=item.get("size") if valid_pair(item.get("size")) else None))
                else:
                    kind = item.get("kind")
                    if kind == "launch":
                        app = item.get("app")
                        if not isinstance(app, str) or not re.fullmatch(r"[A-Za-z0-9_.+-]+\.desktop", app):
                            raise ValueError("Invalid application ID.")
                        cleaned.append(dict(kind=kind, app=app))
                    elif kind == "workspace" and type(item.get("workspace")) is int and 0 < item["workspace"] < 10000:
                        cleaned.append(dict(kind=kind, workspace=item["workspace"]))
                    elif kind == "notify":
                        cleaned.append(dict(kind=kind))
                    else:
                        raise ValueError("Invalid workflow entry.")
            if category == "workflows" and len(cleaned) > 20:
                raise ValueError("Workflow is too long.")
            out[category][label] = cleaned
    return out


def decode_backup(raw):
    if len(raw) > 1024 * 1024:
        raise ValueError("Backup is too large.")
    try:
        data = json.loads(raw)
    except (UnicodeError, ValueError) as exc:
        raise ValueError("Invalid backup data.") from exc
    if not isinstance(data, dict) or data.get("format") != "pulse-flow-settings" or data.get("version") != 1:
        raise ValueError("This is not a supported Pulse settings backup.")
    return portable(data)


def sync_view(op, data, prefs):
    if op in ("backup", "restore"):
        path = backup_path(data.get("folder"))
        password = data.get("password")
        if op == "backup":
            # Verify an existing destination belongs to this feature before replacing it.
            if path.exists():
                if path.stat().st_size > 2 * 1024 * 1024:
                    raise ValueError("Existing backup is too large.")
                decode_backup(gpg_crypt(path.read_bytes(), password, decrypt=True))
            raw = json.dumps(portable(prefs), ensure_ascii=False).encode()
            encrypted = gpg_crypt(raw, password)
            atomic(path, encrypted)
            return dict(title="Settings backed up", note=f"Encrypted backup saved to {path}.")
        if not path.is_file() or path.stat().st_size > 2 * 1024 * 1024:
            raise ValueError("A valid settings backup was not found in that folder.")
        restored = decode_backup(gpg_crypt(path.read_bytes(), password, decrypt=True))
        prefs["layouts"] = restored["layouts"]
        prefs["workflows"] = restored["workflows"]
        save(prefs)
        return dict(title="Settings restored", note="Saved layouts and workflows were replaced. Desktop configuration was left unchanged.")
    if op != "open":
        raise ValueError("Unknown backup action")
    return dict(title="Settings backup", subtitle="Optional encrypted transfer of saved layouts and workflows",
                note="Choose your synced folder and a passphrase. Chats, credentials, live sessions and desktop configuration are excluded. GnuPG is required.",
                fields=[field("folder", "Synced folder", "", placeholder="/home/you/Sync"),
                        field("password", "Passphrase", "", "password")],
                actions=[action("Create encrypted backup", "backup", confirm="Write the encrypted settings backup to this folder? An existing Pulse backup will be replaced."),
                         action("Restore backup", "restore", confirm="Replace saved Pulse layouts and workflows from this backup?")])


VIEWS = {"workspaces": workspace_view, "workflows": workflow_view, "focus": focus_view,
         "bindings": binding_view, "extensions": extension_view, "sync": sync_view}


def dispatch(route, op, data=None):
    if route not in VIEWS:
        return dict(title="Unknown tool", error="This tool is unavailable.")
    try:
        with locked():
            return VIEWS[route](op, data if isinstance(data, dict) else {}, load())
    except (ValueError, OSError, KeyError, TypeError) as exc:
        return dict(title=ROUTES[route], error=str(exc)[:400], actions=[action("Return to tool", "open")])


if __name__ == "__main__" and len(sys.argv) == 3 and sys.argv[1] == "--focus-watch":
    if re.fullmatch(r"[a-f0-9]{32}", sys.argv[2]):
        focus_watch(sys.argv[2])
