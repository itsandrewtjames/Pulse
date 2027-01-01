"""Local launcher actions. Input is requested explicitly and stays in an editable draft."""

import base64
import json
import os
import re
import subprocess as sp
from pathlib import Path
from pulse_context import ContextError

ROUTES = {
    "actions": "Pulse Actions",
    "chats": "Search chats",
    "translate": "Translate text",
    "calculations": "Calculation history",
    "capture": "Capture and annotate",
    "packages": "Package search",
    "library": "Notes and snippets",
}
STATE = Path(os.environ.get("XDG_STATE_HOME") or Path.home() / ".local/state") / "pulse"
CONFIG = (
    Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
    / "pulse-launcher"
)
HISTORY = STATE / "chat/history.json"
CALC = CONFIG / "calculations.tsv"
OPT = CONFIG / "remember-calculations"
PROMPTS = {
    "Rewrite": "Rewrite for clarity while preserving meaning.",
    "Summarize": "Summarize the main points and next steps.",
    "Explain code": "Explain this code and point out likely mistakes.",
    "Fix spelling": "Fix spelling and punctuation only.",
    "Diagnose": "Explain the error and suggest a safe fix. Do not run commands.",
    "Translate": "Translate the following text into ",
}


def a(label, op, confirm=None, **data):
    return dict(label=label, op=op, data=data, confirm=confirm)


def field(key, label, value="", kind="text"):
    return dict(key=key, label=label, value=value, type=kind)


def selection(primary=False):
    args = ["wl-paste", "--no-newline", "--type", "text"]
    if primary:
        args.append("--primary")
    result = sp.run(args, capture_output=True, timeout=3)
    if result.returncode or not result.stdout:
        raise ValueError("No text available. Copy or select some text first.")
    if len(result.stdout) > 32000:
        raise ValueError("Select less than 32 KB of text.")
    return result.stdout.decode("utf8", "replace")


def transform(route, op, d):
    text = d.get("source", "")
    if op in ("selection", "clipboard"):
        text = selection(op == "selection")
    task = "Translate" if route == "translate" else d.get("task", "Rewrite")
    language = str(d.get("language") or "English").strip()[:80]
    if op == "draft":
        if not text.strip():
            raise ValueError("Add text to transform.")
        return {
            "chat": PROMPTS[task]
            + (language + "." if task == "Translate" else "")
            + "\n\n"
            + text
        }
    if op == "copy":
        return {"copy": text}
    fields = [field("source", "Text to review", text, "textarea")]
    if route != "translate":
        fields.append(
            dict(field("task", "Action", task, "select"), options=list(PROMPTS))
        )
    fields.append(field("language", "Target language for translation", language))
    return dict(
        title=ROUTES[route],
        fields=fields,
        note="Review the prompt in Quick Chat before sending. Use Ctrl+Shift+Enter there to paste the answer.",
        actions=[
            a("Draft in Quick Chat", "draft"),
            a("Use selection", "selection"),
            a("Use clipboard", "clipboard"),
            a("Copy", "copy"),
        ],
    )


def chats(op, d):
    q = str(d.get("q", "")).casefold().strip()
    rows = []
    for index, c in enumerate(
        json.loads(HISTORY.read_text()) if HISTORY.exists() else []
    ):
        if c.get("temporary"):
            continue
        identifier = str(c.get("id") or f"old-index:{index}")
        if op == "resume" and d.get("id") == identifier:
            return {"resume": identifier}
        title = c.get("title", "New chat")
        if (
            q
            and q not in title.casefold()
            and not any(
                q in str(m.get("content", "")).casefold() for m in c.get("messages", [])
            )
        ):
            continue
        rows.append(
            dict(
                title=title,
                subtitle=c.get("folder") or "",
                badge="Archived"
                if c.get("archived")
                else str(len(c.get("messages", []))) + " messages",
                action=a("Open", "resume", id=identifier),
            )
        )
    return dict(
        title=ROUTES["chats"],
        query="Search titles and messages…",
        rows=rows[:100],
        note="" if rows else "No matching local conversations.",
    )


def calculations(op, d):
    if CALC.is_symlink() or OPT.is_symlink():
        raise ValueError("Use regular files for calculation history.")
    if op == "on":
        CONFIG.mkdir(mode=0o700, parents=True, exist_ok=True)
        OPT.touch(mode=0o600)
    elif op == "off":
        OPT.unlink(missing_ok=True)
    elif op == "clear":
        CALC.unlink(missing_ok=True)
    elif op == "copy":
        return dict(copy=d["answer"])
    rows = []
    for line in CALC.read_text().splitlines() if CALC.is_file() else []:
        query, _, answer = line.partition("\t")
        if answer:
            rows.append(
                dict(
                    title=query,
                    subtitle=answer,
                    action=a("Copy", "copy", answer=answer),
                )
            )
    active = OPT.exists()
    return dict(
        title=ROUTES["calculations"],
        replace=op != "open",
        rows=rows,
        note="The last 100 results you explicitly copy from the calculator are kept locally."
        if active
        else "History is off. Enable to remember results you copy in Pulse.",
        actions=[
            a("Pause history", "off")
            if active
            else a(
                "Enable history",
                "on",
                "Store copied calculations as plain text on this computer?",
            ),
            a("Clear", "clear", "Delete saved calculations?"),
        ],
    )


def packages(op, d):
    if op == "review":
        package = d.get("package", "")
        if not re.fullmatch(r"[a-z0-9][a-z0-9@._+-]*", package):
            raise ValueError("Invalid package")
        command = "sudo pacman " + ("-R " if d.get("remove") else "-S ") + package
        return dict(terminal=command)
    q = str(d.get("q", "")).strip()
    if not q:
        return dict(
            title=ROUTES["packages"],
            query="Search official packages…",
            note="Enter a package name. Commands open in Pulse for review before you run them.",
        )
    if not re.fullmatch(r"[a-zA-Z0-9@._+-]{2,80}", q):
        raise ValueError("Enter two or more package name characters.")
    p = sp.run(
        ["pacman", "-Ss", "--", re.escape(q)],
        capture_output=True,
        text=True,
        timeout=10,
        env={**os.environ, "LC_ALL": "C"},
    )
    if p.returncode and p.stderr:
        raise ValueError(p.stderr[:300])
    rows = []
    for line in p.stdout.splitlines():
        if line.startswith(" "):
            if rows:
                rows[-1]["subtitle"] = line.strip()
        elif "/" in line:
            name = line.split()[0].split("/", 1)[1]
            installed = "[installed" in line
            rows.append(
                dict(
                    title=name,
                    badge="Installed" if installed else line.split()[0].split("/")[0],
                    action=a("Review", "review", package=name, remove=False),
                    actions=[a("Review removal", "review", package=name, remove=True)]
                    if installed
                    else [],
                )
            )
    return dict(
        title=ROUTES["packages"],
        query="Search official packages…",
        rows=rows[:150],
        note="" if rows else "No matches.",
    )


def library(op, d):
    q = str(d.get("q", "")).casefold().strip()
    rows = []
    for folder in ("notes", "snippets"):
        root = CONFIG / folder
        if root.is_symlink():
            continue
        for file in sorted(root.glob("*.md"))[:300]:
            if file.is_symlink() or not file.is_file() or file.stat().st_size > 256000:
                continue
            text = file.read_text(errors="replace")
            if (
                op == "read"
                and file.name == d.get("name")
                and folder == d.get("folder")
            ):
                return dict(title=file.stem, text=text[:32000])
            if not q or q in (file.stem + " " + text).casefold():
                rows.append(
                    dict(
                        title=file.stem,
                        badge=folder.title(),
                        action=a("Read", "read", name=file.name, folder=folder),
                    )
                )
    return dict(
        title=ROUTES["library"],
        query="Search local notes and snippets…",
        rows=rows,
        note=""
        if rows
        else "No matches. Save a response from Quick Chat to add it here.",
    )


def capture(op, d):
    if op == "region":
        return dict(capture=True)
    if op == "open":
        return dict(
            title=ROUTES["capture"],
            note="Capture a region with Omarchy, or open a saved image for text extraction or review in Quick Chat.",
            fields=[field("path", "Image path")],
            actions=[a("Capture region", "region"), a("Preview", "preview")],
        )
    from pulse_context import _image_file

    path = Path(str(d.get("path", ""))).expanduser()
    image = _image_file(path)["contextImage"]
    if op == "ask":
        return dict(imageChat=image)
    if op == "ocr":
        raw = base64.b64decode(image.split(",", 1)[1])
        p = sp.run(
            ["tesseract", "stdin", "stdout"], input=raw, capture_output=True, timeout=30
        )
        if p.returncode:
            raise ValueError("Could not read text. Check Tesseract and language data.")
        return dict(
            title="Text from image",
            text=p.stdout.decode("utf-8", "replace").strip()[:24000]
            or "No text found.",
        )
    return dict(
        title=path.name,
        image=image,
        actions=[
            a("Extract text", "ocr", path=str(path)),
            a("Ask Pulse", "ask", path=str(path)),
        ],
    )


def dispatch(route, op, data):
    try:
        if route in ("actions", "translate"):
            return transform(route, op, data)
        return {
            "chats": chats,
            "calculations": calculations,
            "library": library,
            "packages": packages,
            "capture": capture,
        }[route](op, data)
    except ContextError as e:
        raise ValueError(str(e)) from e
