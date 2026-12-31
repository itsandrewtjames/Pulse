"""Run with /usr/bin/python after installing Pulse. No sign-in or network."""

import base64
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import chat


class ChatTests(unittest.TestCase):
    def setUp(self):
        chat.BINARY = Path(os.getenv("PREFIX", Path.home() / ".local")) / "bin/pulse"

    def test_live_binding_preview(self):
        records = [
            {"modmask": 77, "key": "K", "description": "Example", "arg": "private"},
            {"key": "switch:on:Lid Switch"},
            {"key": "", "keycode": 10, "submap": "resize", "release": True},
        ]
        result = subprocess.check_output(
            [chat.BINARY, "--preview-bindings"], input=json.dumps(records), text=True
        )
        self.assertNotIn("private", result)
        rows = json.loads(result)
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[0]["mods"], ["Super", "Ctrl", "Alt", "Shift"])
        self.assertEqual(rows[1]["code"], 10)
        self.assertEqual(rows[1]["submap"], "resize")
        self.assertTrue(rows[1]["release"])

    def test_child_environment(self):
        with patch.dict(
            os.environ,
            {
                "CODEX_HOME": "/other",
                "OPENAI_API_KEY": "dummy",
                "CODEX_THREAD_ID": "other",
                "CODEX_SQLITE_HOME": "/other",
            },
        ):
            env = chat.environment()
        for key in ("CODEX_THREAD_ID", "OPENAI_API_KEY"):
            self.assertNotIn(key, env)
        for key in ("CODEX_HOME", "CODEX_SQLITE_HOME"):
            self.assertEqual(Path(env[key]), chat.DATA / "codex")

    def test_current_context_only(self):
        messages = [
            {"role": "user", "content": "old question" * 9500},
            {"role": "assistant", "content": "old reply" * 1200},
            {"role": "user", "content": "new question\n🥐"},
        ]
        args, prompt = chat.request(messages, False)
        self.assertIn("--ephemeral", args)
        self.assertIn("--ignore-user-config", args)
        self.assertIn("read-only", args)
        self.assertNotIn("new question", str(args))
        self.assertNotIn("old question", prompt)
        self.assertNotIn("old reply", prompt)
        self.assertEqual(json.loads(prompt.splitlines()[-1]), messages[-1])

    def test_images_are_files_in_turn_order_and_removed_with_history(self):
        png = (Path(__file__).resolve().parents[1] / "docs/pulse.png").read_bytes()
        data = "data:image/png;base64," + base64.b64encode(png).decode()
        messages = [
            {
                "role": "user",
                "content": "First",
                "images": [{"id": "a" * 32, "data": data}],
            },
            {"role": "assistant", "content": "Reply"},
            {
                "role": "user",
                "content": "Compare",
                "images": [{"id": "b" * 32, "data": data}],
            },
        ]
        with (
            tempfile.TemporaryDirectory() as root,
            patch.object(chat, "DATA", Path(root)),
        ):
            with tempfile.TemporaryDirectory(dir=root) as runtime:
                args, prompt = chat.request(messages, False, runtime)
                paths = [
                    Path(args[i + 1]) for i, arg in enumerate(args) if arg == "--image"
                ]
                self.assertEqual([p.stem for p in paths], ["a" * 32, "b" * 32])
                self.assertTrue(all(p.read_bytes() == png for p in paths))
                self.assertNotIn("base64", prompt)
                self.assertNotIn(root, prompt)
                self.assertIn("--ephemeral", args)
            self.assertEqual(list(Path(root).iterdir()), [])
            chat.save_chats([{"title": "Images", "messages": messages}])
            saved = (Path(root) / "history.json").read_text()
            self.assertNotIn(data, saved)
            reloaded = json.loads(saved)[0]["messages"]
            args, _ = chat.request(reloaded, False)
            self.assertEqual(args.count("--image"), 2)
            first = chat.image_path(reloaded[0]["images"][0])
            self.assertEqual(first.read_bytes(), png)
            chat.save_chats([])
            self.assertFalse(first.exists())

    def test_images_respect_context_and_validate_references(self):
        with (
            tempfile.TemporaryDirectory() as root,
            patch.object(chat, "DATA", Path(root)),
        ):
            missing = {
                "role": "user",
                "content": "old" * 50000,
                "images": [{"id": "a" * 32}],
            }
            args, _ = chat.request(
                [
                    missing,
                    {"role": "assistant", "content": "reply"},
                    {"role": "user", "content": "new"},
                ],
                False,
            )
            self.assertNotIn("--image", args)
            with self.assertRaises(ValueError):
                chat.image_path({"id": "../other"})
            with self.assertRaises(ValueError):
                chat.image_bytes({"data": "data:image/png;base64,ZmFrZQ=="})
            with self.assertRaises(ValueError):
                chat.request(
                    [{"role": "user", "content": "question", "images": [{}] * 5}], False
                )

    def test_incomplete_turn(self):
        with self.assertRaises(subprocess.CalledProcessError):
            chat.request(
                [
                    {"role": "user", "content": "hello"},
                    {"role": "assistant", "content": "hi"},
                ],
                True,
            )


if __name__ == "__main__":
    unittest.main()
