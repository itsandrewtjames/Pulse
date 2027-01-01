import json
import tempfile
import unittest
import uuid
from pathlib import Path
from unittest.mock import MagicMock, patch

import developer_tools as tools


class DeveloperToolsTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.state = patch.object(tools, "STATE", self.root / "state" / "developer.json")
        self.state.start()
        self.addCleanup(self.state.stop)
        self.command = patch.object(tools, "command", side_effect=AssertionError("Unexpected command"))
        self.command.start()
        self.addCleanup(self.command.stop)
        self.process = patch.object(tools.subprocess, "Popen", side_effect=AssertionError("Unexpected process"))
        self.process.start()
        self.addCleanup(self.process.stop)
        self.network = patch.object(tools.urllib.request, "build_opener", side_effect=AssertionError("Unexpected network"))
        self.network.start()
        self.addCleanup(self.network.stop)

    def test_routes_open_without_writing_or_sending(self):
        for route in ("dev", "git", "github", "api", "blood"):
            with self.subTest(route=route):
                self.assertIn("title", tools.dispatch(route, "open", {}))
        self.assertFalse(tools.STATE.exists())
        self.assertIn("error", tools.dispatch("unknown", "open", {}))

    def test_utilities(self):
        self.assertEqual(tools.convert("Format JSON", '{"x":1}'), '{\n  "x": 1\n}')
        self.assertEqual(tools.convert("Minify JSON", '{"x": 1}'), '{"x":1}')
        self.assertEqual(tools.convert("Base64 encode", "Hello"), "SGVsbG8=")
        self.assertEqual(tools.convert("Base64 decode", "SGVsbG8="), "Hello")
        self.assertEqual(tools.convert("URL decode", tools.convert("URL encode", "a b/é")), "a b/é")
        self.assertEqual(tools.convert("Timestamp", "0"), "1970-01-01T00:00:00+00:00")
        self.assertEqual(tools.convert("Timestamp", "1970-01-01T00:00:00Z"), "0")
        self.assertEqual(uuid.UUID(tools.convert("UUID", "")).version, 4)
        with patch.object(tools, "regex_matches", return_value=[{"match": "abc"}]) as matches:
            result = tools.dispatch("dev", "run", {"utility": "Regex matches", "pattern": "a.*", "value": "abc"})
            self.assertEqual(json.loads(result["text"]), [{"match": "abc"}])
            matches.assert_called_once_with("a.*", "abc")
        for utility, value in (("Format JSON", "{"), ("Base64 decode", "%%%"), ("Timestamp", "bad")):
            self.assertIn("error", tools.dispatch("dev", "run", {"utility": utility, "value": value}))

    def test_regex_timeout_and_invalid_pattern_are_reported(self):
        with patch.object(tools.subprocess, "run", side_effect=tools.subprocess.TimeoutExpired("python", 2)):
            with self.assertRaisesRegex(tools.ToolError, "timed out"):
                tools.regex_matches("(a+)+$", "a")
        with patch.object(tools.subprocess, "run", return_value=MagicMock(returncode=1)):
            with self.assertRaisesRegex(tools.ToolError, "Invalid"):
                tools.regex_matches("[", "a")

    def test_git_project_and_status_preserve_project_in_row_actions(self):
        project = str(self.root)
        def git_command(args, cwd=None, timeout=15):
            self.assertEqual(cwd, self.root)
            if "rev-parse" in args:
                return project
            if "status" in args:
                return " M file name\0A  staged\0?? new\0"
            return ""
        with patch.object(tools, "command", side_effect=git_command) as command:
            view = tools.dispatch("git", "project", {"project": project})
            self.assertEqual(view["title"], "Git Project")
            self.assertEqual(tools.load_state()["gitProjects"], [project])
            status = tools.dispatch("git", "status", {"project": project})
            self.assertEqual([r["title"] for r in status["rows"]], ["file name", "staged", "new"])
            stage = status["rows"][0]["actions"][0]
            self.assertEqual(stage["data"], {"file": "file name", "project": project})
            tools.dispatch("git", stage["op"], stage["data"])
            self.assertIn(["git", "--no-pager", "--no-optional-locks", "--literal-pathspecs", "add", "--", "file name"],
                          [call.args[0] for call in command.call_args_list])
            self.assertIn("error", tools.dispatch("git", "stage", {"project": project, "file": "../other"}))

    def test_git_uses_worktree_root_for_porcelain_paths(self):
        subdir = self.root / "src"
        subdir.mkdir()
        def git(args, cwd=None):
            if "rev-parse" in args:
                self.assertEqual(cwd, subdir)
                return str(self.root) + "\n"
            self.assertEqual(cwd, self.root)
            if "status" in args:
                self.assertIn("--untracked-files=all", args)
                return "?? src/file.txt\0"
            self.assertEqual(args[-3:], ["add", "--", "src/file.txt"])
            return ""
        with patch.object(tools, "command", side_effect=git) as cmd:
            view = tools.dispatch("git", "stage", {"project": str(subdir), "file": "src/file.txt"})
            self.assertEqual(view["subtitle"], str(self.root))
            self.assertEqual(cmd.call_count, 4)

    def test_git_commands_are_bounded_and_validated(self):
        with patch.object(tools, "command", return_value=str(self.root)) as command:
            project = str(self.root)
            self.assertIn("error", tools.dispatch("git", "branch-create", {"project": project, "branch": "--bad"}))
            tools.dispatch("git", "branch-create", {"project": project, "branch": "feat/example"})
            self.assertIn(["git", "--no-pager", "--no-optional-locks", "--literal-pathspecs", "branch", "--", "feat/example"],
                          [call.args[0] for call in command.call_args_list])
            self.assertIn("error", tools.dispatch("git", "commit", {"project": project, "message": ""}))
            tools.dispatch("git", "commit", {"project": project, "message": "fix: example"})
            self.assertIn("commit", command.call_args.args[0])
            self.assertIn("error", tools.dispatch("git", "worktree-create", {"project": project, "branch": "ok", "destination": "relative"}))

    def test_github_only_reads_selected_resource(self):
        with patch.object(tools, "command", return_value='[{"number":2,"title":"Bug","state":"OPEN"}]') as command:
            view = tools.dispatch("github", "issues", {"repo": "owner/project"})
            self.assertEqual(view["rows"][0]["action"]["data"], {"repo": "owner/project", "number": "2"})
            self.assertEqual(command.call_args.args[0][:3], ["gh", "issue", "list"])
            self.assertIn("error", tools.dispatch("github", "issues", {"repo": "--help"}))
            command.reset_mock()
            command.return_value = '{"title":"Review","reviews":[]}'
            view = tools.dispatch("github", "review", {"repo": "owner/project", "number": "5"})
            self.assertEqual(view["title"], "Review")
            self.assertEqual(command.call_args.args[0][:4], ["gh", "pr", "view", "5"])
            command.return_value = "[]"
            tools.dispatch("github", "notifications", {})
            self.assertEqual(command.call_args.args[0], ["gh", "api", "--method", "GET", "notifications"])

    def test_docker_controls_require_valid_ids_and_show_confirmation(self):
        ident = "a" * 12
        with patch.object(tools, "command", return_value=json.dumps({"ID": ident, "Names": "web", "Image": "test"})) as command:
            listing = tools.dispatch("docker", "open", {})
            self.assertEqual(listing["rows"][0]["title"], "web")
            container = tools.dispatch("docker", "container", {"id": ident})
            self.assertTrue(all(a.get("confirm") for a in container["actions"] if a["op"] in ("start", "stop", "restart")))
            self.assertIn("error", tools.dispatch("docker", "stop", {"id": "--all"}))
            tools.dispatch("docker", "stop", {"id": ident})
            self.assertEqual(command.call_args.args[0], ["docker", "stop", ident])
            tools.dispatch("docker", "logs", {"id": ident})
            self.assertEqual(command.call_args.args[0], ["docker", "logs", "--tail", "200", ident])

    def test_ports_are_read_only(self):
        with patch.object(tools, "command", return_value="LISTEN") as command:
            self.assertEqual(tools.dispatch("ports", "open", {})["text"], "LISTEN")
            command.assert_called_once_with(["ss", "-lntup"])
            self.assertIn("error", tools.dispatch("ports", "kill", {}))

    def test_api_save_load_delete_and_no_implicit_request(self):
        request = {"name": "Local", "method": "POST", "url": "http://localhost:8080/a", "headers": "{}", "body": "hello"}
        view = tools.dispatch("api", "save", request)
        self.assertEqual(view["note"], "Request saved.")
        self.assertEqual(tools.STATE.stat().st_mode & 0o777, 0o600)
        loaded = tools.dispatch("api", "load", {"name": "Local"})
        self.assertEqual(next(f for f in loaded["fields"] if f["key"] == "body")["value"], "hello")
        self.assertIn("error", tools.dispatch("api", "save", {**request, "headers": '{"Authorization":"secret"}'}))
        self.assertEqual(tools.dispatch("api", "delete", {"name": "Local"})["note"], "Saved request deleted.")
        self.assertEqual(tools.load_state()["requests"], {})

    def test_api_sends_only_on_explicit_action_and_validates_input(self):
        request = {"method": "GET", "url": "http://localhost:8080/a", "headers": "{}"}
        response = MagicMock()
        response.__enter__.return_value = response
        response.status = 200
        response.headers = {"Content-Type": "text/plain"}
        response.read.return_value = b"answer"
        opener = MagicMock()
        opener.open.return_value = response
        with patch.object(tools.urllib.request, "build_opener", return_value=opener):
            tools.dispatch("api", "open", request)
            opener.open.assert_not_called()
            result = tools.dispatch("api", "send", request)
            self.assertIn("HTTP 200", result["text"])
            self.assertIn("answer", result["text"])
            self.assertEqual(opener.open.call_args.args[0].full_url, request["url"])
        for bad in ("file:///etc/passwd", "http://user:pass@localhost/", "not a URL"):
            self.assertIn("error", tools.dispatch("api", "send", {**request, "url": bad}))
        self.assertIn("error", tools.dispatch("api", "send", {**request, "headers": '{"X":"bad\\nvalue"}'}))
        self.assertIsNone(tools.NoRedirect().redirect_request(None, None, 302, "", {}, "http://other"))

    def test_blood_requires_manifest_and_runs_only_explicit_operations(self):
        project = str(self.root)
        self.assertIn("error", tools.dispatch("blood", "project", {"project": project}))
        (self.root / "package.blood").write_text('Package { name: "example" }')
        view = tools.dispatch("blood", "project", {"project": project})
        self.assertIn("example", view["text"])
        self.assertEqual(tools.load_state()["bloodProjects"], [project])
        self.assertTrue(all(a.get("confirm") for a in view["actions"] if a["op"] in ("check", "build", "test")))
        with patch.object(tools, "command", return_value="passed") as command:
            result = tools.dispatch("blood", "test", {"project": project})
            self.assertEqual(result["text"], "passed")
            command.assert_called_once_with(["blood", "test"], cwd=self.root, timeout=180)


if __name__ == "__main__":
    unittest.main()
