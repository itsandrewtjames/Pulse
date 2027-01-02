"""Pulse tools use the existing isolated WebKit bridge and Omarchy palette."""

import json
import base64
from urllib.parse import urlsplit
import os
import subprocess as sp
import sys
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
from chat import Overlay, GLib, Gio, BINARY, read_theme
import desktop_tools, flow_tools, developer_tools, ai_tools, productivity, research_tools

MODULES = (
    desktop_tools,
    flow_tools,
    developer_tools,
    ai_tools,
    productivity,
    research_tools,
)
ROUTES = {r: m for m in MODULES for r in m.ROUTES}
GROUPS = (
    "Desktop",
    "Workspace",
    "Developer",
    "Intelligence",
    "Productivity",
    "Research",
)


def home():
    rows = []
    for group, module in zip(GROUPS, MODULES):
        for route, title in module.ROUTES.items():
            rows.append(dict(title=title, badge=group, action=dict(route=route)))
    return dict(title="All tools", rows=rows)


def load(route, op, data):
    if route == "home":
        return home()
    module = ROUTES.get(route)
    if not module:
        raise ValueError("This tool is unavailable. Open All tools to continue.")
    return module.dispatch(route, op, data)


class Suite(Overlay):
    mode = "tools"
    page = "suite.html"

    def __init__(self, route):
        super().__init__()
        self.route = route
        self.busy = False
        self.previews = ThreadPoolExecutor(max_workers=2)
        self.set_flags(Gio.ApplicationFlags.NON_UNIQUE)

    def do_activate(self):
        super().do_activate()
        rect = self.window.get_display().get_monitors().get_item(0).get_geometry()
        self.window.set_default_size(
            min(900, rect.width - 16), min(640, rect.height - 16)
        )

    def handoff(self, kind, text):
        if kind == "terminal":
            if not text or any(c in text for c in "\r\n\x00"):
                raise ValueError("Invalid command")
            sp.Popen([str(BINARY), "search", "> " + text], start_new_session=True)
        else:
            route = {"resume": "resume", "imageChat": "image"}.get(kind, "ask")
            if route != "image" and len(text.encode()) > 64000:
                raise ValueError(
                    "Select a smaller result to send to Quick Chat (64 KB maximum)."
                )
            proc = sp.Popen(
                [sys.executable, "-I", str(ROOT / "chat.py"), "compose", route],
                stdin=sp.PIPE,
                start_new_session=True,
            )
            threading.Thread(
                target=proc.communicate,
                args=(
                    base64.b64decode(text.split(",", 1)[1])
                    if route == "image"
                    else text.encode(),
                ),
                daemon=False,
            ).start()
        self.quit()

    def finish(self, d, v):
        self.busy = False
        payload = dict(id=d["id"], route=d["route"], replace=d.get("replace", False))
        try:
            if "terminal" in v:
                self.handoff("terminal", v["terminal"])
            elif d["route"] == "links" and "url" in v:
                url = urlsplit(v["url"])
                if (
                    url.scheme != "https"
                    or not url.hostname
                    or url.username
                    or url.password
                ):
                    raise ValueError(
                        "Only HTTPS links without embedded credentials can open."
                    )
                Gio.AppInfo.launch_default_for_uri(url.geturl(), None)
                self.quit()
            elif "capture" in v:
                self.window.set_visible(False)
                sp.Popen(
                    ["omarchy-capture-screenshot", "region"], start_new_session=True
                )
                self.quit()
            elif "imageChat" in v:
                self.handoff("imageChat", v["imageChat"])
            elif "resume" in v:
                self.handoff("resume", v["resume"])
            elif "chat" in v:
                self.handoff("chat", v["chat"])
            elif "copy" in v:
                self.window.get_clipboard().set(v["copy"])
                self.emit_ui(**payload, notice="Copied")
            elif "error" in v and len(v) == 1:
                self.emit_ui(**payload, error=v["error"])
            else:
                self.emit_ui(**payload, view=v, error=v.get("error"))
        except (OSError, ValueError) as exc:
            self.window.present()
            self.emit_ui(**payload, error=str(exc))
        return False

    def handle(self, manager, value):
        d = json.loads(value.to_string())
        a = d["action"]
        if a == "ready":
            self.ready = True
            self.emit_ui(theme=read_theme(), start=self.route)
        elif a == "hide":
            self.quit()
        elif a == "chat":
            try:
                self.handoff("chat", d["text"])
            except (ValueError, OSError) as exc:
                self.emit_ui(error=str(exc))
        elif a == "copy":
            self.window.get_clipboard().set(d["text"])
            self.emit_ui(notice="Copied")
        elif a == "preview":
            key = d["key"]

            def preview():
                try:
                    image = desktop_tools.background_preview(key)
                except Exception:
                    image = ""
                GLib.idle_add(lambda: self.emit_ui(preview=key, generation=d["generation"], image=image))

            self.previews.submit(preview)
        elif a == "run" and not self.busy:
            self.busy = True

            def work():
                try:
                    v = load(d["route"], d["op"], d["data"])
                    if not isinstance(v, dict):
                        raise ValueError("This tool returned no result.")
                    json.dumps(v)
                except (ValueError, OSError, RuntimeError) as exc:
                    v = {"error": str(exc)[:500]}
                except sp.TimeoutExpired:
                    v = {"error": "Timed out. Check the service and retry."}
                except Exception as exc:
                    v = {
                        "error": f"Could not complete this action ({type(exc).__name__}). Refresh and try again."
                    }
                GLib.idle_add(self.finish, d, v)

            threading.Thread(target=work, daemon=True).start()


if __name__ == "__main__":
    os.umask(0o077)
    Suite(sys.argv[1] if len(sys.argv) > 1 else "home").run([])
