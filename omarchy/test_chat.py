"""Run with /usr/bin/python after installing Omakey. No sign-in or network."""

import json
import os
from pathlib import Path
import subprocess
import unittest
from unittest.mock import patch

import chat


class ChatTests(unittest.TestCase):
    def setUp(self):
        chat.BINARY = Path(os.getenv("PREFIX", Path.home() / ".local")) / "bin/omakey"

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
