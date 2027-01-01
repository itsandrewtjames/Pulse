import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "omarchy"))
import research_tools as tools


class ResearchToolsTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.home = Path(self.temp.name)
        self.env = patch.dict(os.environ, {"HOME": str(self.home), "XDG_STATE_HOME": str(self.home / "state")})
        self.env.start()
        self.addCleanup(self.env.stop)
        self.project = self.home / "project"
        self.project.mkdir()
        (self.project / "plan.md").write_text("The release uses a local index. Search is offline.")
        (self.project / "notes.txt").write_text("The index is refreshed on request.")
        self.data = dict(root=str(self.project), paths="plan.md\nnotes.txt")

    def test_offline_search_and_local_consent(self):
        with patch.object(tools, "embed", side_effect=AssertionError("unexpected network")):
            result = tools.dispatch("semantic", "lexical", self.data | {"query": "offline"})
            self.assertIn("plan.md", result["rows"][0]["title"])
            self.assertIn("error", tools.dispatch("semantic", "semantic", self.data | {"query": "offline"}))
        with patch.object(tools, "embed", return_value=[[1, 0], [1, 0], [0, 1]]) as embed:
            result = tools.dispatch("semantic", "semantic", self.data | {"query": "offline", "consent": True})
            self.assertIn("plan.md", result["rows"][0]["title"])
            self.assertEqual(len(embed.call_args.args[0]), 3)

    def test_private_traversal_and_symlink_are_rejected(self):
        (self.project / "credentials.txt").write_text("private")
        (self.project / "alias.md").symlink_to(self.project / "plan.md")
        for name in ("credentials.txt", "../project/plan.md", "alias.md", ".env", "/etc/passwd"):
            with self.subTest(name=name):
                result = tools.dispatch("semantic", "lexical", self.data | {"paths": name, "query": "x"})
                self.assertIn("error", result)
        (self.project / ".ssh").mkdir()
        (self.project / ".ssh" / "notes.md").write_text("private")
        result = tools.dispatch("research", "review", self.data | {"paths": ".ssh/notes.md", "question": "Why?"})
        self.assertIn("error", result)

    def test_collection_review_draft_and_changed_source(self):
        data = self.data | {"question": "How does search work?"}
        review = tools.dispatch("research", "review", data)
        self.assertIn("[1] plan.md", review["text"])
        draft_action = review["actions"][0]["data"]
        draft = tools.dispatch("research", "draft", draft_action | {"question": data["question"], "notes": "Be concise."})
        self.assertIn("[2] notes.txt", draft["chat"])
        self.assertIn("Be concise.", draft["chat"])
        (self.project / "plan.md").write_text("Changed.")
        self.assertIn("error", tools.dispatch("research", "draft", draft_action | {"question": "Why?"}))

    def test_size_and_binary_limits(self):
        (self.project / "large.md").write_text("x" * (tools.MAX_FILE + 1))
        (self.project / "binary.txt").write_bytes(b"hello\x00world")
        for name in ("large.md", "binary.txt"):
            result = tools.dispatch("research", "review", self.data | {"paths": name, "question": "Why?"})
            self.assertIn("error", result)

    def test_link_lifecycle_preview_and_changed_template(self):
        item = dict(name="Search", template="https://example.com/search?q={query}")
        self.assertIn("note", tools.dispatch("links", "save", item))
        self.assertEqual(tools.dispatch("links", "open")["rows"][0]["title"], "Search")
        preview = tools.dispatch("links", "preview", {"name": "Search", "query": "a & b"})
        self.assertEqual(preview["text"], "https://example.com/search?q=a%20%26%20b")
        launch = preview["actions"][0]["data"]
        self.assertEqual(tools.dispatch("links", "launch", launch)["url"], preview["text"])
        tools.write_links([dict(name="Search", template="https://example.org/?q={query}")])
        self.assertIn("error", tools.dispatch("links", "launch", launch))
        self.assertIn("note", tools.dispatch("links", "remove", {"name": "Search"}))
        self.assertEqual(tools.read_links(), [])

    def test_link_import_export_and_validation(self):
        incoming = [dict(name="Docs", template="https://example.com/{query}")]
        review = tools.dispatch("links", "import", {"json": json.dumps(incoming)})
        self.assertEqual(tools.read_links(), [])
        tools.dispatch("links", "replace", review["actions"][0]["data"])
        self.assertEqual(json.loads(tools.dispatch("links", "export")["copy"]), incoming)
        for url in ("http://example.com", "javascript:alert(1)", "https://127.0.0.1/",
                    "https://localhost/", "https://a.local/", "https://user@example.com/",
                    "https://{query}.example.com/", "https://example.com/{other}", "https://example.com/\\evil"):
            with self.subTest(url=url):
                result = tools.dispatch("links", "import", {"json": json.dumps([dict(name="Bad", template=url)])})
                self.assertIn("error", result)
        self.assertEqual(tools.read_links(), incoming)

    def test_corrupt_links_can_be_replaced_after_review(self):
        path = tools.link_file()
        path.parent.mkdir(parents=True)
        path.write_text("{broken")
        self.assertIn("could not be read", tools.dispatch("links", "open")["note"])
        review = tools.dispatch("links", "import", {"json": "[]"})
        self.assertEqual(path.read_text(), "{broken")
        tools.dispatch("links", "replace", review["actions"][0]["data"])
        self.assertEqual(tools.read_links(), [])

    def test_empty_search_and_missing_inputs_are_inline(self):
        (self.project / "empty.md").write_text("")
        result = tools.dispatch("semantic", "lexical", self.data | {"paths": "empty.md", "query": "x"})
        self.assertEqual(result["rows"], [])
        self.assertIn("error", tools.dispatch("research", "review", {}))


if __name__ == "__main__":
    unittest.main()
