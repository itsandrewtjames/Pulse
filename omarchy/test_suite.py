import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile
import providers
import productivity
import pulse_context


class SuiteTests(unittest.TestCase):
    def test_provider_streams(self):
        for name, records in [
            ("anthropic", [{"delta": {"text": "OK"}}, {"type": "message_stop"}]),
            (
                "gemini",
                [
                    {
                        "candidates": [
                            {
                                "content": {
                                    "parts": [
                                        {"text": "hidden", "thought": True},
                                        {"text": "OK"},
                                    ]
                                },
                                "finishReason": "STOP",
                            }
                        ]
                    }
                ],
            ),
        ]:
            with self.subTest(name=name):
                stream = io.BytesIO(
                    b"".join(
                        b"data: " + json.dumps(r).encode() + b"\n" for r in records
                    )
                )
                output = []
                with patch.object(
                    providers, "cloud_request", return_value=stream
                ) as request:
                    providers.cloud_ask(
                        name, {"model": "example", "prompt": "question"}, output.append
                    )
                self.assertEqual(output, [{"delta": "OK"}, {"reply": "OK"}])
                self.assertIn("question", json.dumps(request.call_args.args[2]))

    def test_no_partial_reply(self):
        with patch.object(
            providers,
            "cloud_request",
            return_value=io.BytesIO(b'data: {"delta":{"text":"partial"}}\n'),
        ):
            with self.assertRaises(providers.ProviderError):
                providers.cloud_ask(
                    "anthropic",
                    {"model": "example", "prompt": "test"},
                    lambda value: None,
                )

    def test_documents(self):
        with tempfile.TemporaryDirectory() as root:
            file = Path(root) / "sheet.xlsx"
            with ZipFile(file, "w") as z:
                z.writestr("xl/sharedStrings.xml", "<sst><si><t>Price</t></si></sst>")
                z.writestr(
                    "xl/worksheets/sheet1.xml",
                    '<worksheet><row><c r="A1" t="s"><v>0</v></c><c r="B1"><v>25</v></c></row></worksheet>',
                )
            self.assertIn("A1=Price\tB1=25", pulse_context._office_text(file))
            for ext, xml, name in [
                ("docx", "<p><t>Hello</t></p>", "word/document.xml"),
                (
                    "ods",
                    "<table-row><cell><p>Hello</p></cell></table-row>",
                    "content.xml",
                ),
            ]:
                file = Path(root) / ("document." + ext)
                with ZipFile(file, "w") as z:
                    z.writestr(name, "<doc>" + xml + "</doc>")
                self.assertEqual("Hello", pulse_context._office_text(file).strip())
                with ZipFile(file, "w") as z:
                    z.writestr(name, "<!DOCTYPE x><doc/>")
                with self.assertRaises(pulse_context.ContextError):
                    pulse_context._office_text(file)

    def test_chat_search(self):
        with (
            tempfile.TemporaryDirectory() as root,
            patch.object(productivity, "HISTORY", Path(root) / "history.json"),
        ):
            productivity.HISTORY.write_text(
                json.dumps(
                    [
                        {"id": "t", "temporary": True},
                        {"id": "a", "messages": [{"content": "Search term"}]},
                    ]
                )
            )
            results = productivity.chats("open", {"q": "Term"})["rows"]
            self.assertEqual(len(results), 1)
            self.assertEqual(
                productivity.chats("resume", results[0]["action"]["data"]),
                {"resume": "a"},
            )

    def test_package_review(self):
        with self.assertRaises(ValueError):
            productivity.packages("review", {"package": "a && echo unsafe"})
        self.assertEqual(
            productivity.packages("review", {"package": "git"}),
            {"terminal": "sudo pacman -S git"},
        )
