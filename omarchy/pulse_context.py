"""Explicit, local context capture for the Pulse layer-shell host.

No source is read until requested. The host presents returned content for review.
"""

import base64
import itertools
import json
import os
import re
import selectors
import shutil
import signal
import stat
import subprocess
import tempfile
import threading
import time
from pathlib import Path

TEXT_LIMIT = 24_000
IMAGE_LIMIT = 17 * 1024 * 1024
FILE_LIMIT = 8 * 1024 * 1024
IMAGE_SUFFIXES = {".png", ".jpg", ".jpeg", ".webp"}
KINDS = (
    "selection",
    "clipboard",
    "screenshot",
    "window",
    "file",
    "folder",
    "git",
    "hyprland",
    "omarchy",
    "logs",
    "terminal",
    "dictation",
)
TEXT_SUFFIXES = {
    ".txt",
    ".md",
    ".rst",
    ".py",
    ".rs",
    ".c",
    ".h",
    ".cpp",
    ".hpp",
    ".js",
    ".jsx",
    ".ts",
    ".tsx",
    ".css",
    ".html",
    ".json",
    ".toml",
    ".yaml",
    ".yml",
    ".sh",
    ".bash",
    ".zsh",
    ".fish",
    ".lua",
    ".go",
    ".java",
    ".rb",
    ".sql",
    ".xml",
    ".csv",
    ".ini",
    ".conf",
    ".log",
    ".nix",
    ".ex",
    ".exs",
    ".swift",
    ".kt",
    ".svelte",
    ".vue",
}
PRIVATE_PARTS = {
    ".ssh",
    ".gnupg",
    ".aws",
    ".azure",
    ".kube",
    ".password-store",
    ".codex",
    ".docker",
    ".netrc",
    ".npmrc",
    ".pypirc",
    ".git",
    "keyrings",
    "gcloud",
    "gh",
    "1password",
    "bitwarden",
    "kwalletd",
    "credentials",
    "secrets",
    "vaults",
}
PRIVATE_NAME = re.compile(
    r"(^\.env(?:\.|$)|(?:^|[._-])(secret|secrets|credential|credentials|"
    r"token|tokens|password|passwords|private|auth)(?:[._-]|$)|"
    r"\.(?:pem|key|p12|pfx|kdbx|gpg|asc)$)",
    re.IGNORECASE,
)
TERMINAL = re.compile(
    r"(^|[._-])(terminal|kitty|foot|alacritty|ghostty|wezterm|konsole|"
    r"tilix|xterm|urxvt|st|console|kgx|blackbox|rio|contour|warp|tabby)([._-]|$)",
    re.IGNORECASE,
)


class ContextError(Exception):
    """A safe, user-facing failure without command output or private paths."""


def _gtk():
    import gi

    gi.require_version("Gtk", "4.0")
    from gi.repository import Gio, GLib, Gtk

    return Gio, GLib, Gtk


def _bounded_command(args, limit=TEXT_LIMIT * 4, timeout=8, cwd=None, cancel=None):
    """Read at most limit bytes, including for unexpectedly large subprocess output."""
    try:
        proc = subprocess.Popen(
            args,
            cwd=cwd,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )
    except OSError as exc:
        raise ContextError("A required local tool is unavailable.") from exc
    deadline = time.monotonic() + timeout
    output = bytearray()
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(proc.stdout, selectors.EVENT_READ)
            while True:
                remaining = deadline - time.monotonic()
                if cancel and cancel.is_set():
                    raise ContextError("The request was cancelled.")
                if remaining <= 0:
                    raise ContextError("The local tool timed out.")
                if not selector.select(min(remaining, 0.25) if cancel else remaining):
                    if cancel:
                        continue
                    raise ContextError("The local tool timed out.")
                chunk = os.read(
                    proc.stdout.fileno(), min(65536, limit + 1 - len(output))
                )
                if not chunk:
                    break
                output.extend(chunk)
                if len(output) > limit:
                    raise ContextError("The selected context is too large.")
        try:
            code = proc.wait(timeout=max(0.01, deadline - time.monotonic()))
        except subprocess.TimeoutExpired as exc:
            raise ContextError("The local tool timed out.") from exc
        if code:
            raise ContextError("The local tool could not complete the request.")
        return bytes(output)
    finally:
        if proc.poll() is None:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        proc.wait()
        proc.stdout.close()


def _text(raw, limit=TEXT_LIMIT):
    value = (
        raw.decode("utf-8", errors="replace") if isinstance(raw, bytes) else str(raw)
    )
    value = re.sub(r"[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]", "", value)
    return value[:limit]


def _public_path(path, folder=False):
    selected = Path(path).expanduser()
    # Reject symlinks along the chosen path, including links into protected locations.
    try:
        absolute = selected.absolute()
        if any(p.is_symlink() for p in (absolute, *absolute.parents)):
            raise ContextError("Choose a file or folder without symbolic links.")
        resolved = absolute.resolve(strict=True)
    except (OSError, RuntimeError) as exc:
        raise ContextError("The selected item is unavailable.") from exc
    parts = {part.lower() for part in resolved.parts}
    if (
        parts.intersection(PRIVATE_PARTS)
        or any(PRIVATE_NAME.search(part) for part in resolved.parts)
        or any(
            resolved.is_relative_to(root)
            for root in map(Path, ("/proc", "/sys", "/dev", "/run", "/etc"))
        )
    ):
        raise ContextError(
            "This location may contain private data. Choose a project file or folder."
        )
    if folder and (resolved == Path.home() or resolved == Path(resolved.anchor)):
        raise ContextError(
            "Choose a project folder instead of the home or root folder."
        )
    try:
        mode = resolved.stat().st_mode
    except OSError as exc:
        raise ContextError("The selected item is unavailable.") from exc
    if not (stat.S_ISDIR(mode) if folder else stat.S_ISREG(mode)):
        raise ContextError("Choose a folder." if folder else "Choose a regular file.")
    return resolved


def _office_text(path):
    """Extract visible cell values or paragraphs without executing embedded content."""
    import zipfile
    from xml.etree import ElementTree as ET

    budget = 8 * 1024 * 1024

    def parse(name):
        nonlocal budget
        info = book.getinfo(name)
        budget -= info.file_size
        if budget < 0:
            raise ContextError("Document contents exceed the 8 MB extraction limit.")
        raw = book.read(info)
        if b"\0" in raw or b"<!DOCTYPE" in raw or b"<!ENTITY" in raw:
            raise ContextError("Unsupported document encoding or XML declaration.")
        return ET.fromstring(raw.decode("utf-8-sig"))

    def strings(node):
        return "".join(n.text or "" for n in node.findall(".//{*}t"))

    def lines():
        suffix = path.suffix.lower()
        if suffix == ".docx":
            for p in parse("word/document.xml").iterfind(".//{*}p"):
                yield strings(p)
        elif suffix == ".ods":
            for row in parse("content.xml").iterfind(".//{*}table-row"):
                for cell in row:
                    yield (
                        " ".join(
                            "".join(p.itertext()) for p in cell.iterfind(".//{*}p")
                        )
                        + "\t"
                    )
                yield "\n"
        else:
            shared = []
            if "xl/sharedStrings.xml" in book.namelist():
                shared = [strings(s) for s in parse("xl/sharedStrings.xml")]
            for name in sorted(book.namelist()):
                if not re.fullmatch(r"xl/worksheets/sheet[0-9]+\.xml", name):
                    continue
                yield "[" + Path(name).stem + "]\n"
                for row in parse(name).iterfind(".//{*}row"):
                    for cell in row.iterfind("{*}c"):
                        value = cell.findtext("{*}v", default="")
                        if cell.get("t") == "s":
                            if not value.isdigit():
                                raise ValueError
                            value = shared[int(value)]
                        elif cell.get("t") == "inlineStr":
                            value = strings(cell)
                        yield cell.get("r", "") + "=" + value + "\t"
                    yield "\n"

    try:
        with zipfile.ZipFile(path) as book:
            parts = []
            length = 0
            for part in lines():
                if path.suffix.lower() == ".docx":
                    part += "\n"
                parts.append(part)
                length += len(part)
                if length > TEXT_LIMIT:
                    break
            return "".join(parts)
    except (
        zipfile.BadZipFile,
        KeyError,
        IndexError,
        ET.ParseError,
        ValueError,
        RuntimeError,
        OverflowError,
        LookupError,
    ) as exc:
        raise ContextError(
            "Could not read this document. Choose an unencrypted, valid file."
        ) from exc


def _read_file(path):
    path = _public_path(path)
    if path.stat().st_size > FILE_LIMIT:
        raise ContextError("Choose a file smaller than 8 MB.")
    if path.suffix.lower() in {".docx", ".xlsx", ".ods"}:
        raw = _office_text(path)
    elif path.suffix.lower() == ".pdf":
        raw = _bounded_command(
            ["pdftotext", "-f", "1", "-l", "12", "-layout", str(path), "-"],
            limit=256_000,
        )
    else:
        if path.suffix.lower() not in TEXT_SUFFIXES and path.name not in {
            "README",
            "LICENSE",
            "Makefile",
            "Dockerfile",
            "Cargo.lock",
        }:
            raise ContextError("Choose text, PDF, DOCX, XLSX or ODS.")
        with path.open("rb") as stream:
            raw = stream.read(TEXT_LIMIT * 4 + 1)
        if b"\0" in raw:
            raise ContextError("This file does not appear to contain text.")
    content = _text(raw, TEXT_LIMIT + 1)
    if not content.strip():
        raise ContextError("No text was found in the selected file.")
    if len(content) > TEXT_LIMIT:
        content = content[: TEXT_LIMIT - 27] + "\n[Text truncated by Pulse]"
    if path.suffix.lower() == ".pdf":
        content = (
            _text(content, TEXT_LIMIT - 35) + "\n[PDF limited to the first 12 pages]"
        )
    return {"context": {"name": path.name, "text": content}}


def _pixbuf():
    import gi

    gi.require_version("GdkPixbuf", "2.0")
    from gi.repository import GdkPixbuf

    return GdkPixbuf.Pixbuf


def _image_file(path):
    path = _public_path(path)
    if path.suffix.lower() not in IMAGE_SUFFIXES or path.stat().st_size > FILE_LIMIT:
        raise ContextError("Choose a PNG, JPEG or WebP image smaller than 8 MB.")
    pixbuf = _pixbuf()
    fmt, width, height = pixbuf.get_file_info(str(path))
    if (
        not fmt
        or fmt.get_name().lower() not in {"png", "jpeg", "webp"}
        or width <= 0
        or height <= 0
        or width * height > 40_000_000
        or max(width, height) > 12_000
    ):
        raise ContextError("This image format or size is unsupported.")
    scale = min(1, 2000 / max(width, height))
    image = pixbuf.new_from_file_at_scale(
        str(path), max(1, int(width * scale)), max(1, int(height * scale)), True
    )
    image = image.apply_embedded_orientation() or image
    saved, raw = image.save_to_bufferv("png", [], [])
    raw = bytes(raw)
    if not saved or len(raw) > IMAGE_LIMIT:
        raise ContextError("The image could not be prepared.")
    return {
        "contextImage": "data:image/png;base64," + base64.b64encode(raw).decode("ascii")
    }


def _selected_file(path):
    if Path(path).suffix.lower() in IMAGE_SUFFIXES:
        return _image_file(path)
    return _read_file(path)


def _folder_context(path):
    path = _public_path(path, folder=True)
    entries = []
    for entry in itertools.islice(path.iterdir(), 500):
        if entry.name.startswith(".") or PRIVATE_NAME.search(entry.name):
            continue
        try:
            if entry.is_symlink():
                continue
            entries.append(entry.name + ("/" if entry.is_dir() else ""))
        except OSError:
            continue
    entries.sort(key=str.casefold)
    if not entries:
        raise ContextError("This folder has no shareable entries.")
    listing = "\n".join(entries[:150])
    if len(entries) > 150:
        listing += "\n[Listing limited to 150 entries]"
    return {"context": {"name": path.name + " folder", "text": _text(listing)}}


def _git_context(path):
    path = _public_path(path, folder=True)
    if not (path / ".git").exists():
        raise ContextError("Choose the root of a Git repository.")
    base = [
        "git",
        "--no-pager",
        "--no-optional-locks",
        "-c",
        "protocol.allow=never",
        "-c",
        "core.fsmonitor=false",
        "-c",
        "core.hooksPath=/dev/null",
        "-c",
        "log.showSignature=false",
    ]

    def git(*args):
        return _text(_bounded_command([*base, *args], cwd=path))

    branch = git("branch", "--show-current").strip() or "Detached HEAD"
    try:
        commits = git(
            "log", "-n", "5", "--no-notes", "--no-show-signature", "--format=%h %s"
        )
    except ContextError:
        commits = "(no commits)"

    # Restrict the diff itself, including both sides of renames. Paths can contain
    # newlines or magic pathspecs. Never feed unchecked filenames back to Git.
    def diff(staged):
        flags = ["--cached"] if staged else []
        args = [
            *base,
            "--literal-pathspecs",
            "diff",
            *flags,
            "--no-ext-diff",
            "--no-textconv",
            "--no-renames",
        ]
        names = _bounded_command([*args, "--name-only", "-z"], cwd=path).split(b"\0")
        safe = []
        for raw in names:
            if not raw:
                continue
            name = os.fsdecode(raw)
            if any(
                part.startswith(".") or PRIVATE_NAME.search(part)
                for part in Path(name).parts
            ):
                continue
            safe.append(name)
        if not safe:
            return "(no shareable changes)"
        try:
            patch = _bounded_command([*args, "--unified=2", "--", *safe[:20]], cwd=path)
            return _text(patch, 8500) + (
                "\n[partial diff]" if len(patch) > 8500 or len(safe) > 20 else ""
            )
        except ContextError:
            return "Diff unavailable. Changed paths only:\n" + "\n".join(safe[:20])

    text = f"Branch: {branch}\nStaged changes:\n{diff(True)}\nUnstaged changes:\n{diff(False)}\nRecent commits:\n{commits}"
    return {"context": {"name": "Git · " + path.name, "text": _text(text)}}


def _window_info(address=None, timeout=2):
    command = (
        ["hyprctl", "-j", "clients"] if address else ["hyprctl", "-j", "activewindow"]
    )
    data = json.loads(_bounded_command(command, limit=2_000_000, timeout=timeout))
    if address:
        return next((item for item in data if item.get("address") == address), {})
    return data if isinstance(data, dict) else {}


def _address(info):
    address = info.get("address", "")
    return (
        address
        if isinstance(address, str) and re.fullmatch(r"0x[0-9a-fA-F]+", address)
        else None
    )


def _screenshot(cancel=None):
    region = (
        _bounded_command(["slurp"], limit=256, timeout=180, cancel=cancel)
        .decode()
        .strip()
    )
    match = re.fullmatch(r"(-?\d+),(-?\d+) (\d+)x(\d+)", region)
    if not match or int(match[3]) <= 0 or int(match[4]) <= 0:
        raise ContextError("Screenshot selection was cancelled.")
    scale = min(1.0, 2200 / max(int(match[3]), int(match[4])))
    raw = _bounded_command(
        ["grim", "-s", f"{scale:.6f}", "-g", region, "-"],
        limit=IMAGE_LIMIT,
        timeout=15,
        cancel=cancel,
    )
    if (
        not raw.startswith(b"\x89PNG\r\n\x1a\n")
        or len(raw) < 24
        or not all(0 < int.from_bytes(raw[i : i + 4], "big") <= 2400 for i in (16, 20))
    ):
        raise ContextError("The screenshot could not be prepared.")
    return {
        "contextImage": "data:image/png;base64," + base64.b64encode(raw).decode("ascii")
    }


class Context:
    def __init__(self, host):
        self.host = host
        self.target = None
        self.target_identity = None
        self.busy = False
        self.dialog = None
        self.recording = False
        self.recorder = None
        self.closed = threading.Event()
        self.ticket = None
        self.paste_lock = threading.Lock()

    def capabilities(self):
        available = {
            "screenshot": ("slurp", "grim"),
            "window": ("hyprctl",),
            "git": ("git",),
            "hyprland": ("hyprctl",),
            "omarchy": ("omarchy",),
            "logs": ("journalctl",),
            "dictation": ("hex",)
            if shutil.which("hex")
            else ("superwhisper", "pw-record", "timeout"),
        }
        return [
            kind
            for kind in KINDS
            if all(shutil.which(tool) for tool in available.get(kind, ()))
        ]

    def capture_target(self):
        # Called while the overlay is hidden. Retain only the focus identity.
        self.target = None
        self.target_identity = None
        try:
            info = _window_info(timeout=0.4)
            self.target = _address(info)
            if self.target:
                self.target_identity = (info.get("pid"), info.get("class"))
        except (ContextError, ValueError, TypeError):
            pass

    def _idle(self, callback, *args):
        if self.closed.is_set():
            return
        _, glib, _ = _gtk()
        glib.idle_add(callback, *args)

    def _finish(self, result, restore=False):
        self.busy = False
        if restore:
            self.host.window.present()
            self.host.web.grab_focus()
        if self.ticket is not None:
            result["ticket"] = self.ticket
            self.ticket = None
        self.host.emit_ui(**result)
        return False

    def _run(self, operation, restore=False):
        def work():
            try:
                result = operation()
            except ContextError as exc:
                result = {"contextError": str(exc)}
            except (
                OSError,
                ValueError,
                TypeError,
                AttributeError,
                RuntimeError,
                ImportError,
                subprocess.SubprocessError,
            ):
                result = {"contextError": "Could not read the selected context."}
            if result is None:
                return
            self._idle(self._finish, result, restore)

        threading.Thread(target=work, daemon=True).start()

    def request(self, kind, ticket=None, *, record=False):
        if self.closed.is_set():
            return
        if self.busy:
            self.host.emit_ui(contextError="Finish the current context request first.")
            return
        if kind not in self.capabilities():
            self.host.emit_ui(contextError="This context source is unavailable.")
            return
        if kind == "dictation" and not record:
            self.host.emit_ui(
                voicePrompt="Hex" if shutil.which("hex") else "Superwhisper",
                ticket=ticket,
            )
            return
        self.ticket = ticket
        self.busy = True
        if kind in ("selection", "clipboard"):
            self._clipboard(kind)
        elif kind in ("file", "folder", "git"):
            self._pick(kind)
        elif kind == "screenshot":
            self.host.window.set_visible(False)
            self._run(lambda: _screenshot(self.closed), restore=True)
        elif kind == "dictation":
            if not shutil.which("hex") and shutil.which("superwhisper"):
                self._start_voice()
            else:
                self._run(self._start_dictation)
        else:
            self._run(lambda: self._read_source(kind))

    def path(self, path, ticket=None):
        """Attach an explicitly supplied local launcher path for review."""
        if self.closed.is_set():
            return
        if self.busy:
            self.host.emit_ui(contextError="Finish the current context request first.")
            return
        self.ticket = ticket
        self.busy = True

        def read():
            selected = Path(path)
            if selected.is_dir():
                return _folder_context(selected)
            return _selected_file(selected)

        self._run(read)

    def _clipboard(self, kind):
        _, glib, _ = _gtk()
        clipboard = (
            self.host.window.get_primary_clipboard()
            if kind == "selection"
            else self.host.window.get_clipboard()
        )

        def complete(source, result):
            try:
                value = _text(source.read_text_finish(result) or "")
                if not value.strip():
                    raise ContextError("No text is available in this source.")
                self._finish({"context": {"name": kind.title(), "text": value}})
            except (glib.Error, ContextError):
                self._finish({"contextError": "No text is available in this source."})

        clipboard.read_text_async(None, complete)

    def _pick(self, kind):
        _, glib, gtk = _gtk()
        title = {
            "file": "Choose a file or image",
            "folder": "Choose a project folder",
            "git": "Choose a Git repository",
        }[kind]
        dialog = gtk.FileDialog(title=title)
        self.host.window.set_visible(False)

        def picked(dialog, result):
            try:
                file = (
                    dialog.open_finish(result)
                    if kind == "file"
                    else dialog.select_folder_finish(result)
                )
                path = file.get_path()
                if not path:
                    raise ContextError("Choose a local file or folder.")
            except (glib.Error, ContextError):
                self._finish({"contextError": "Selection cancelled."}, True)
                return
            function = {
                "file": _selected_file,
                "folder": _folder_context,
                "git": _git_context,
            }[kind]
            self._run(lambda: function(path), restore=True)

        if kind == "file":
            dialog.open(None, None, picked)
        else:
            dialog.select_folder(None, None, picked)

    def _read_source(self, kind):
        if kind == "terminal":
            value = getattr(self.host, "last_terminal", "")
            if not isinstance(value, str) or not value.strip():
                raise ContextError("No terminal output was supplied for this chat.")
            return {"context": {"name": "Terminal", "text": _text(value)}}
        if kind == "window":
            info = _window_info(self.target) if self.target else {}
            if not info or (info.get("pid"), info.get("class")) != self.target_identity:
                raise ContextError("The previous window is no longer available.")
            value = {key: info.get(key) for key in ("class", "title", "workspace")}
            return {
                "context": {
                    "name": "Previous window",
                    "text": _text(json.dumps(value, ensure_ascii=False)),
                }
            }
        if kind == "hyprland":
            values = {}
            fields = {
                "monitors": (
                    "name",
                    "width",
                    "height",
                    "scale",
                    "refreshRate",
                    "focused",
                ),
                "workspaces": ("id", "name", "monitor", "windows"),
            }
            for section, keys in fields.items():
                rows = json.loads(
                    _bounded_command(["hyprctl", "-j", section], limit=256_000)
                )
                values[section] = [
                    {key: row.get(key) for key in keys} for row in rows[:100]
                ]
            # Window titles, commands, and monitor serial numbers are excluded.
            value = json.dumps(values, ensure_ascii=False, indent=2)
            return {"context": {"name": "Hyprland", "text": _text(value)}}
        if kind == "omarchy":
            values = []
            for command in (["omarchy", "version"], ["omarchy", "theme", "current"]):
                values.append(_text(_bounded_command(command)).strip())
            return {
                "context": {
                    "name": "Omarchy",
                    "text": f"Version: {values[0]}\nTheme: {values[1]}",
                }
            }
        if kind == "logs":
            value = _bounded_command(
                ["journalctl", "--user", "-n", "80", "--no-pager", "-o", "short-iso"],
                limit=256_000,
            )
            return {"context": {"name": "User journal", "text": _text(value)}}
        raise ContextError("This context source is unavailable.")

    def _start_voice(self):
        # A private recording and transcribe without --insert never target the
        # current keyboard focus or read the user's previous dictation.
        folder = tempfile.TemporaryDirectory(
            prefix="pulse-voice-", dir=os.getenv("XDG_RUNTIME_DIR")
        )
        try:
            proc = subprocess.Popen(
                [
                    "setpriv",
                    "--pdeathsig",
                    "SIGINT",
                    "timeout",
                    "--signal=INT",
                    "--kill-after=2",
                    "120",
                    "pw-record",
                    "--rate=16000",
                    "--channels=1",
                    str(Path(folder.name) / "voice.wav"),
                ],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                start_new_session=True,
            )
        except OSError:
            folder.cleanup()
            self._finish({"contextError": "Microphone recording could not start."})
            return
        self.recorder = (proc, folder)
        self.host.emit_ui(recording=True)

    def end_voice(self, keep):
        if self.recorder is None:
            return
        proc, folder = self.recorder
        self.recorder = None
        if proc.poll() is None:
            try:
                os.killpg(proc.pid, signal.SIGINT)
                proc.wait(timeout=1)
            except ProcessLookupError:
                proc.wait()
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                proc.wait()
        if not keep:
            folder.cleanup()
            if not self.closed.is_set():
                self._finish({"recording": False})
            return
        self.host.emit_ui(recording=False)

        def transcribe():
            try:
                wav = Path(folder.name) / "voice.wav"
                if not wav.is_file() or wav.stat().st_size < 128:
                    raise ContextError(
                        "No recording was captured. Check the microphone and retry."
                    )
                try:
                    raw = _bounded_command(
                        ["superwhisper", "transcribe", str(wav)],
                        timeout=120,
                        cancel=self.closed,
                    )
                except ContextError as exc:
                    raise ContextError(
                        "Superwhisper could not transcribe the recording. Check your speech settings."
                    ) from exc
                try:
                    result = json.loads(raw)
                except ValueError:
                    result = _text(raw)
                if isinstance(result, dict):
                    result = next(
                        (
                            result[k]
                            for k in ("text", "transcript", "transcription", "result")
                            if isinstance(result.get(k), str)
                        ),
                        None,
                    )
                if not isinstance(result, str) or not result.strip():
                    raise ContextError("No speech was detected.")
                return {"dictation": _text(result).strip()}
            finally:
                folder.cleanup()

        self._run(transcribe)

    def _start_dictation(self):
        # Hex supports returning a transcript without pasting into another app.
        status = json.loads(_bounded_command(["hex", "status", "--json"], limit=16_000))
        if (status.get("capture") or {}).get("recording") not in (None, "none"):
            raise ContextError("Dictation is already in use.")
        _bounded_command(["hex", "dictation", "start"], limit=16_000)
        self.recording = True
        if self.closed.is_set():
            self.close()
            return
        self._idle(self._dictation_dialog)

    def _dictation_dialog(self):
        _, _, gtk = _gtk()
        try:
            self.dialog = dialog = gtk.MessageDialog(
                application=self.host.window.get_application(),
                modal=True,
                text="Recording dictation",
                secondary_text="Stop to review the transcript, or cancel to discard it.",
            )
            dialog.add_button("Cancel", gtk.ResponseType.CANCEL)
            dialog.add_button("Stop", gtk.ResponseType.OK)
            dialog.connect("response", self._dictation_response)
            # A regular dialog can sit beneath a layer-shell overlay.
            self.host.window.set_visible(False)
            dialog.present()
        except (TypeError, RuntimeError):
            self._run(self._discard_dictation, restore=True)
        return False

    def _discard_dictation(self):
        _bounded_command(["hex", "dictation", "stop", "--print"], limit=96_000)
        self.recording = False
        return {"contextError": "The dictation dialog could not be opened."}

    def _dictation_response(self, dialog, response):
        _, _, gtk = _gtk()
        dialog.destroy()
        self.dialog = None
        keep = response == gtk.ResponseType.OK

        def stop():
            raw = _bounded_command(
                ["hex", "dictation", "stop", "--print"], limit=96_000
            )
            self.recording = False
            value = _text(raw).strip()
            if keep and value:
                return {"dictation": value}
            return {
                "contextError": "Dictation cancelled."
                if not keep
                else "No speech was detected."
            }

        self._run(stop, restore=True)

    def close(self):
        """Stop a recording owned by this instance when the host shuts down."""
        self.closed.set()
        self.end_voice(False)
        # Drain an effect already in progress before returning to GTK.
        with self.paste_lock:
            pass
        if self.recording:
            self.recording = False
            try:
                _bounded_command(
                    ["hex", "dictation", "stop", "--print"], limit=96_000, timeout=3
                )
            except ContextError:
                pass

    def _paste_effect(self, effect, *args, **kwargs):
        with self.paste_lock:
            if self.closed.is_set():
                raise ContextError("Paste cancelled.")
            effect(*args, **kwargs)

    def paste(self, text):
        if self.busy:
            self.host.emit_ui(pasteError="Finish the current context request first.")
            return
        if (
            not isinstance(text, str)
            or not text
            or len(text) > TEXT_LIMIT
            or re.search(r"[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]", text)
        ):
            self.host.emit_ui(pasteError="The text cannot be pasted.")
            return
        target = self.target
        identity = self.target_identity
        if not target or not identity or not shutil.which("wtype"):
            self.host.emit_ui(pasteError="No previous window is available for paste.")
            return
        self.busy = True
        self.host.window.set_visible(False)

        def work():
            try:
                info = _window_info(target)
                if not info or (info.get("pid"), info.get("class")) != identity:
                    raise ContextError("The previous window has closed.")
                terminal = bool(TERMINAL.search(str(info.get("class", ""))))
                if terminal and any(char in text for char in "\r\n\t"):
                    raise ContextError(
                        "Choose a text editor for multiline or tabbed text."
                    )
                self._paste_effect(
                    _bounded_command,
                    ["hyprctl", "dispatch", "focuswindow", "address:" + target],
                    limit=1024,
                )
                time.sleep(0.1)
                active = _window_info()
                if (
                    _address(active) != target
                    or (active.get("pid"), active.get("class")) != identity
                ):
                    raise ContextError("The previous window could not be focused.")
                if shutil.which("wl-copy"):
                    # Use the application's paste handler to preserve formatting.
                    self._paste_effect(
                        subprocess.run,
                        ["wl-copy", "--type", "text/plain;charset=utf-8"],
                        input=text.encode(),
                        check=True,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                        timeout=8,
                    )
                    active = _window_info()
                    if (
                        _address(active) != target
                        or (active.get("pid"), active.get("class")) != identity
                    ):
                        raise ContextError("The previous window lost focus.")
                    keys = (
                        [
                            "wtype",
                            "-M",
                            "ctrl",
                            "-M",
                            "shift",
                            "-k",
                            "v",
                            "-m",
                            "shift",
                            "-m",
                            "ctrl",
                        ]
                        if terminal
                        else ["wtype", "-M", "ctrl", "-k", "v", "-m", "ctrl"]
                    )
                    self._paste_effect(
                        subprocess.run,
                        keys,
                        check=True,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                        timeout=8,
                    )
                else:
                    if any(char in text for char in "\r\n\t"):
                        raise ContextError("Install wl-copy to paste multiline text.")
                    self._paste_effect(
                        subprocess.run,
                        ["wtype", "-"],
                        input=text.encode(),
                        check=True,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                        timeout=30,
                    )
                self._idle(self._paste_done, None)
            except (
                ContextError,
                OSError,
                ValueError,
                TypeError,
                subprocess.SubprocessError,
            ) as exc:
                message = (
                    str(exc)
                    if isinstance(exc, ContextError)
                    else "Paste could not be completed."
                )
                self._idle(self._paste_done, message)

        threading.Thread(target=work, daemon=True).start()

    def _paste_done(self, error):
        self.busy = False
        if error:
            self.host.window.present()
            self.host.web.grab_focus()
            self.host.emit_ui(pasteError=error)
        return False
