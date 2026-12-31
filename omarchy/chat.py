"""Pulse's Wayland host. No HTTP listener, browser profile or shared Codex home."""

import ctypes
import json
import os
from pathlib import Path
import re
import signal
import sys
import subprocess as sp
import threading

import gi

ctypes.CDLL("libgtk4-layer-shell.so.0", mode=ctypes.RTLD_GLOBAL)
gi.require_version("Gdk", "4.0")
gi.require_version("Gtk", "4.0")
gi.require_version("Gtk4LayerShell", "1.0")
gi.require_version("WebKit", "6.0")
from gi.repository import Gdk, Gio, GLib, Gtk, Gtk4LayerShell as Layer, WebKit

ROOT = Path(__file__).resolve().parent
STATE = Path(os.getenv("XDG_STATE_HOME") or Path.home() / ".local/state")
DATA = STATE / "pulse/chat"
THEME = STATE / "omarchy/current/theme/colors.toml"
SHELL = (
    Path(os.getenv("XDG_CONFIG_HOME") or Path.home() / ".config") / "omarchy/shell.toml"
)
CODEX = "/usr/bin/codex"
BINARY = ROOT.parent.parent / "bin/pulse"


def environment():
    # In particular, never inherit CODEX_THREAD_ID, an API key or a remote server.
    env = {
        k: os.environ[k]
        for k in (
            "HOME",
            "LANG",
            "USER",
            "WAYLAND_DISPLAY",
            "DISPLAY",
            "XDG_RUNTIME_DIR",
            "DBUS_SESSION_BUS_ADDRESS",
            "XDG_CURRENT_DESKTOP",
        )
        if k in os.environ
    }
    return dict(
        env,
        PATH="/usr/local/bin:/usr/bin",
        CODEX_HOME=str(DATA / "codex"),
        CODEX_SQLITE_HOME=str(DATA / "codex"),
        NO_COLOR="1",
    )


def read_theme():
    values = {}
    if THEME.exists():
        for key, color in re.findall(
            r"""(?m)^\s*(\w+)\s*=\s*["']?(#[a-fA-F0-9]{6})""", THEME.read_text()
        ):
            values[key] = color
    if SHELL.exists():
        size = re.search(r"base-size\s*=\s*(\d+)", SHELL.read_text())
        if size:
            values["size"] = str(max(10, min(26, int(size[1]))) + 2) + "px"
    return values


def request(messages, deep):
    transcript = "\n".join(json.dumps(m, ensure_ascii=False) for m in messages)
    prompt = sp.run(
        [BINARY, "--chat-context"],
        input=transcript,
        text=True,
        capture_output=True,
        check=True,
    ).stdout
    args = [
        CODEX,
        "exec",
        "--ephemeral",
        "--ignore-user-config",
        "--ignore-rules",
        "--skip-git-repo-check",
        "--no-read-memories",
        "--no-subagents",
        "--sandbox",
        "read-only",
        "--disable",
        "shell_tool",
        "--disable",
        "apps",
        "--web-search",
        "disabled",
        "--effort",
        "high" if deep else "low",
        "-c",
        "project_doc_max_bytes=0",
        "-c",
        'history.persistence="none"',
        "-",
    ]
    return args, prompt


class Overlay(Gtk.Application):
    mode = "chat"
    page = "index.html"

    def __init__(self):
        super().__init__(
            application_id="io.github.itsandrewtjames.Pulse." + self.mode.title()
        )
        self.window = None
        self.job = None
        self.watches = []
        self.ready = False
        self.generation = 0

    def do_activate(self):
        if self.window:
            if self.window.get_visible():
                self.window.set_visible(False)
            else:
                self.window.present()
                self.web.grab_focus()
                self.emit_ui(focus=True, theme=read_theme())
            return
        self.window = w = Gtk.ApplicationWindow(application=self, title="Pulse")
        w.set_decorated(False)
        w.set_default_size(760, 540)
        Layer.init_for_window(w)
        Layer.set_namespace(w, "pulse-" + self.mode)
        Layer.set_layer(w, Layer.Layer.OVERLAY)
        Layer.set_keyboard_mode(w, Layer.KeyboardMode.EXCLUSIVE)
        self.web = web = WebKit.WebView(
            network_session=WebKit.NetworkSession.new_ephemeral()
        )
        manager = web.get_user_content_manager()
        manager.register_script_message_handler("pulse", None)
        manager.connect("script-message-received::pulse", self.handle)
        web.connect("context-menu", lambda *_: True)
        web.connect("decide-policy", self.navigation)
        color = Gdk.RGBA()
        color.parse(read_theme().get("background", "#1a1b26"))
        web.set_background_color(color)
        w.set_child(web)
        web.load_uri((ROOT / self.page).as_uri())
        self.watch()
        w.present()
        web.grab_focus()

    def navigation(self, web, decision, kind):
        if kind in (
            WebKit.PolicyDecisionType.NAVIGATION_ACTION,
            WebKit.PolicyDecisionType.NEW_WINDOW_ACTION,
        ):
            if (
                decision.get_navigation_action().get_request().get_uri()
                != (ROOT / self.page).as_uri()
            ):
                decision.ignore()
                return True
        return False

    def watch(self):
        for monitor in self.watches:
            monitor.cancel()
        self.watches.clear()
        for folder in {THEME.parent, THEME.parent.parent, SHELL.parent}:
            if folder.exists():
                m = Gio.File.new_for_path(str(folder)).monitor_directory(
                    Gio.FileMonitorFlags.NONE, None
                )
                m.connect("changed", self.changed)
                self.watches.append(m)
        self.emit_ui(theme=read_theme())

    def changed(self, monitor, file, other, event):
        if file.get_basename() in (
            "theme",
            "colors.toml",
            "theme.generation",
            "shell.toml",
        ):
            GLib.timeout_add(100, self.watch)

    def emit_ui(self, **data):
        if self.ready:
            self.web.evaluate_javascript(
                "receive(" + json.dumps(data) + ")", -1, None, None, None
            )


class Chat(Overlay):
    def status(self):
        result = sp.run(
            [CODEX, "login", "status"],
            cwd=DATA / "empty",
            env=environment(),
            capture_output=True,
            text=True,
            timeout=8,
        )
        return result.returncode == 0

    def stop(self):
        self.generation += 1
        if self.job and self.job.poll() is None:
            os.killpg(self.job.pid, signal.SIGTERM)
        self.job = None

    def start(self, action, data):
        if self.job:
            return
        if action == "ask":
            args, prompt = request(data["messages"], data.get("deep"))
        else:
            args = [CODEX, "logout" if action == "logout" else "login"]
            if action == "device":
                args.append("--device-auth")
            prompt = None
        self.authenticating = action != "ask"
        if action == "login":
            self.window.set_visible(False)
        self.job = proc = sp.Popen(
            args,
            env=environment(),
            cwd=DATA / "empty",
            start_new_session=True,
            stdin=sp.PIPE,
            stdout=sp.PIPE,
            text=True,
            stderr=sp.DEVNULL if prompt else sp.STDOUT,
        )
        token = self.generation

        def work():
            try:
                if prompt:
                    reply = proc.communicate(prompt, timeout=300)[0].strip()
                    if not proc.returncode and reply:
                        GLib.idle_add(self.finish, token, dict(reply=reply))
                        return
                    message = (
                        "No reply. Check your connection or sign in again, then retry."
                    )
                else:
                    for line in proc.stdout:
                        clean = re.sub(r"\x1b\[[0-9;]*m", "", line)
                        code = re.search(r"\b[A-Z0-9]{4,6}-[A-Z0-9]{4,6}\b", clean)
                        if action == "device" and code:
                            GLib.idle_add(self.device, token, code[0])
                    if proc.wait() == 0:
                        GLib.idle_add(self.finish, token, dict(signed=self.status()))
                        return
                    message = "Sign-in changed or expired. Try again with ChatGPT or a device code."
            except (OSError, sp.SubprocessError):
                proc.kill()
                proc.wait()
                message = "Request timed out. Try again."
            GLib.idle_add(self.finish, token, dict(error=message))

        threading.Thread(target=work, daemon=True).start()

    def device(self, token, code):
        if token == self.generation:
            self.emit_ui(code=code)

    def finish(self, token, result):
        if token == self.generation:
            self.job = None
            if "signed" in result or ("error" in result and self.authenticating):
                self.window.present()
            self.emit_ui(**result)

    def selection(self, clipboard, result):
        try:
            self.emit_ui(selection=(clipboard.read_text_finish(result) or "")[:24000])
        except GLib.Error:
            self.emit_ui(selection="")

    def handle(self, manager, value):
        action = None
        try:
            data = json.loads(value.to_string())
            action = data["action"]
            if action == "ready":
                self.ready = True
                path = DATA / "history.json"
                self.emit_ui(
                    theme=read_theme(),
                    chats=json.loads(path.read_text()) if path.exists() else [],
                    signed=self.status(),
                )
            elif action == "save":
                temp = DATA / "history.new"
                temp.write_text(json.dumps(data["chats"], ensure_ascii=False))
                temp.replace(DATA / "history.json")
            elif action in ("login", "device", "logout", "ask"):
                self.start(action, data)
            elif action == "openDevice":
                self.window.set_visible(False)
                Gio.AppInfo.launch_default_for_uri(
                    "https://auth.openai.com/codex/device", None
                )
            elif action == "selection":
                self.window.get_primary_clipboard().read_text_async(
                    None, self.selection
                )
            elif action == "copy":
                self.window.get_clipboard().set(data["text"])
            elif action == "cancel":
                self.stop()
                self.emit_ui(stopped=True)
            elif action == "hide":
                self.window.set_visible(False)
            elif action == "quit":
                self.stop()
                self.quit()
        except (OSError, ValueError, sp.SubprocessError, GLib.Error):
            if action == "save":
                self.emit_ui(
                    storageError="History could not be saved. Check your storage permissions."
                )
                return
            self.window.present()
            self.emit_ui(
                error="Could not access Pulse data or Codex. Check the installation and retry."
            )

    def do_shutdown(self):
        self.stop()
        Gtk.Application.do_shutdown(self)


def bindings():
    raw = sp.check_output(["hyprctl", "-j", "binds"], timeout=3, stderr=sp.DEVNULL)
    records = sp.check_output([BINARY, "--preview-bindings"], input=raw, timeout=3)
    return json.loads(records)


def label_keys(rows):
    # Resolve code: bindings against the current GDK keymap on the UI thread.
    display = Gdk.Display.get_default()
    aliases = {}
    names = Path("/usr/share/omarchy-platform/key-names")
    if names.is_file():
        for line in names.read_text().splitlines():
            fields = line.split()
            if len(fields) == 2:
                aliases[fields[0]] = fields[1]
    for row in rows:
        if not row["key"]:
            ok, _, keys = display.map_keycode(row["code"])
            row["key"] = (
                Gdk.keyval_name(keys[0]) if ok else None
            ) or f"Code {row['code']}"
        row["label"] = aliases.get(row["key"], row["key"])
    return rows


class Keys(Overlay):
    mode = "keys"
    page = "keys.html"
    refreshing = False
    previous = None
    timer = None

    def handle(self, manager, value):
        data = json.loads(value.to_string())
        action = data["action"]
        if action == "ready":
            self.ready = True
            self.emit_ui(theme=read_theme(), focus=True)
            self.refresh()
        elif action == "refresh":
            self.refresh()
        elif action == "copy":
            self.window.get_clipboard().set(data["text"])
        elif action == "hide":
            self.window.set_visible(False)

    def do_activate(self):
        if self.timer:
            GLib.source_remove(self.timer)
            self.timer = None
        super().do_activate()
        if self.window.get_visible():
            if self.ready:
                self.refresh()
            # Hyprland emits no socket event for individual runtime binds.
            self.timer = GLib.timeout_add_seconds(2, self.tick)

    def tick(self):
        if not self.window.get_visible():
            self.timer = None
            return False
        self.refresh(False)
        return True

    def refresh(self, force=True):
        if self.refreshing:
            return
        self.refreshing = True

        def read():
            try:
                rows = bindings()
            except (ValueError, OSError, sp.SubprocessError):
                rows = None
            GLib.idle_add(self.loaded, rows, force)

        threading.Thread(target=read, daemon=True).start()

    def loaded(self, rows, force):
        self.refreshing = False
        if rows is None:
            self.previous = None
            self.emit_ui(
                error="Couldn’t read Hyprland shortcuts. Check your session and try again."
            )
            return
        rows = label_keys(rows)
        if force or rows != self.previous:
            self.emit_ui(bindings=rows)
        self.previous = rows


if __name__ == "__main__":
    os.umask(0o077)
    if sys.argv[1:] == ["keys"]:
        Keys().run([])
    else:
        for folder in (DATA, DATA / "codex", DATA / "empty"):
            folder.mkdir(exist_ok=True, parents=True, mode=0o700)
        Chat().run([])
