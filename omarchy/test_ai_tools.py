import base64
import json
import os
from pathlib import Path
import stat
import tempfile
import unittest
from unittest.mock import MagicMock, patch

import ai_tools as ai


class AIToolsTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.env = patch.dict(os.environ, {"HOME": str(self.root), "XDG_STATE_HOME": str(self.root / "state")})
        self.env.start()
        self.addCleanup(self.env.stop)
        self.key = "sk-test-abcdefghijklmnopqrstuv"

    def dispatch(self, op, **data):
        return ai.dispatch("ai", op, data)

    def test_keys_are_private_and_never_returned(self):
        result = self.dispatch("save-key", provider="anthropic", key=self.key)
        path = ai.key_path("anthropic")
        self.assertEqual(ai.read_key("anthropic"), self.key)
        self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
        for view in (result, self.dispatch("key", provider="anthropic"), self.dispatch("keys")):
            self.assertNotIn(self.key, json.dumps(view))
        self.assertIn("error", self.dispatch("save-key", provider="../bad", key=self.key))
        self.assertIn("error", self.dispatch("save-key", provider="gemini", key="bad key"))
        self.dispatch("remove-key", provider="anthropic")
        self.assertEqual(ai.read_key("anthropic"), "")

    def test_unsafe_key_files_are_rejected(self):
        self.dispatch("save-key", provider="gemini", key=self.key)
        path = ai.key_path("gemini")
        path.chmod(0o644)
        with self.assertRaises(ai.ToolError):
            ai.read_key("gemini")
        path.unlink()
        other = self.root / "other"
        other.write_text(self.key)
        other.chmod(0o600)
        path.symlink_to(other)
        with self.assertRaises(ai.ToolError):
            ai.read_key("gemini")

    def test_symlink_state_directory_is_rejected(self):
        target = self.root / "target"
        target.mkdir()
        state = ai.state_root()
        state.parent.mkdir(parents=True)
        state.symlink_to(target, target_is_directory=True)
        self.assertIn("error", self.dispatch("save-key", provider="gemini", key=self.key))
        self.assertEqual(list(target.iterdir()), [])

    def test_image_requires_review_and_dedicated_key(self):
        out = self.root / "new.png"
        data = {"prompt": "A red square", "source": "", "output": str(out)}
        with patch.object(ai, "request_image") as request:
            review = self.dispatch("review-image", **data)
            self.assertTrue(review["actions"][0]["confirm"])
            request.assert_not_called()
            self.dispatch("save-key", provider="openai-images", key=self.key)
            request.return_value = b"\x89PNG\r\n\x1a\nexample"
            result = self.dispatch("generate-image", **data)
            request.assert_called_once_with(self.key, "A red square", None)
            self.assertEqual(out.read_bytes(), request.return_value)
            self.assertEqual(stat.S_IMODE(out.stat().st_mode), 0o600)
            self.assertNotIn(self.key, json.dumps(result))
            self.assertIn("error", self.dispatch("generate-image", **data))
            self.assertEqual(request.call_count, 1)

    def test_edit_sends_only_selected_image(self):
        self.dispatch("save-key", provider="openai-images", key=self.key)
        source = self.root / "input.png"
        source.write_bytes(b"\x89PNG\r\n\x1a\nsource")
        with patch.object(ai, "request_image", return_value=b"\x89PNG\r\n\x1a\nresult") as request:
            result = self.dispatch("generate-image", prompt="Change color", source=str(source),
                                   output=str(self.root / "result.png"))
        self.assertEqual(request.call_args.args[2], (source.read_bytes(), "image/png", "png"))
        self.assertEqual(result["title"], "Image saved")

    def test_image_api_generation_and_edit_formats(self):
        response = MagicMock()
        response.__enter__.return_value.read.return_value = json.dumps({
            "data": [{"b64_json": base64.b64encode(b"\x89PNG\r\n\x1a\nresult").decode()}]
        }).encode()
        opener = MagicMock()
        opener.open.return_value = response
        with patch.object(ai.urllib.request, "build_opener", return_value=opener):
            ai.request_image(self.key, "hello")
            request = opener.open.call_args.args[0]
            self.assertTrue(request.full_url.endswith("/images/generations"))
            self.assertEqual(json.loads(request.data)["prompt"], "hello")
            ai.request_image(self.key, "edit", (b"input", "image/png", "png"))
            request = opener.open.call_args.args[0]
            self.assertTrue(request.full_url.endswith("/images/edits"))
            self.assertIn(b'name="image"; filename="image.png"', request.data)
            self.assertIn(b"input", request.data)

    def test_mcp_is_launched_only_for_approved_actions(self):
        executable = self.root / "server"
        executable.write_text("test fixture")
        executable.chmod(0o700)
        with patch.object(ai, "MCP") as constructor:
            saved = self.dispatch("save-mcp", command=json.dumps([str(executable), "--stdio"]))
            self.assertEqual(saved["title"], "Local MCP tools")
            self.dispatch("mcp")
            constructor.assert_not_called()
            fingerprint = ai.mcp_config()[1]
            client = constructor.return_value
            client.tools.return_value = {"read": "Read data"}
            listing = self.dispatch("list-mcp", config=fingerprint)
            self.assertTrue(listing["rows"])
            client.call.assert_not_called()
            prepare = self.dispatch("prepare-mcp", config=fingerprint, name="read")
            self.assertEqual(prepare["title"], "Prepare read")
            review = self.dispatch("review-mcp", config=fingerprint, name="read", arguments='{"x": 2}')
            self.assertTrue(review["actions"][0]["confirm"])
            client.call.assert_not_called()
            client.call.return_value = {"content": [{"type": "text", "text": "Result"}]}
            result = self.dispatch("call-mcp", config=fingerprint, name="read", arguments='{"x": 2}')
            client.call.assert_called_once_with("tools/call", {"name": "read", "arguments": {"x": 2}})
            self.assertNotIn("chat", result)
            handoff = self.dispatch("chat-result", result=result["text"])
            self.assertIn("untrusted data", handoff["chat"])

    def test_mcp_rejects_stale_configuration_and_unknown_tools(self):
        executable = self.root / "server"
        executable.write_text("test fixture")
        executable.chmod(0o700)
        self.dispatch("save-mcp", command=json.dumps([str(executable)]))
        fingerprint = ai.mcp_config()[1]
        with patch.object(ai, "MCP") as constructor:
            self.assertIn("error", self.dispatch("list-mcp", config="wrong"))
            constructor.assert_not_called()
            constructor.return_value.tools.return_value = {"other": ""}
            self.assertIn("error", self.dispatch("call-mcp", config=fingerprint, name="missing", arguments="{}"))
            constructor.return_value.call.assert_not_called()

    def test_tool_result_redacts_saved_keys(self):
        self.dispatch("save-key", provider="gemini", key=self.key)
        executable = self.root / "server"
        executable.write_text("test fixture")
        executable.chmod(0o700)
        self.dispatch("save-mcp", command=json.dumps([str(executable)]))
        with patch.object(ai, "MCP") as constructor:
            client = constructor.return_value
            client.tools.return_value = {"read": ""}
            client.call.return_value = {"text": self.key}
            result = self.dispatch("call-mcp", config=ai.mcp_config()[1], name="read", arguments="{}")
            self.assertNotIn(self.key, json.dumps(result))
            self.assertIn("[redacted]", result["text"])


if __name__ == "__main__":
    unittest.main()
