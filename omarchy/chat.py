"""Pulse's Wayland host. No HTTP listener, browser profile or shared Codex home."""

import base64
import ctypes
import json
import os
import re
import signal
import shutil
import subprocess as sp
import sys
import tempfile
import threading
from pathlib import Path

import gi

ctypes.CDLL("libgtk4-layer-shell.so.0", mode=ctypes.RTLD_GLOBAL)
gi.require_version("Gdk", "4.0")
gi.require_version("Gtk", "4.0")
gi.require_version("Gtk4LayerShell", "1.0")
gi.require_version("WebKit", "6.0")
gi.require_version("Gsk", "4.0")
gi.require_version("Graphene", "1.0")
from gi.repository import Gdk, Gio, GLib, Graphene, Gsk, Gtk, WebKit
from gi.repository import Gtk4LayerShell as Layer

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
import workspace
from pulse_context import Context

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
        XDG_STATE_HOME=str(STATE),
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


MAX_IMAGES = 4


def image_path(image):
    key = image.get("id", "")
    if not re.fullmatch("[a-f0-9]{32}", key):
        raise ValueError("Invalid image reference")
    return DATA / "images" / (key + ".png")


def image_bytes(image):
    url = image.get("data", "")
    prefix = "data:image/png;base64,"
    if not url.startswith(prefix) or len(url) > 24 * 1024 * 1024:
        raise ValueError("Invalid image")
    raw = base64.b64decode(url[len(prefix) :], validate=True)
    if not raw.startswith(b"\x89PNG\r\n\x1a\n") or len(raw) < 24:
        raise ValueError("Invalid PNG")
    if not all(0 < int.from_bytes(raw[i : i + 4], "big") <= 2400 for i in (16, 20)):
        raise ValueError("Invalid image dimensions")
    return raw


def save_chats(chats):
    # Keep full images out of the history file and out of subsequent UI loads.
    keep = set()
    folder = DATA / "images"
    for chat in chats:
        for message in chat["messages"]:
            for image in message.get("images", []):
                path = image_path(image)
                keep.add(path)
                if "data" in image:
                    folder.mkdir(mode=0o700, exist_ok=True)
                    if not path.exists():
                        raw = image_bytes(image)
                        temp = path.with_suffix(".new")
                        temp.write_bytes(raw)
                        temp.replace(path)
                    del image["data"]
    temp = DATA / "history.new"
    temp.write_text(json.dumps(chats, ensure_ascii=False))
    temp.replace(DATA / "history.json")
    # Only after the new history is committed can deleted chats lose their files.
    for path in folder.glob("*.png"):
        if path not in keep and re.fullmatch("[a-f0-9]{32}", path.stem):
            path.unlink(missing_ok=True)
    return [path.stem for path in keep]


def request(messages, deep=False, folder=None):
    # Blood trims whole conversation pairs. Images stay in separate files.
    if not isinstance(messages, list) or not messages or len(messages) > 81:
        raise ValueError("Invalid conversation")
    turns = []
    images = []
    for index, message in enumerate(messages):
        role = "user" if index % 2 == 0 else "assistant"
        if message.get("role") != role or not isinstance(message.get("content"), str):
            raise ValueError("Invalid conversation")
        turn = {"role": role, "content": message["content"]}
        contexts = message.get("contexts", [])
        if contexts and role == "user":
            if not isinstance(contexts, list) or len(contexts) > 12:
                raise ValueError("Invalid context")
            turn["contexts"] = [
                {"name": str(c["name"])[:160], "text": str(c["text"])[:24000]}
                for c in contexts
                if isinstance(c, dict) and "name" in c and "text" in c
            ]
        turns.append(turn)
    if turns[-1]["role"] != "user":
        raise ValueError("Conversation must end with a question")
    for turn, message in zip(reversed(turns), reversed(messages)):
        if turn["role"] != "user" or not message.get("images"):
            continue
        group = message["images"]
        if not isinstance(group, list) or len(group) > MAX_IMAGES:
            raise ValueError("Too many images")
        if len(images) + len(group) > MAX_IMAGES:
            break
        images[0:0] = group
        turn["images"] = len(group)
    transcript = "\n".join(json.dumps(m, ensure_ascii=False) for m in turns)
    prompt = sp.run(
        [BINARY, "--chat-context"],
        input=transcript,
        text=True,
        capture_output=True,
        check=True,
        timeout=10,
    ).stdout
    prompt = prompt.replace(
        "Do not run tools or access files.",
        "Use only the tools explicitly enabled for this request.",
        1,
    )
    count = sum(
        json.loads(line).get("images", 0) for line in prompt.split("\n")[1:] if line
    )
    paths = []
    for image in images[len(images) - count :]:
        path = image_path(image)
        if "data" in image:
            if not folder:
                raise ValueError("Missing image workspace")
            path = Path(folder) / path.name
            path.write_bytes(image_bytes(image))
        elif not path.is_file():
            raise ValueError("Missing attachment")
        paths.append(str(path))
    if paths:
        prompt = (
            "Images follow in conversation order. Each images field counts the images for that message.\n"
            + prompt
        )
    return prompt, paths


def provider_args():
    return [sys.executable, str(ROOT / "providers.py")]


def provider_request(data, folder):
    provider = data.get("provider") or "codex"
    if provider not in ("codex", "ollama", "lmstudio", "anthropic", "gemini"):
        raise ValueError("Unknown provider")
    model = data.get("model") or ""
    effort = data.get("effort") or ("high" if data.get("deep") else "")
    if (
        not isinstance(model, str)
        or len(model) > 200
        or not isinstance(effort, str)
        or len(effort) > 32
    ):
        raise ValueError("Invalid model settings")
    prompt, images = request(data["messages"], data.get("deep"), folder)
    memory = data.get("memory", "")
    return {
        "provider": provider,
        "model": model,
        "effort": effort,
        "web": provider == "codex" and bool(data.get("web")),
        "memory": memory[:24000]
        if isinstance(memory, str) and not data.get("temporary")
        else "",
        "instructions": str(data.get("instructions") or "")[:12000],
        "prompt": prompt,
        "images": images,
    }


def clean_title(name):
    return re.sub(r"[^\w .-]", "_", str(name)).strip(" .")[:54] or "Pulse chat"


def save_note(data):
    folder = (
        SHELL.parents[1]
        / "pulse-launcher"
        / ("snippets" if data.get("kind") == "snippet" else "notes")
    )
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    if folder.is_symlink():
        raise ValueError("Invalid destination")
    title = clean_title(data["name"])
    for i in range(1, 1000):
        file = folder / (title + ("" if i == 1 else f" {i}") + ".md")
        try:
            with file.open("x") as stream:
                stream.write(data["text"] + "\n")
            return file
        except FileExistsError:
            continue
    raise ValueError("Too many files with this name")


class OverlayFrame(Gtk.Box):
    """Clip WebKit's opaque backing surface to the launcher's 16px inner radius."""

    def do_snapshot(self, snapshot):
        child = self.get_first_child()
        if child is None:
            return
        bounds = Graphene.Rect().init(0, 0, self.get_width(), self.get_height())
        clip = Gsk.RoundedRect()
        clip.init_from_rect(bounds, 16)
        snapshot.push_rounded_clip(clip)
        self.snapshot_child(child, snapshot)
        snapshot.pop()


class Overlay(Gtk.Application):
    mode = "chat"
    page = "index.html"

    def __init__(self):
        super().__init__(
            application_id="io.github.itsandrewtjames.Pulse." + self.mode.title()
        )
        self.window = None
        self.job = None
        self.files = None
        self.watches = []
        self.ready = False
        self.generation = 0
        self.discovery = {}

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
        if self.mode == "chat":
            self.resize("compact")
        else:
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
        if self.mode == "chat":
            web.connect("run-file-chooser", self.choose_images)
        web.connect("context-menu", lambda *_: True)
        web.connect("decide-policy", self.navigation)
        color = Gdk.RGBA()
        background = read_theme().get("background", "#1a1b26")
        color.parse(background)
        web.set_background_color(color)
        style = Gtk.CssProvider()
        # Hyprland needs a painted first frame before WebKit has content.
        # Match the native clip so the backing never fills the corners.
        style.load_from_string(
            f"window.pulse {{ background: {background}; border-radius: 16px; box-shadow: none; }}"
        )
        w.add_css_class("pulse")
        Gtk.StyleContext.add_provider_for_display(
            w.get_display(), style, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
        )
        self.frame = OverlayFrame()
        web.set_hexpand(True)
        web.set_vexpand(True)
        self.frame.append(web)
        w.set_child(self.frame)
        web.load_uri((ROOT / self.page).as_uri())
        self.watch()
        w.present()
        web.grab_focus()

    def navigation(self, web, decision, kind):
        if kind not in (
            WebKit.PolicyDecisionType.NAVIGATION_ACTION,
            WebKit.PolicyDecisionType.NEW_WINDOW_ACTION,
        ):
            return False
        if (
            decision.get_navigation_action().get_request().get_uri()
            == (ROOT / self.page).as_uri()
        ):
            return False
        decision.ignore()
        return True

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


def reap(proc):
    if proc.poll() is not None:
        return
    try:
        os.killpg(proc.pid, signal.SIGTERM)
        proc.wait(timeout=0.4)
    except sp.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        proc.wait()
    except ProcessLookupError:
        proc.wait()


class Chat(Overlay):
    def __init__(self):
        super().__init__()
        self.context = Context(self)
        self.last_terminal = ""
        self.docked = None
        self.size_mode = "compact"
        self.pending = []
        self.prefs = workspace.load(DATA / "preferences.json")
        action = Gio.SimpleAction.new("compose", GLib.VariantType.new("(ss)"))
        action.connect("activate", self.compose)
        self.add_action(action)

    def resize(self, mode):
        self.size_mode = mode
        if self.docked:
            return
        width, height = {
            "compact": (760, 116),
            "draft": (760, 228),
            "chat": (760, 500),
            "wide": (1040, 700),
        }[mode]
        display = self.window.get_display()
        surface = self.window.get_surface()
        monitor = (
            display.get_monitor_at_surface(surface)
            if surface
            else display.get_monitors().get_item(0)
        )
        if monitor:
            rect = monitor.get_geometry()
            width, height = min(width, rect.width - 24), min(height, rect.height - 24)
        self.window.set_default_size(width, height)

    def do_activate(self):
        if not self.window or not self.window.get_visible():
            self.context.capture_target()
        elif self.context.recorder:
            self.context.end_voice(False)
        super().do_activate()

    def compose(self, action, parameter):
        self.pending.append(parameter.unpack())
        if not self.window or not self.window.get_visible():
            self.activate()
        self.flush_drafts()

    def flush_drafts(self):
        if self.ready and self.pending:
            route, text = self.pending.pop(0)
            if route == "resume":
                self.emit_ui(resumeId=text)
            else:
                workspace.compose(self, route, text)
            if self.pending:
                GLib.idle_add(self.flush_drafts)

    def popout(self):
        previous = self.window
        previous.set_visible(False)
        if self.docked:
            previous.set_child(None)
            self.frame.append(self.web)
            self.window, self.docked = self.docked, None
            self.resize(self.size_mode)
            previous.destroy()
        else:
            self.frame.remove(self.web)
            self.docked = previous
            self.window = Gtk.ApplicationWindow(
                application=self, title="Pulse Quick Chat"
            )
            self.window.set_default_size(860, 680)
            self.window.connect("close-request", self.redock)
            self.window.set_child(self.web)
        self.window.present()
        self.web.grab_focus()
        self.emit_ui(popped=self.docked is not None)

    def redock(self, *_):
        self.popout()
        return True

    def export_chat(self, data):
        text = str(data["text"]).encode()
        dialog = Gtk.FileDialog(title="Export conversation")
        dialog.set_initial_name(clean_title(data["name"]) + ".md")

        def done(dialog, result):
            try:
                file = dialog.save_finish(result)
                if file.get_path():
                    file.replace_contents(
                        text, None, False, Gio.FileCreateFlags.PRIVATE, None
                    )
                else:
                    self.emit_ui(error="Choose a local destination.")
            except GLib.Error as exc:
                if not exc.matches(Gtk.dialog_error_quark(), Gtk.DialogError.DISMISSED):
                    self.emit_ui(error="Could not export this conversation.")
            finally:
                self.window.present()

        self.window.set_visible(False)
        dialog.save(None, None, done)

    def documents(self, ticket):
        from pulse_context import _read_file, ContextError

        dialog = Gtk.FileDialog(title="Attach documents")

        def picked(dialog, result):
            try:
                paths = [f.get_path() for f in dialog.open_multiple_finish(result)]
            except GLib.Error:
                return
            finally:
                self.window.present()

            def collect():
                if not paths or len(paths) > 8 or not all(paths):
                    raise ContextError("Choose up to eight local documents.")
                parts = [_read_file(Path(path))["context"] for path in paths]
                if len(parts) == 1:
                    return {"context": parts[0]}
                text = "\n\n".join(part["name"] + "\n" + part["text"] for part in parts)
                if len(text) > 24000:
                    raise ContextError(
                        "Combined text exceeds 24,000 characters. Select fewer or smaller documents."
                    )
                return {
                    "context": {
                        "name": ", ".join(part["name"] for part in parts)[:160],
                        "text": text,
                    }
                }

            if self.context.busy:
                return self.emit_ui(contextError="Another attachment is pending.")
            self.context.ticket = ticket
            self.context.busy = True
            self.context._run(collect)

        self.window.set_visible(False)
        dialog.open_multiple(None, None, picked)

    def choose_images(self, web, request):
        # A layer-shell overlay otherwise stays above the system file picker.
        dialog = Gtk.FileDialog(title="Attach images")
        pictures = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_PICTURES)
        if pictures and Path(pictures).is_dir():
            dialog.set_initial_folder(Gio.File.new_for_path(pictures))
        formats = Gtk.FileFilter()
        formats.set_name("Images")
        for mime in ("image/png", "image/jpeg", "image/webp"):
            formats.add_mime_type(mime)
        filters = Gio.ListStore.new(Gtk.FileFilter)
        filters.append(formats)
        dialog.set_filters(filters)

        def picked(dialog, result):
            try:
                paths = [
                    file.get_path() for file in dialog.open_multiple_finish(result)
                ]
                request.select_files([p for p in paths if p])
            except GLib.Error:
                request.cancel()
            finally:
                self.window.present()
                web.grab_focus()

        self.window.set_visible(False)
        dialog.open_multiple(None, None, picked)
        return True

    def check_login(self):
        token = self.generation

        def check():
            try:
                signed = self.status()
            except (OSError, sp.SubprocessError):
                signed = False
            GLib.idle_add(self.progress, token, {"signed": signed})

        threading.Thread(target=check, daemon=True).start()

    def status(self):
        result = sp.run(
            [CODEX, "login", "status"],
            cwd=DATA / "empty",
            env=environment(),
            capture_output=True,
            text=True,
            timeout=8,
            check=False,
        )
        return result.returncode == 0

    def stop(self):
        self.generation += 1
        if self.job:
            reap(self.job)
        self.job = None
        if self.files:
            self.files.cleanup()
            self.files = None

    def models(self, provider):
        if provider not in ("codex", "ollama", "lmstudio", "anthropic", "gemini"):
            raise ValueError("Unknown provider")
        if provider in self.discovery:
            return
        proc = sp.Popen(
            provider_args() + ["models"],
            env=environment(),
            cwd=DATA / "empty",
            stdin=sp.PIPE,
            stdout=sp.PIPE,
            stderr=sp.DEVNULL,
            text=True,
            start_new_session=True,
        )
        self.discovery[provider] = proc

        def load():
            try:
                stdout, _ = proc.communicate(
                    json.dumps({"provider": provider}), timeout=35
                )
                if proc.returncode:
                    raise ValueError("Discovery failed")
                data = json.loads(stdout.splitlines()[-1])
            except (OSError, ValueError, IndexError, sp.SubprocessError):
                if proc.poll() is None:
                    try:
                        os.killpg(proc.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    proc.wait()
                data = {
                    "models": [],
                    "provider": provider,
                    "providerError": "Couldn’t load models. Check the provider and retry.",
                }
            GLib.idle_add(self.models_loaded, provider, proc, data)

        threading.Thread(target=load, daemon=True).start()

    def models_loaded(self, provider, proc, data):
        if self.discovery.get(provider) is proc:
            del self.discovery[provider]
            self.emit_ui(**data)
        return False

    def progress(self, token, data):
        if token == self.generation:
            self.emit_ui(**data)
        return False

    def start(self, action, data):
        if self.job:
            return
        files = tempfile.TemporaryDirectory(
            prefix="pulse-", dir=os.getenv("XDG_RUNTIME_DIR")
        )
        payload = None
        self.authenticating = action != "ask"
        if action == "ask":
            try:
                payload = json.dumps(
                    provider_request(data, files.name), ensure_ascii=False
                )
            except (OSError, ValueError, KeyError, TypeError, sp.SubprocessError):
                files.cleanup()
                self.emit_ui(
                    error="Couldn’t prepare this chat. Check the message and attachments, then retry."
                )
                return
            args = provider_args() + ["ask"]
        else:
            args = [CODEX, "logout" if action == "logout" else "login"]
            if action == "device":
                args.append("--device-auth")
        if action == "login":
            self.window.set_visible(False)
        try:
            self.job = proc = sp.Popen(
                args,
                env=environment(),
                cwd=DATA / "empty",
                start_new_session=True,
                stdin=sp.PIPE,
                stdout=sp.PIPE,
                text=True,
                stderr=sp.DEVNULL if payload is not None else sp.STDOUT,
            )
        except OSError:
            files.cleanup()
            raise
        self.files = files
        self.generation += 1
        token = self.generation

        def work():
            try:
                if payload is not None:
                    proc.stdin.write(payload)
                    proc.stdin.close()
                    terminal = False
                    for line in proc.stdout:
                        result = json.loads(line)
                        if "reply" in result or "error" in result:
                            terminal = True
                            break
                        if isinstance(result.get("delta"), str):
                            GLib.idle_add(
                                self.progress, token, {"delta": result["delta"]}
                            )
                    proc.wait(timeout=5)
                    if terminal:
                        GLib.idle_add(self.finish, token, result)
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
                        GLib.idle_add(self.finish, token, {"signed": self.status()})
                        return
                    message = "Sign-in changed or expired. Try again with ChatGPT or a device code."
            except (OSError, ValueError, sp.SubprocessError):
                reap(proc)
                message = "Request failed. Check the provider and retry."
            GLib.idle_add(self.finish, token, {"error": message})

        threading.Thread(target=work, daemon=True).start()

    def device(self, token, code):
        if token == self.generation:
            self.emit_ui(code=code)

    def finish(self, token, result):
        if token == self.generation and self.job is not None:
            self.job = None
            self.files.cleanup()
            self.files = None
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
                    preferences={**self.prefs, "builtins": workspace.BUILTINS},
                    capabilities=self.context.capabilities(),
                )
                self.check_login()
                self.models(self.prefs.get("provider", "codex"))
                self.flush_drafts()
            elif action == "preferences":
                self.prefs = workspace.save(
                    DATA / "preferences.json", data["preferences"]
                )
            elif action == "exportChat":
                self.export_chat(data)
            elif action == "documents":
                self.documents(data.get("ticket"))
            elif action == "popout":
                self.popout()
            elif action == "suite":
                if data.get("route") in ("home", "ai"):
                    sp.Popen(
                        [str(BINARY), "tools", data["route"]], start_new_session=True
                    )
                    self.window.set_visible(False)
            elif action == "completed":
                if (
                    self.prefs.get("notifyCompleted")
                    and not data.get("temporary")
                    and not self.window.get_visible()
                ):
                    self.send_notification(
                        "reply", Gio.Notification.new("Your Pulse reply is ready")
                    )
            elif action == "saveNote":
                save_note(data)
                self.emit_ui(notice="Saved in Pulse")
            elif action == "speak":
                speak = shutil.which("espeak-ng") or shutil.which("espeak")
                if not speak:
                    self.emit_ui(error="Install espeak-ng to read replies aloud.")
                else:
                    proc = sp.Popen(
                        [speak, "--stdin"], stdin=sp.PIPE, start_new_session=True
                    )
                    threading.Thread(
                        target=proc.communicate,
                        args=(str(data["text"])[:12000].encode(),),
                        daemon=True,
                    ).start()
            elif action == "command":
                workspace.compose(self, "prompt", data["name"], data.get("ticket"))
            elif action == "context":
                self.context.request(data["kind"], data.get("ticket"))
            elif action == "recordVoice":
                self.context.request("dictation", data.get("ticket"), record=True)
            elif action == "endVoice":
                self.context.end_voice(data.get("keep") is True)
            elif action == "paste":
                self.context.paste(data["text"])
            elif action == "resize":
                self.resize(data["mode"])
            elif action == "preview":
                raw = image_path(data).read_bytes()
                self.emit_ui(
                    preview={
                        "id": data["id"],
                        "data": "data:image/png;base64,"
                        + base64.b64encode(raw).decode(),
                    }
                )
            elif action == "openLink" and workspace.allowed_link(data["url"]):
                Gio.AppInfo.launch_default_for_uri(data["url"], None)
                self.window.set_visible(False)
            elif action == "models":
                self.models(data.get("provider", "codex"))
            elif action == "save":
                self.emit_ui(saved=save_chats(data["chats"]))
            elif action in ("login", "device", "logout", "ask"):
                data["memory"] = workspace.memory(self.prefs, data.get("temporary"))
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
                self.context.end_voice(False)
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
        self.context.close()
        self.stop()
        for proc in self.discovery.values():
            reap(proc)
        self.discovery.clear()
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
        app = Chat()
        if len(sys.argv) == 3 and sys.argv[1] in ("compose", "command"):
            if sys.argv[1] == "command":
                payload = ("prompt", sys.argv[2])
            elif sys.argv[2] == "image":
                payload = (
                    "image",
                    base64.b64encode(sys.stdin.buffer.read(16 * 1024 * 1024)).decode(),
                )
            else:
                stream = sys.stdin.buffer
                if sys.argv[2] == "terminal" and stream.seekable():
                    stream.seek(max(0, os.fstat(stream.fileno()).st_size - 64000))
                payload = (
                    sys.argv[2],
                    stream.read(64000).decode("utf8", "replace").replace(chr(0), ""),
                )
            app.register(None)
            if app.get_is_remote():
                app.activate_action("compose", GLib.Variant("(ss)", payload))
                app.get_dbus_connection().flush_sync(None)
                sys.exit(0)
            app.pending.append(payload)
        app.run([])
