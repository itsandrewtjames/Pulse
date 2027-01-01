"""Offline tests for the Pulse bridge and provider protocols."""

import base64
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import chat
import providers


FAKE_CODEX = r"""
import json, os, sys

def send(value):
    print(json.dumps(value), flush=True)

for line in sys.stdin:
    req = json.loads(line)
    method = req.get("method")
    ident = req.get("id")
    if method == "initialize":
        send({"id": ident, "result": {}})
    elif method == "model/list":
        cursor = req["params"].get("cursor")
        if cursor:
            send({"id": ident, "result": {"data": []}})
        else:
            send({"id": ident, "result": {"data": [{
                "model": "test-model", "displayName": "Test", "isDefault": True,
                "supportedReasoningEfforts": [{"reasoningEffort": "high"}],
                "defaultReasoningEffort": "high", "inputModalities": ["text", "image"]
            }], "nextCursor": "next"}})
    elif method == "thread/start":
        p = req["params"]
        assert p["ephemeral"] and p["sandbox"] == "read-only"
        assert p["approvalPolicy"] == "never"
        send({"id": ident, "result": {"thread": {
            "id": "thread", "ephemeral": os.environ.get("FAKE_MODE") != "shared"
        }, "sandbox": {"type": "readOnly"}}})
    elif method == "turn/start":
        p = req["params"]
        assert p["threadId"] == "thread" and p["input"][0]["type"] == "text"
        send({"id": ident, "result": {"turn": {"id": "turn"}}})
        def event(method, **values):
            send({"method": method, "params": {
                "threadId": "thread", "turnId": "turn", **values}})
        send({"method": "item/agentMessage/delta", "params": {
            "threadId": "other", "turnId": "turn", "itemId": "other", "delta": "private"}})
        if os.environ.get("FAKE_MODE") == "tool":
            event("item/started", item={"type": "commandExecution", "id": "tool"})
        elif os.environ.get("FAKE_MODE") == "web":
            event("item/started", item={"type": "webSearch", "id": "web"})
        elif os.environ.get("FAKE_MODE") == "auth":
            event("error", error={"message": "Unauthorized"}, willRetry=False)
        event("item/agentMessage/delta", itemId="a", delta="Hello ")
        event("item/agentMessage/delta", itemId="a", delta="world")
        event("item/completed", item={"type": "agentMessage", "id": "a", "text": "Hello world!"})
        event("turn/completed", turn={"id": "turn", "status": "completed"})
"""


def png():
    return (b"\x89PNG\r\n\x1a\n" + b"\0" * 8 + (2).to_bytes(4, "big")
            + (3).to_bytes(4, "big"))


def blood_result(*args, **kwargs):
    transcript = kwargs["input"]
    return SimpleNamespace(stdout="Pulse context\n" + transcript + "\n")


class ChatTests(unittest.TestCase):
    def test_environment_is_isolated(self):
        with patch.dict(os.environ, {
            "CODEX_HOME": "/other", "OPENAI_API_KEY": "dummy", "CODEX_THREAD_ID": "other",
            "CODEX_SQLITE_HOME": "/other", "CODEX_REMOTE": "ws://other",
        }):
            env = chat.environment()
        self.assertNotIn("OPENAI_API_KEY", env)
        self.assertNotIn("CODEX_THREAD_ID", env)
        self.assertNotIn("CODEX_REMOTE", env)
        self.assertEqual(Path(env["CODEX_HOME"]), chat.DATA / "codex")
        self.assertEqual(env["CODEX_HOME"], env["CODEX_SQLITE_HOME"])

    def test_context_images_and_temporary_memory(self):
        data = "data:image/png;base64," + base64.b64encode(png()).decode()
        with tempfile.TemporaryDirectory() as root, patch.object(chat, "DATA", Path(root)):
            with patch.object(chat.sp, "run", side_effect=blood_result):
                result = chat.provider_request({
                    "provider": "codex", "model": "test-model", "effort": "high", "web": True,
                    "memory": "private preference", "temporary": True,
                    "messages": [{"role": "user", "content": "Explain",
                                  "contexts": [{"name": "File", "text": "sample"}],
                                  "images": [{"id": "a" * 32, "data": data}]}],
                }, root)
            self.assertEqual(result["memory"], "")
            self.assertTrue(result["web"])
            self.assertEqual(result["effort"], "high")
            self.assertIn('"contexts": [{"name": "File", "text": "sample"}]', result["prompt"])
            self.assertNotIn(data, result["prompt"])
            self.assertEqual(Path(result["images"][0]).read_bytes(), png())

    def test_history_keeps_images_out_of_json_and_removes_deleted_images(self):
        image = {"id": "a" * 32, "data": "data:image/png;base64," + base64.b64encode(png()).decode()}
        with tempfile.TemporaryDirectory() as root, patch.object(chat, "DATA", Path(root)):
            chat.save_chats([{"messages": [{"role": "user", "content": "", "images": [image]}]}])
            self.assertNotIn("data", image)
            path = chat.image_path(image)
            self.assertEqual(path.read_bytes(), png())
            chat.save_chats([])
            self.assertFalse(path.exists())

    def test_invalid_conversation_and_images(self):
        with patch.object(chat.sp, "run", side_effect=blood_result):
            for messages in ([], [{"role": "assistant", "content": "x"}],
                             [{"role": "user", "content": "x"}, {"role": "assistant", "content": "y"}],
                             [{"role": "user", "content": "x", "images": [{}] * 5}]):
                with self.assertRaises(ValueError):
                    chat.request(messages)
        with self.assertRaises(ValueError):
            chat.image_path({"id": "../other"})
        with self.assertRaises(ValueError):
            chat.image_bytes({"data": "data:image/png;base64,ZmFrZQ=="})

    def test_trimmed_image_paths_follow_blood_output(self):
        messages = [
            {"role": "user", "content": "old", "images": [{"id": "a" * 32}]},
            {"role": "assistant", "content": "answer"},
            {"role": "user", "content": "new",
             "images": [{"id": "b" * 32, "data": "data:image/png;base64," + base64.b64encode(png()).decode()}]},
        ]
        def trim(*args, **kwargs):
            return SimpleNamespace(stdout="Pulse context\n" + kwargs["input"].splitlines()[-1] + "\n")
        with tempfile.TemporaryDirectory() as root, patch.object(chat, "DATA", Path(root)):
            with patch.object(chat.sp, "run", side_effect=trim):
                _, paths = chat.request(messages, folder=root)
            self.assertEqual([Path(p).stem for p in paths], ["b" * 32])


class CodexProtocolTests(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.TemporaryDirectory()
        self.addCleanup(self.root.cleanup)
        self.binary = Path(self.root.name) / "codex"
        self.binary.write_text("#!" + sys.executable + "\n" + FAKE_CODEX)
        self.binary.chmod(0o700)
        self.patch = patch.object(providers, "CODEX", str(self.binary))
        self.patch.start()
        self.addCleanup(self.patch.stop)

    def session(self, web=False):
        session = providers.Codex(web=web)
        self.addCleanup(session.close)
        return session

    def test_stream_is_incremental_and_scoped_to_our_thread(self):
        events = []
        self.session().ask({"prompt": "question", "images": [], "effort": "high"}, events.append)
        self.assertEqual(events, [{"delta": "Hello "}, {"delta": "world"},
                                  {"delta": "!"}, {"reply": "Hello world!"}])

    def test_discovery_preserves_capabilities_and_pagination(self):
        models = self.session().models()
        self.assertEqual(models[0]["id"], "test-model")
        self.assertEqual(models[0]["efforts"], ["high"])
        self.assertTrue(models[0]["images"])

    def test_shared_thread_and_tool_calls_fail_closed(self):
        for mode in ("shared", "tool", "web"):
            with patch.dict(os.environ, {"FAKE_MODE": mode}):
                with self.assertRaises(providers.ProviderError):
                    self.session().ask({"prompt": "question"}, lambda _: None)
        with patch.dict(os.environ, {"FAKE_MODE": "web"}):
            events = []
            self.session(web=True).ask({"prompt": "question", "web": True}, events.append)
            self.assertEqual(events[-1], {"reply": "Hello world!"})

    def test_auth_failure_is_reported_without_leaking_raw_error(self):
        with patch.dict(os.environ, {"FAKE_MODE": "auth"}):
            with self.assertRaises(providers.ProviderError) as error:
                self.session().ask({"prompt": "question"}, lambda _: None)
        self.assertIn("Sign in", providers.failure(str(error.exception)))
        self.assertNotIn("secret", providers.failure("secret token"))


class LocalProviderTests(unittest.TestCase):
    def test_ollama_ndjson_stream(self):
        stream = io.BytesIO(b'{"message":{"content":"Hi "}}\n{"message":{"content":"there"},"done":true}\n')
        events = []
        with patch.object(providers, "local_request", return_value=stream) as request:
            providers.local_ask("ollama", {"model": "local", "prompt": "hello"}, events.append)
        self.assertEqual(events, [{"delta": "Hi "}, {"delta": "there"}, {"reply": "Hi there"}])
        self.assertTrue(request.call_args.args[2]["stream"])

    def test_lmstudio_sse_stream(self):
        stream = io.BytesIO(b'data: {"choices":[{"delta":{"content":"Hi"}}]}\n\ndata: [DONE]\n')
        events = []
        with patch.object(providers, "local_request", return_value=stream):
            providers.local_ask("lmstudio", {"model": "local", "prompt": "hello"}, events.append)
        self.assertEqual(events, [{"delta": "Hi"}, {"reply": "Hi"}])

    def test_truncated_stream_is_not_saved_as_complete(self):
        stream = io.BytesIO(b'{"message":{"content":"Partial"}}\n')
        events = []
        with patch.object(providers, "local_request", return_value=stream):
            with self.assertRaises(providers.ProviderError):
                providers.local_ask("ollama", {"model": "local", "prompt": "hello"}, events.append)
        self.assertEqual(events, [{"delta": "Partial"}])

    def test_loopback_endpoints_are_fixed_and_redirects_denied(self):
        self.assertTrue(all(url.startswith("http://127.0.0.1:") for url in providers.LOCAL.values()))
        with self.assertRaises(providers.ProviderError):
            providers.NoRedirect().redirect_request(None, None, 302, "", {}, "https://example.org")
        with self.assertRaises(providers.ProviderError):
            providers.local_request("https://example.org", "/")


if __name__ == "__main__":
    unittest.main()
