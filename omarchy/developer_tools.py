"""Local developer tools for the Pulse graphical launcher."""

import base64
import datetime
import json
import os
import re
import selectors
import signal
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path

ROUTES = {
    "dev": "Developer Utilities",
    "git": "Git Projects",
    "github": "GitHub",
    "docker": "Docker",
    "ports": "Local Ports",
    "api": "API Client",
    "blood": "Blood Toolchain",
}
LIMIT = 100_000
STATE = Path(os.environ.get("XDG_STATE_HOME") or Path.home() / ".local/state") / "pulse/developer.json"
METHODS = ("GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS")


class ToolError(Exception):
    """A failure that can be displayed in the current view."""


def command(args, cwd=None, timeout=15):
    """Run a local command with bounded output and a deadline."""
    try:
        proc = subprocess.Popen(args, cwd=cwd, stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                start_new_session=True)
    except OSError as exc:
        raise ToolError(f"{args[0]} is unavailable.") from exc
    output = bytearray()
    deadline = time.monotonic() + timeout
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(proc.stdout, selectors.EVENT_READ)
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not selector.select(remaining):
                    raise ToolError(f"{args[0]} timed out.")
                chunk = os.read(proc.stdout.fileno(), min(65536, LIMIT + 1 - len(output)))
                if not chunk:
                    break
                output.extend(chunk)
                if len(output) > LIMIT:
                    raise ToolError(f"{args[0]} output exceeded the display limit.")
        try:
            status = proc.wait(timeout=max(0.01, deadline - time.monotonic()))
        except subprocess.TimeoutExpired as exc:
            raise ToolError(f"{args[0]} timed out.") from exc
        result = output.decode("utf-8", errors="replace")
        if status:
            raise ToolError(result.strip()[:4000] or f"{args[0]} failed ({status}).")
        return result
    finally:
        if proc.poll() is None:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        proc.wait()
        proc.stdout.close()


def field(key, label, value="", kind="text", options=None, placeholder=""):
    item = dict(key=key, label=label, value=value, type=kind)
    if options is not None:
        item["options"] = [dict(value=v, label=v) for v in options]
    if placeholder:
        item["placeholder"] = placeholder
    return item


def action(label, op, **kwargs):
    return dict(label=label, op=op, **kwargs)


def load_state():
    try:
        raw = json.loads(STATE.read_text())
    except FileNotFoundError:
        return {}
    except (ValueError, OSError) as exc:
        raise ToolError("Saved developer data could not be read.") from exc
    if not isinstance(raw, dict):
        raise ToolError("Saved developer data is invalid.")
    return raw


def save_state(state):
    STATE.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode="w", dir=STATE.parent, delete=False) as tmp:
        path = Path(tmp.name)
        try:
            json.dump(state, tmp, ensure_ascii=False)
            tmp.flush()
            os.replace(path, STATE)
        finally:
            path.unlink(missing_ok=True)


def project_path(value, kind="git"):
    if not isinstance(value, str) or not value.strip():
        raise ToolError("Choose a project folder.")
    try:
        path = Path(value).expanduser().resolve(strict=True)
    except (ValueError, OSError, RuntimeError) as exc:
        raise ToolError("The project folder is unavailable.") from exc
    if not path.is_dir():
        raise ToolError("Choose a project folder.")
    if kind == "blood" and not (path / "package.blood").is_file():
        raise ToolError("The folder must contain package.blood.")
    if kind == "git":
        # Porcelain paths always start at the worktree root, even when the
        # selected project folder is nested inside it.
        root = command(["git", "--no-optional-locks", "rev-parse", "--show-toplevel"], cwd=path)
        top = Path(root.removesuffix("\n"))
        if not top.is_absolute() or not top.is_dir():
            raise ToolError("Git did not return a valid worktree root.")
        return top.resolve(strict=True)
    return path


def project_view(kind, data):
    state = load_state()
    path = str(data.get("project") or "")
    rows = [
        dict(title=p, action=action("Open", "project", data={"project": p}))
        for p in state.get(kind + "Projects", []) if isinstance(p, str)
    ]
    return dict(title=ROUTES[kind], subtitle="Choose a local project.",
                fields=[field("project", "Project folder", path, placeholder="~/repos/project")],
                actions=[action("Open project", "project")], rows=rows)


def remember_project(kind, path):
    state = load_state()
    key = kind + "Projects"
    state[key] = [str(path)] + [p for p in state.get(key, []) if p != str(path)][:29]
    save_state(state)


def git(path, *args):
    return command(["git", "--no-pager", "--no-optional-locks", "--literal-pathspecs", *args], cwd=path)


def git_changes(path):
    raw = git(path, "status", "--porcelain=v1", "-z", "--no-renames", "--untracked-files=all")
    return [(entry[:2], entry[3:]) for entry in raw.split("\0") if len(entry) >= 4]


def git_status(path):
    changes = git_changes(path)
    rows = []
    for status, name in changes:
        actions = []
        if status[1] != " " or status == "??":
            actions.append(action("Stage", "stage", data={"file": name, "project": str(path)}, confirm="Stage this file?"))
        if status[0] not in (" ", "?"):
            actions.append(action("Unstage", "unstage", data={"file": name, "project": str(path)}, confirm="Unstage this file?"))
        rows.append(dict(title=name, badge=status, actions=actions))
    return dict(title="Git Status", subtitle=str(path), rows=rows,
                note="No changes." if not rows else "",
                actions=[action("Refresh", "status", data={"project": str(path)})])


def git_view(op, data):
    if op == "open":
        return project_view("git", data)
    path = project_path(data.get("project"))
    if op == "project":
        remember_project("git", path)
    if op in ("stage", "unstage"):
        name = str(data.get("file") or "")
        changes = dict((name, status) for status, name in git_changes(path))
        if name not in changes:
            raise ToolError("Select a changed file.")
        if op == "stage":
            if changes[name][1] == " ":
                raise ToolError("This file has no unstaged changes.")
            git(path, "add", "--", name)
        else:
            if changes[name][0] in (" ", "?"):
                raise ToolError("This file has no staged changes.")
            git(path, "reset", "--quiet", "HEAD", "--", name)
        return git_status(path)
    elif op == "status":
        return git_status(path)
    elif op == "editor":
        editor = data.get("editor")
        if editor not in ("code", "zed", "cursor"):
            raise ToolError("Choose an available graphical editor.")
        try:
            subprocess.Popen([editor, "--", str(path)], stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                             start_new_session=True)
        except OSError as exc:
            raise ToolError(f"{editor} is unavailable.") from exc
    elif op == "branch-create":
        name = str(data.get("branch") or "")
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._/-]{0,199}", name):
            raise ToolError("Enter a valid branch name.")
        git(path, "check-ref-format", "--branch", name)
        git(path, "branch", "--", name)
    elif op == "commit":
        message = str(data.get("message") or "").strip()
        if not message or len(message) > 4000:
            raise ToolError("Enter a commit message of at most 4,000 characters.")
        git(path, "commit", "-m", message)
    elif op == "worktree-create":
        name = str(data.get("branch") or "")
        destination = str(data.get("destination") or "").strip()
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._/-]{0,199}", name):
            raise ToolError("Enter a valid new branch name.")
        if not destination or not Path(destination).expanduser().is_absolute():
            raise ToolError("Enter an absolute path for the new worktree.")
        git(path, "check-ref-format", "--branch", name)
        git(path, "worktree", "add", "-b", name, str(Path(destination).expanduser()))
    elif op in ("diff", "staged", "history", "branches", "worktrees"):
        args = {
            "diff": ("diff", "--no-ext-diff", "--no-textconv"),
            "staged": ("diff", "--cached", "--no-ext-diff", "--no-textconv"),
            "history": ("log", "-20", "--oneline", "--decorate"),
            "branches": ("branch", "--list", "-v"),
            "worktrees": ("worktree", "list", "--porcelain"),
        }[op]
        return dict(title=op.title(), subtitle=str(path), text=git(path, *args) or "No entries.")
    elif op != "project":
        raise ToolError("Unknown Git operation.")
    return dict(title="Git Project", subtitle=str(path),
                fields=[field("project", "Project folder", str(path)),
                        field("branch", "New branch name"),
                        field("destination", "New worktree path"),
                        field("message", "Commit staged changes", kind="textarea"),
                        field("editor", "Editor", "code", "select", ("code", "zed", "cursor"))],
                actions=[
                    *(action(x.title(), x) for x in ("status", "diff", "staged", "history", "branches", "worktrees")),
                    action("Create branch", "branch-create", confirm="Create this branch?"),
                    action("Create worktree", "worktree-create", confirm="Create this worktree and branch?"),
                    action("Commit", "commit", confirm="Commit the currently staged changes?"),
                    action("Open editor", "editor"),
                    action("Choose project", "choose"),
                ])


def github_view(op, data):
    repo = str(data.get("repo") or "").strip()
    if op == "open":
        return dict(title="GitHub", subtitle="Read issues, pull requests, reviews and notifications.",
                    fields=[field("repo", "Repository", repo, placeholder="owner/repository"),
                            field("number", "Issue or pull request number")],
                    actions=[action("Issues", "issues"), action("Pull requests", "prs"),
                             action("Review pull request", "review"), action("Issue details", "issue"),
                             action("Notifications", "notifications")])
    if op == "notifications":
        raw = command(["gh", "api", "--method", "GET", "notifications"])
        items = json.loads(raw)
        return dict(title="GitHub Notifications", text=json.dumps(items, indent=2, ensure_ascii=False) if items else "No notifications.")
    if not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repo) or any(p in (".", "..") for p in repo.split("/")):
        raise ToolError("Enter a repository as owner/name.")
    if op in ("issues", "prs"):
        args = (["issue", "list", "--limit", "50", "--json", "number,title,state,url"] if op == "issues"
                else ["pr", "list", "--limit", "50", "--json", "number,title,state,url"])
        entries = json.loads(command(["gh", *args, "--repo", repo]))
        return dict(title="Issues" if op == "issues" else "Pull Requests", subtitle=repo,
                    rows=[dict(title=f"#{e['number']} {e['title']}", subtitle=e["state"],
                               action=action("Open", "issue" if op == "issues" else "review",
                                             data={"repo": repo, "number": str(e["number"])}))
                          for e in entries], note="No entries." if not entries else "")
    if op in ("review", "issue", "review-comments"):
        number = str(data.get("number") or "")
        if not re.fullmatch(r"[1-9][0-9]{0,9}", number):
            raise ToolError("Enter a valid number.")
        if op == "review-comments":
            raw = command(["gh", "api", "--method", "GET", f"repos/{repo}/pulls/{number}/comments"])
            return dict(title="Review Comments", subtitle=f"{repo} #{number}",
                        text=json.dumps(json.loads(raw), indent=2, ensure_ascii=False))
        args = (["pr", "view", number, "--json", "title,body,state,url,reviews,comments,reviewDecision"]
                if op == "review" else ["issue", "view", number, "--json", "title,body,state,url,comments"])
        result = json.loads(command(["gh", *args, "--repo", repo]))
        view = dict(title=result.get("title", "GitHub"), subtitle=f"{repo} #{number}",
                    text=json.dumps(result, indent=2, ensure_ascii=False))
        if op == "review":
            view["actions"] = [action("Inline review comments", "review-comments",
                                      data={"repo": repo, "number": number})]
        return view
    raise ToolError("Unknown GitHub operation.")


def docker_view(op, data):
    if op == "open":
        raw = command(["docker", "ps", "-a", "--format", "{{json .}}"])
        entries = [json.loads(line) for line in raw.splitlines() if line.strip()]
        return dict(title="Docker Containers", note="No containers." if not entries else "",
                    rows=[dict(title=e.get("Names", ""), subtitle=e.get("Image", ""),
                               badge=e.get("Status", ""), action=action("Open", "container", data={"id": e["ID"]}))
                          for e in entries if re.fullmatch(r"[0-9a-f]{12,64}", e.get("ID", ""))],
                    actions=[action("Refresh", "open")])
    ident = str(data.get("id") or "")
    if not re.fullmatch(r"[0-9a-f]{12,64}", ident):
        raise ToolError("Select a container.")
    if op == "logs":
        return dict(title="Container Logs", subtitle=ident, text=command(["docker", "logs", "--tail", "200", ident]) or "No logs.")
    if op in ("start", "stop", "restart"):
        command(["docker", op, ident], timeout=60)
    elif op != "container":
        raise ToolError("Unknown Docker operation.")
    return dict(title="Container", subtitle=ident, actions=[
        action("View logs", "logs", data={"id": ident}),
        *(action(opname.title(), opname, data={"id": ident}, confirm=f"{opname.title()} this container?") for opname in ("start", "stop", "restart")),
        action("Refresh containers", "open"),
    ])


def ports_view(op, data):
    if op != "open":
        raise ToolError("Unknown port operation.")
    return dict(title="Local Ports", subtitle="Listening TCP and UDP sockets",
                text=command(["ss", "-lntup"]) or "No listening sockets.",
                actions=[action("Refresh", "open")])


def regex_matches(pattern, value):
    if len(pattern) > 1000 or len(value) > 20000:
        raise ToolError("Use a pattern under 1,000 characters and text under 20,000 characters.")
    script = (
        "import json,re,sys; p,t=json.load(sys.stdin); "
        "print(json.dumps([{'match':m.group(),'groups':m.groups(),'span':m.span()} "
        "for _,m in zip(range(100),re.finditer(p,t))]))"
    )
    try:
        result = subprocess.run([sys.executable, "-I", "-c", script],
                                input=json.dumps([pattern, value]), capture_output=True,
                                text=True, timeout=2, check=False)
    except subprocess.TimeoutExpired as exc:
        raise ToolError("The regular expression timed out.") from exc
    if result.returncode:
        raise ToolError("Invalid regular expression.")
    return json.loads(result.stdout)


def convert(operation, value, pattern=""):
    if len(value) > LIMIT:
        raise ToolError("Input exceeds the display limit.")
    try:
        if operation == "Format JSON":
            return json.dumps(json.loads(value), indent=2, ensure_ascii=False)
        if operation == "Minify JSON":
            return json.dumps(json.loads(value), separators=(",", ":"), ensure_ascii=False)
        if operation == "Regex matches":
            return json.dumps(regex_matches(pattern, value), indent=2, ensure_ascii=False)
        if operation == "Base64 encode":
            return base64.b64encode(value.encode()).decode()
        if operation == "Base64 decode":
            return base64.b64decode(value, validate=True).decode()
        if operation == "URL encode":
            return urllib.parse.quote(value, safe="")
        if operation == "URL decode":
            return urllib.parse.unquote(value)
        if operation == "Timestamp":
            text = value.strip()
            if re.fullmatch(r"-?\d+(?:\.\d+)?", text):
                number = float(text)
                if abs(number) >= 100_000_000_000:
                    number /= 1000
                return datetime.datetime.fromtimestamp(number, datetime.timezone.utc).isoformat()
            date = datetime.datetime.fromisoformat(text.replace("Z", "+00:00"))
            if date.tzinfo is None:
                date = date.replace(tzinfo=datetime.timezone.utc)
            return str(int(date.timestamp()))
        if operation == "UUID":
            return str(uuid.uuid4())
    except (ValueError, OverflowError, OSError, UnicodeError) as exc:
        raise ToolError("The input is invalid for this operation.") from exc
    raise ToolError("Unknown utility.")


UTILITIES = ("Format JSON", "Minify JSON", "Regex matches", "Base64 encode",
             "Base64 decode", "URL encode", "URL decode", "Timestamp", "UUID")


def dev_view(op, data):
    operation = str(data.get("utility") or UTILITIES[0])
    value = str(data.get("value") or "")
    pattern = str(data.get("pattern") or "")
    view = dict(title="Developer Utilities",
                fields=[field("utility", "Utility", operation, "select", UTILITIES),
                        field("pattern", "Regular expression", pattern),
                        field("value", "Input", value, "textarea")],
                actions=[action("Run utility", "run")])
    if op == "run":
        view["text"] = convert(operation, value, pattern)
    elif op != "open":
        raise ToolError("Unknown utility operation.")
    return view


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def request_parts(data):
    method = str(data.get("method") or "GET").upper()
    url = str(data.get("url") or "").strip()
    if method not in METHODS:
        raise ToolError("Choose a supported HTTP method.")
    try:
        parsed = urllib.parse.urlsplit(url)
        _ = parsed.port
    except ValueError as exc:
        raise ToolError("Enter a valid HTTP or HTTPS URL.") from exc
    if (parsed.scheme not in ("http", "https") or not parsed.hostname or
            parsed.username is not None or parsed.password is not None or
            any(c.isspace() or ord(c) < 32 for c in url)):
        raise ToolError("Enter an HTTP or HTTPS URL without credentials.")
    raw_headers = str(data.get("headers") or "{}")
    body = str(data.get("body") or "")
    if len(raw_headers) + len(body) + len(url) > LIMIT:
        raise ToolError("The request exceeds the size limit.")
    try:
        headers = json.loads(raw_headers)
    except ValueError as exc:
        raise ToolError("Headers must be a JSON object.") from exc
    if not isinstance(headers, dict) or any(
        not isinstance(k, str) or not isinstance(v, str) or
        not re.fullmatch(r"[!#$%&'*+.^_`|~0-9A-Za-z-]+", k) or
        "\r" in v or "\n" in v for k, v in headers.items()
    ):
        raise ToolError("Headers must contain valid names and text values.")
    return method, url, headers, body


def send_request(data):
    method, url, headers, body = request_parts(data)
    req = urllib.request.Request(url, data=body.encode() if body else None,
                                 headers=headers, method=method)
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    try:
        try:
            response = opener.open(req, timeout=10)
        except urllib.error.HTTPError as exc:
            response = exc
        with response:
            content = response.read(LIMIT + 1)
            status = response.status
            headers = str(response.headers)
    except (OSError, ValueError, urllib.error.URLError) as exc:
        raise ToolError(f"Request failed: {exc}") from exc
    suffix = "\n[Response truncated]" if len(content) > LIMIT else ""
    return f"HTTP {status}\n{headers}\n{content[:LIMIT].decode('utf-8', errors='replace')}{suffix}"


def api_view(op, data):
    state = load_state()
    saved = state.get("requests", {})
    if not isinstance(saved, dict):
        raise ToolError("Saved requests are invalid.")
    if op == "load":
        name = str(data.get("name") or "")
        if name not in saved or not isinstance(saved[name], dict):
            raise ToolError("Saved request not found.")
        data = {**saved[name], "name": name}
    if op == "save":
        method, url, headers, body = request_parts(data)
        name = str(data.get("name") or "").strip()
        if not name or len(name) > 100:
            raise ToolError("Enter a request name of at most 100 characters.")
        if any(k.lower() in ("authorization", "proxy-authorization", "cookie", "x-api-key") for k in headers):
            raise ToolError("Remove credential headers before saving a request.")
        if len(saved) >= 100 and name not in saved:
            raise ToolError("The saved request limit is 100.")
        saved[name] = dict(method=method, url=url, headers=json.dumps(headers), body=body)
        state["requests"] = saved
        save_state(state)
    elif op == "delete":
        name = str(data.get("name") or "")
        if name not in saved:
            raise ToolError("Saved request not found.")
        del saved[name]
        state["requests"] = saved
        save_state(state)
    elif op not in ("open", "load", "send"):
        raise ToolError("Unknown API operation.")
    view = dict(title="API Client", subtitle="Requests run only when you select Send.",
                fields=[field("name", "Request name", str(data.get("name") or "")),
                        field("method", "Method", str(data.get("method") or "GET"), "select", METHODS),
                        field("url", "URL", str(data.get("url") or ""), placeholder="http://localhost:8080"),
                        field("headers", "Headers as JSON", str(data.get("headers") or "{}"), "textarea"),
                        field("body", "Request body", str(data.get("body") or ""), "textarea")],
                actions=[action("Send request", "send", confirm="Send this HTTP request?"),
                         action("Save request", "save", confirm="Save this request locally? Its URL and body are stored in plain text.")],
                rows=[dict(title=name, subtitle=str(req.get("method", "")),
                           action=action("Load", "load", data={"name": name}),
                           actions=[action("Delete", "delete", data={"name": name}, confirm="Delete this saved request?")])
                      for name, req in saved.items() if isinstance(req, dict)])
    if op == "send":
        view["text"] = send_request(data)
    if op == "save":
        view["note"] = "Request saved."
    if op == "delete":
        view["note"] = "Saved request deleted."
    return view


def blood_view(op, data):
    if op == "open":
        return project_view("blood", data)
    if op == "choose":
        return project_view("blood", {})
    if op == "version":
        return dict(title="Blood Toolchain", text=command(["blood", "--version"]))
    path = project_path(data.get("project"), "blood")
    if op == "project":
        remember_project("blood", path)
    elif op in ("check", "build", "test"):
        output = command(["blood", op], cwd=path, timeout=180)
        return dict(title=f"Blood {op}", subtitle=str(path), text=output or "Completed.")
    elif op != "project":
        raise ToolError("Unknown Blood operation.")
    try:
        with (path / "package.blood").open(errors="replace") as manifest:
            contents = manifest.read(16000)
    except OSError as exc:
        raise ToolError("Could not read the project manifest.") from exc
    return dict(title="Blood Project", subtitle=str(path), text=contents,
                fields=[field("project", "Project folder", str(path))],
                actions=[*(action(opname.title(), opname,
                                  confirm=f"Run blood {opname} in this project? It may write build files or access dependencies.")
                           for opname in ("check", "build", "test")),
                         action("Toolchain version", "version"), action("Choose project", "choose")])


def dispatch(route, op, data):
    handlers = {"dev": dev_view, "git": git_view, "github": github_view,
                "docker": docker_view, "ports": ports_view, "api": api_view, "blood": blood_view}
    if route not in handlers:
        return dict(title="Developer Tools", error="Unknown developer tool.")
    try:
        if not isinstance(data, dict):
            raise ToolError("Invalid request.")
        if route == "git" and op == "choose":
            return project_view("git", {})
        return handlers[route](op, data)
    except (ToolError, OSError, ValueError, KeyError, TypeError) as exc:
        return dict(title=ROUTES[route], error=str(exc)[:4000],
                    actions=[action("Return to tool", "open")])
