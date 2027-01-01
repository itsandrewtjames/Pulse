"""Pulse-only preferences and explicit, reviewable launcher drafts."""

import json
import os
import tempfile
from urllib.parse import urlsplit

PROMPTS = [
    (
        "Fix Spelling",
        "Correct spelling and grammar. Return only the corrected text.",
        "selection",
    ),
    (
        "Rewrite in My Voice",
        "Rewrite this in my voice. Preserve my phrasing and tone, and use any style notes I provided. Return only the rewrite.",
        "selection",
    ),
    (
        "Shorten",
        "Make this concise without losing specifics. Return only the shorter version.",
        "selection",
    ),
    ("Summarize", "Summarize the key points, decisions and next steps.", "selection"),
    (
        "Translate",
        "Translate this, preserving formatting and tone. Target language: ",
        "selection",
    ),
    (
        "Explain Code",
        "Explain how this code works and flag any edge cases.",
        "selection",
    ),
    (
        "Explain Terminal",
        "What happened here? Explain the output and suggest a safe next step.",
        "terminal",
    ),
    (
        "Generate Shell Command",
        "Suggest a command for Omarchy. Explain its effects and risks. My task is ",
        "",
    ),
    (
        "Diagnose Crash",
        "Identify the likely failure, evidence and safe diagnostic steps. Distinguish guesses from confirmed facts.",
        "logs",
    ),
    (
        "Explain Screenshot",
        "Explain what is happening in this screenshot and suggest next steps.",
        "screenshot",
    ),
    (
        "Commit Message",
        "Draft a concise Conventional Commit message based on these changes. Flag missing details.",
        "git",
    ),
]
BUILTINS = [dict(name=n, prompt=p, context=c) for n, p, c in PROMPTS]


def load(path):
    try:
        prefs = json.loads(path.read_text())
        if not isinstance(prefs, dict):
            return {}
        return prefs
    except (FileNotFoundError, ValueError):
        return {}


def save(path, prefs):
    clean = {k: v for k, v in prefs.items() if k != "builtins"}
    payload = json.dumps(clean, ensure_ascii=False)
    if len(payload) > 512000:
        raise ValueError("Settings too large")
    with tempfile.NamedTemporaryFile(dir=path.parent, mode="w", delete=False) as f:
        try:
            f.write(payload)
            f.flush()
            os.replace(f.name, path)
        finally:
            if os.path.exists(f.name):
                os.unlink(f.name)
    return clean


def memory(prefs, temporary):
    if temporary or prefs.get("memoryEnabled") is not True:
        return ""
    return "\n".join(v for v in prefs.get("memory", []) if isinstance(v, str))[:24000]


def allowed_link(url):
    parts = urlsplit(url)
    return (
        parts.scheme == "https"
        and bool(parts.hostname)
        and parts.username is None
        and not any(c.isspace() or c == "\\" for c in url)
    )


def compose(host, route, text, ticket=None):
    if route == "prompt" and text != "Quick Chat":
        items = BUILTINS + host.prefs.get("commands", [])
        cmd = next((c for c in items if c["name"] == text), None)
        if cmd is None:
            host.emit_ui(contextError="Command not found. Check your saved commands.")
            return
        prompt = cmd["prompt"]
        host.emit_ui(
            compose=dict(
                inline=ticket is not None,
                ticket=ticket,
                contextKind="selection"
                if "{selection}" in prompt
                else cmd.get("context"),
                text=prompt.replace("{selection}", "[attached selection]"),
                command=text,
                model=cmd.get("model", ""),
                paste=cmd.get("output") == "paste",
            )
        )
    elif route == "image":
        host.emit_ui(compose={"text": "", "image": "data:image/png;base64," + text})
    elif route == "path":
        from pathlib import Path

        if "\n" in text:
            host.emit_ui(
                compose={"text": "", "context": {"name": "File paths", "text": text}}
            )
        else:
            import uuid

            marker = uuid.uuid4().hex
            host.emit_ui(compose={"text": "", "ticket": marker})
            host.context.path(Path(text), marker)
    elif route in ("terminal", "clipboard", "snippet", "note", "command"):
        if route == "terminal":
            host.last_terminal = text
        if not text.strip():
            host.emit_ui(
                contextError="No output to attach. Try again when the command finishes."
            )
            return
        host.emit_ui(
            compose={
                "text": PROMPTS[6][1] if route == "terminal" else "",
                "context": {
                    "name": "Terminal output" if route == "terminal" else route.title(),
                    "text": text,
                },
            }
        )
    else:
        host.emit_ui(compose={"text": text if route == "ask" else ""})
