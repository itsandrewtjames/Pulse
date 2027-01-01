"""Local-only tests for Pulse context. Desktop and subprocess calls are mocked."""

import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import pulse_context as context


class InlineThread:
    def __init__(self, target, **_):
        self.target = target

    def start(self):
        self.target()


class ContextTests(unittest.TestCase):
    def setUp(self):
        # Never let a missing mock touch microphones, clipboard or desktop tools.
        guard = patch.object(
            context.subprocess, "Popen", side_effect=AssertionError("Unmocked process")
        )
        guard.start()
        self.addCleanup(guard.stop)
        runtime = patch.dict(
            context.os.environ, {"XDG_RUNTIME_DIR": tempfile.gettempdir()}
        )
        runtime.start()
        self.addCleanup(runtime.stop)
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.host = Mock()
        self.host.last_terminal = ""
        self.bridge = context.Context(self.host)
        self.bridge._idle = lambda callback, *args: callback(*args)
        self.thread = patch.object(context.threading, "Thread", InlineThread)
        self.thread.start()
        self.addCleanup(self.thread.stop)
        self.addCleanup(self.temp.cleanup)

    def test_construction_and_capabilities_do_not_read_sources(self):
        with (
            patch.object(context, "_bounded_command") as command,
            patch.object(context.shutil, "which", return_value=None),
        ):
            bridge = context.Context(self.host)
            self.assertEqual(
                bridge.capabilities(),
                ["selection", "clipboard", "file", "folder", "terminal"],
            )
            command.assert_not_called()
        self.host.emit_ui.assert_not_called()

    def test_target_capture_only_retains_focus_identity(self):
        window = {"address": "0x123", "pid": 15, "class": "editor", "title": "private"}
        with patch.object(context, "_window_info", return_value=window):
            self.bridge.capture_target()
        self.assertEqual(self.bridge.target, "0x123")
        self.assertEqual(self.bridge.target_identity, (15, "editor"))
        with patch.object(
            context, "_window_info", side_effect=context.ContextError("unavailable")
        ):
            self.bridge.capture_target()
        self.assertIsNone(self.bridge.target)
        self.assertIsNone(self.bridge.target_identity)

    def test_terminal_is_explicit_and_bounded(self):
        self.host.last_terminal = "x" * (context.TEXT_LIMIT + 100)
        self.bridge.request("terminal")
        self.assertFalse(self.bridge.busy)
        value = self.host.emit_ui.call_args.kwargs["context"]["text"]
        self.assertEqual(len(value), context.TEXT_LIMIT)
        self.host.last_terminal = ""
        self.bridge.request("terminal")
        self.assertIn("contextError", self.host.emit_ui.call_args.kwargs)

    def test_unknown_and_busy_requests_do_not_read_sources(self):
        with patch.object(context, "_bounded_command") as command:
            self.bridge.request("unknown")
            self.bridge.busy = True
            self.bridge.request("logs")
            command.assert_not_called()
        self.assertIn("contextError", self.host.emit_ui.call_args.kwargs)

    def test_file_and_folder_filter_private_data_and_symlinks(self):
        project = self.root / "project"
        project.mkdir()
        (project / "readme.md").write_text("Hello\n" + "a" * context.TEXT_LIMIT)
        (project / ".env").write_text("SECRET")
        (project / "api-token.txt").write_text("SECRET")
        (project / "link.md").symlink_to(project / ".env")
        (project / "src").mkdir()
        result = context._read_file(project / "readme.md")["context"]
        self.assertEqual(result["name"], "readme.md")
        self.assertLessEqual(len(result["text"]), context.TEXT_LIMIT)
        self.assertIn("truncated", result["text"])
        listing = context._folder_context(project)["context"]["text"]
        self.assertIn("src/", listing)
        for name in (".env", "api-token", "link.md"):
            self.assertNotIn(name, listing)
        for name in (".env", "api-token.txt", "link.md"):
            with self.assertRaises(context.ContextError):
                context._read_file(project / name)
        with self.assertRaises(context.ContextError):
            context._public_path(Path.home(), folder=True)

    def test_pdf_uses_bounded_local_extractor(self):
        pdf = self.root / "paper.pdf"
        pdf.write_bytes(b"test pdf fixture")
        with patch.object(
            context, "_bounded_command", return_value=b"Paper text"
        ) as command:
            result = context._read_file(pdf)["context"]
        self.assertIn("Paper text", result["text"])
        self.assertIn("first 12 pages", result["text"])
        self.assertEqual(
            command.call_args.args[0],
            ["pdftotext", "-f", "1", "-l", "12", "-layout", str(pdf), "-"],
        )

    def test_launcher_paths_use_local_review_contract(self):
        file = self.root / "notes.txt"
        file.write_text("Notes")
        folder = self.root / "project"
        folder.mkdir()
        (folder / "main.py").write_text("print(1)")
        image = self.root / "photo.png"
        image.write_bytes(b"image")
        self.bridge.path(file)
        self.assertEqual(self.host.emit_ui.call_args.kwargs["context"]["text"], "Notes")
        self.bridge.path(folder)
        self.assertEqual(
            self.host.emit_ui.call_args.kwargs["context"]["text"], "main.py"
        )
        with patch.object(
            context,
            "_image_file",
            return_value={"contextImage": "data:image/png;base64,AA"},
        ):
            self.bridge.path(image)
        self.assertIn("contextImage", self.host.emit_ui.call_args.kwargs)
        self.assertFalse(self.bridge.busy)

    def test_image_normalization_limits_dimensions_before_decoding(self):
        image = self.root / "photo.jpg"
        image.write_bytes(b"image")
        pixbuf = Mock()
        fmt = Mock()
        fmt.get_name.return_value = "jpeg"
        pixbuf.get_file_info.return_value = (fmt, 4000, 2000)
        decoded = pixbuf.new_from_file_at_scale.return_value
        decoded.apply_embedded_orientation.return_value = decoded
        decoded.save_to_bufferv.return_value = (True, b"png")
        with patch.object(context, "_pixbuf", return_value=pixbuf):
            result = context._image_file(image)
        pixbuf.new_from_file_at_scale.assert_called_once_with(
            str(image), 2000, 1000, True
        )
        self.assertEqual(result["contextImage"], "data:image/png;base64,cG5n")
        pixbuf.reset_mock()
        pixbuf.get_file_info.return_value = (fmt, 100_000, 100_000)
        with (
            patch.object(context, "_pixbuf", return_value=pixbuf),
            self.assertRaises(context.ContextError),
        ):
            context._image_file(image)
        pixbuf.new_from_file_at_scale.assert_not_called()

    def test_binary_and_large_files_are_rejected(self):
        file = self.root / "data.txt"
        file.write_bytes(b"a\0b")
        with self.assertRaises(context.ContextError):
            context._read_file(file)
        with file.open("wb") as stream:
            stream.truncate(context.FILE_LIMIT + 1)
        with self.assertRaises(context.ContextError):
            context._read_file(file)

    def test_git_filters_private_paths_and_limits_diff(self):
        repo = self.root / "project"
        repo.mkdir()
        with self.assertRaises(context.ContextError):
            context._git_context(repo)
        (repo / ".git").mkdir()
        with patch.object(
            context,
            "_bounded_command",
            side_effect=[
                b"main\n",
                b"abc First change\n",
                b"file.py\0.env\0id.key\0",
                b"diff --git file.py",
                b"",
            ],
        ) as command:
            value = context._git_context(repo)["context"]
        self.assertIn("main", value["text"])
        self.assertIn("file.py", value["text"])
        self.assertEqual(command.call_count, 5)
        self.assertNotIn(".env", command.call_args_list[3].args[0])
        self.assertNotIn("id.key", command.call_args_list[3].args[0])
        for call in command.call_args_list:
            self.assertEqual(call.kwargs["cwd"], repo)
            self.assertIn("--no-optional-locks", call.args[0])
        self.assertIn("--no-ext-diff", command.call_args.args[0])

    def test_hyprland_removes_private_fields(self):
        rows = [
            [
                {
                    "name": "DP-1",
                    "width": 1920,
                    "serial": "secret",
                    "description": "private",
                }
            ],
            [
                {
                    "id": 1,
                    "name": "1",
                    "monitor": "DP-1",
                    "windows": 2,
                    "lastwindowtitle": "secret",
                }
            ],
        ]
        with patch.object(
            context,
            "_bounded_command",
            side_effect=[json.dumps(row).encode() for row in rows],
        ):
            value = self.bridge._read_source("hyprland")["context"]["text"]
        self.assertIn("DP-1", value)
        self.assertNotIn("secret", value)
        self.assertNotIn("private", value)

    def test_screenshot_selection_and_dimensions_are_validated(self):
        png = b"\x89PNG\r\n\x1a\n" + b"\0" * 8 + (100).to_bytes(4, "big") * 2
        with patch.object(
            context, "_bounded_command", side_effect=[b"0,0 4000x2000\n", png]
        ) as command:
            image = context._screenshot()["contextImage"]
        self.assertTrue(image.startswith("data:image/png;base64,"))
        self.assertIn("0.550000", command.call_args.args[0])
        for region in (b"bad", b"0,0 0x2", b"0,0 2x0"):
            with patch.object(
                context, "_bounded_command", return_value=region
            ) as command:
                with self.assertRaises(context.ContextError):
                    context._screenshot()
                self.assertEqual(command.call_count, 1)

    def test_picker_and_screenshot_restore_overlay_before_review(self):
        with (
            patch.object(self.bridge, "capabilities", return_value=["screenshot"]),
            patch.object(
                context,
                "_screenshot",
                return_value={"contextImage": "data:image/png;base64,AA"},
            ),
        ):
            self.bridge.request("screenshot")
        self.host.window.set_visible.assert_called_once_with(False)
        self.host.window.present.assert_called_once()
        self.host.web.grab_focus.assert_called_once()
        self.host.emit_ui.assert_called_once_with(
            contextImage="data:image/png;base64,AA"
        )
        self.assertFalse(self.bridge.busy)

    def test_selection_and_clipboard_read_only_when_requested(self):
        glib = Mock()
        glib.Error = RuntimeError
        clip = self.host.window.get_primary_clipboard.return_value
        clip.read_text_finish.return_value = "selected"
        with patch.object(context, "_gtk", return_value=(None, glib, None)):
            self.bridge.request("selection")
            callback = clip.read_text_async.call_args.args[1]
            callback(clip, object())
        self.host.window.get_clipboard.assert_not_called()
        self.host.emit_ui.assert_called_once_with(
            context={"name": "Selection", "text": "selected"}
        )

    def test_dictation_requires_separate_consent(self):
        with patch.object(context.shutil, "which", return_value="/mock/speech"):
            self.bridge.request("dictation", 42)
        self.host.emit_ui.assert_called_once_with(voicePrompt="Hex", ticket=42)
        self.assertFalse(self.bridge.busy)

    def test_voice_transcribes_only_the_owned_file_then_removes_it(self):
        with (
            patch.object(
                context.shutil,
                "which",
                side_effect=lambda name: None if name == "hex" else "/mock/tool",
            ),
            patch.object(context.subprocess, "Popen") as start,
            patch.object(
                context, "_bounded_command", return_value=b'{"text":"sample"}'
            ) as decode,
        ):
            start.return_value.poll.return_value = 0
            self.bridge.request("dictation", record=True)
            wav = Path(start.call_args.args[0][-1])
            wav.write_bytes(b"x" * 200)
            self.bridge.end_voice(True)
            self.assertFalse(wav.exists())
            self.assertEqual(
                decode.call_args.args[0], ["superwhisper", "transcribe", str(wav)]
            )
            self.assertEqual(
                self.host.emit_ui.call_args.kwargs, {"dictation": "sample"}
            )

    def test_dictation_retains_busy_state_until_stop(self):
        with (
            patch.object(self.bridge, "capabilities", return_value=["dictation"]),
            patch.object(context.shutil, "which", return_value="/mock/hex"),
            patch.object(
                context,
                "_bounded_command",
                side_effect=[b'{"capture":{"recording":"none"}}', b""],
            ),
            patch.object(self.bridge, "_dictation_dialog") as dialog,
        ):
            self.bridge.request("dictation", record=True)
        self.assertTrue(self.bridge.recording)
        self.assertTrue(self.bridge.busy)
        dialog.assert_called_once()
        self.host.emit_ui.assert_not_called()
        gtk = Mock()
        gtk.ResponseType.OK = 1
        with (
            patch.object(context, "_gtk", return_value=(None, None, gtk)),
            patch.object(context, "_bounded_command", return_value=b"spoken text"),
        ):
            self.bridge._dictation_response(Mock(), 1)
        self.assertFalse(self.bridge.busy)
        self.assertFalse(self.bridge.recording)
        self.host.emit_ui.assert_called_once_with(dictation="spoken text")

    def test_dictation_will_not_stop_another_recording(self):
        with (
            patch.object(self.bridge, "capabilities", return_value=["dictation"]),
            patch.object(context.shutil, "which", return_value="/mock/hex"),
            patch.object(
                context,
                "_bounded_command",
                return_value=b'{"capture":{"recording":"dictation"}}',
            ) as command,
        ):
            self.bridge.request("dictation", record=True)
        self.assertEqual(command.call_count, 1)
        self.assertFalse(self.bridge.recording)
        self.assertFalse(self.bridge.busy)
        self.assertIn(
            "already in use", self.host.emit_ui.call_args.kwargs["contextError"]
        )

    def test_close_stops_only_owned_recording(self):
        with patch.object(context, "_bounded_command") as command:
            self.bridge.close()
            command.assert_not_called()
            self.bridge.recording = True
            self.bridge.close()
        command.assert_called_once_with(
            ["hex", "dictation", "stop", "--print"], limit=96_000, timeout=3
        )

    def test_close_during_focus_check_prevents_paste(self):
        target = {"address": "0x123", "pid": 15, "class": "editor"}
        self.bridge.target = "0x123"
        self.bridge.target_identity = (15, "editor")
        with (
            patch.object(context.shutil, "which", return_value="/bin/tool"),
            patch.object(context, "_window_info", return_value=target),
            patch.object(context, "_bounded_command"),
            patch.object(
                context.time, "sleep", side_effect=lambda *_: self.bridge.close()
            ),
            patch.object(context.subprocess, "run") as run,
        ):
            self.bridge.paste("do not paste")
        run.assert_not_called()

    def test_reused_window_identity_never_attaches(self):
        self.bridge.target = "0x123"
        self.bridge.target_identity = (15, "editor")
        with patch.object(
            context, "_window_info", return_value={"pid": 16, "class": "editor"}
        ):
            with self.assertRaises(context.ContextError):
                self.bridge._read_source("window")

    def test_paste_checks_identity_and_focus_before_typing(self):
        target = {"address": "0x123", "pid": 15, "class": "editor"}
        self.bridge.target = "0x123"
        self.bridge.target_identity = (15, "editor")
        with (
            patch.object(context.shutil, "which", return_value="/bin/tool"),
            patch.object(context, "_window_info", return_value=target),
            patch.object(context, "_bounded_command") as command,
            patch.object(context.time, "sleep"),
            patch.object(context.subprocess, "run") as run,
        ):
            self.bridge.paste("hello\nworld")
        command.assert_called_once_with(
            ["hyprctl", "dispatch", "focuswindow", "address:0x123"], limit=1024
        )
        self.assertEqual(run.call_args_list[0].args[0][0], "wl-copy")
        self.assertEqual(run.call_args_list[0].kwargs["input"], b"hello\nworld")
        self.assertEqual(run.call_args_list[1].args[0][0], "wtype")
        self.host.emit_ui.assert_not_called()
        self.assertFalse(self.bridge.busy)

    def test_paste_refuses_reused_address_and_multiline_terminal(self):
        self.bridge.target = "0x123"
        self.bridge.target_identity = (15, "kitty")
        for target, text in (
            ({"address": "0x123", "pid": 16, "class": "kitty"}, "hello"),
            ({"address": "0x123", "pid": 15, "class": "kitty"}, "echo hi\n"),
        ):
            with (
                patch.object(context.shutil, "which", return_value="/bin/tool"),
                patch.object(context, "_window_info", return_value=target),
                patch.object(context, "_bounded_command") as command,
                patch.object(context.subprocess, "run") as run,
            ):
                self.bridge.paste(text)
                command.assert_not_called()
                run.assert_not_called()
            self.assertIn("pasteError", self.host.emit_ui.call_args.kwargs)
        self.assertEqual(self.host.window.present.call_count, 2)

    def test_paste_refuses_focus_change(self):
        self.bridge.target = "0x123"
        self.bridge.target_identity = (15, "editor")
        with (
            patch.object(context.shutil, "which", return_value="/bin/tool"),
            patch.object(
                context,
                "_window_info",
                side_effect=[
                    {"address": "0x123", "pid": 15, "class": "editor"},
                    {"address": "0x456", "pid": 20, "class": "other"},
                ],
            ),
            patch.object(context, "_bounded_command"),
            patch.object(context.time, "sleep"),
            patch.object(context.subprocess, "run") as run,
        ):
            self.bridge.paste("hello")
        run.assert_not_called()
        self.assertIn("pasteError", self.host.emit_ui.call_args.kwargs)


if __name__ == "__main__":
    unittest.main()
