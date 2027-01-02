"""Desktop controls are tested with a temporary home and mocked processes."""

import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import desktop_tools as desktop


class DesktopTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.home = Path(self.temp.name)
        env = patch.dict(os.environ, {
            "HOME": str(self.home),
            "XDG_CONFIG_HOME": str(self.home / ".config"),
            "XDG_STATE_HOME": str(self.home / ".local/state"),
            "OMARCHY_PATH": str(self.home / "stock"),
        })
        env.start()
        self.addCleanup(env.stop)
        guard = patch.object(desktop.subprocess, "run", side_effect=AssertionError("Unexpected process"))
        guard.start()
        self.addCleanup(guard.stop)
        desktop.thumbnail.cache_clear()

    def test_catalog_and_unknown_actions_are_safe(self):
        catalog = desktop.dispatch("settings")
        routes = {row["action"]["route"] for row in catalog["rows"] if "route" in row["action"]}
        self.assertEqual(routes, set(desktop.ROUTES) - {"settings"})
        with patch.object(desktop, "run") as run:
            self.assertIn("error", desktop.dispatch("bad", "open"))
            self.assertIn("error", desktop.dispatch("settings", "set", {"setting": "$(touch x)"}))
            self.assertIn("error", desktop.dispatch("audio", "anything"))
            run.assert_not_called()

    def test_theme_palette_and_apply_validate_against_available_themes(self):
        folder = self.home / "stock/themes/test-theme"
        folder.mkdir(parents=True)
        (folder / "colors.toml").write_text('background = "#123456"\naccent = "#abcdef"\n')
        with patch.object(desktop, "om", return_value="test-theme\n") as om:
            result = desktop.dispatch("appearance.theme")
            self.assertTrue(result["rows"][0]["image"].startswith("data:image/svg+xml;base64,"))
            om.reset_mock()
            failure = desktop.dispatch("appearance.theme", "apply", {"name": "unlisted"})
            self.assertIn("error", failure)
            om.assert_called_once_with("theme", "list", "--folders")
            om.reset_mock()
            result = desktop.dispatch("appearance.theme", "apply", {"name": "test-theme"})
            self.assertEqual(result["note"], "Theme applied.")
            om.assert_any_call("theme", "set", "test-theme", timeout=90)
        self.assertEqual(desktop.palette({"background": '"/><script>'}), "")

    def test_backgrounds_reject_paths_outside_current_theme(self):
        config, current, _ = desktop.roots()
        (current / "theme/backgrounds").mkdir(parents=True)
        (current / "theme.name").write_text("test")
        image = current / "theme/backgrounds/a.png"
        image.write_bytes(b"image")
        private = self.home / "private.png"
        private.write_bytes(b"private")
        (current / "theme/backgrounds/link.png").symlink_to(private)
        found = desktop.backgrounds()
        self.assertEqual([item[0] for item in found.values()], ["a.png"])
        key = next(iter(found))
        with patch.object(desktop, "thumbnail", return_value="data:image/jpeg;base64,AAAA"), patch.object(desktop, "om") as om:
            result = desktop.dispatch("appearance.background", "apply", {"id": key})
            self.assertEqual(result["note"], "Background set.")
            om.assert_called_once_with("theme", "bg", "set", str(image), timeout=30)
            om.reset_mock()
            self.assertIn("error", desktop.dispatch("appearance.background", "apply", {"id": str(private)}))
            om.assert_not_called()

    def test_background_previews_are_lazy_and_invalidate_on_change(self):
        _, current, _ = desktop.roots()
        folder = current / "theme/backgrounds"
        folder.mkdir(parents=True)
        (current / "theme.name").write_text("test")
        image = folder / "01-winding-road.webp"
        image.write_bytes(b"test")
        with patch.dict(os.environ, XDG_CACHE_HOME=str(self.home / "cache")), patch.object(
            desktop, "thumbnail", return_value="data:image/jpeg;base64,AAAA"
        ) as decode:
            row = desktop.background_view()["rows"][0]
            self.assertEqual(row["title"], "Winding Road")
            self.assertEqual(desktop.background_preview(str(image)), "")
            decode.assert_not_called()
            key = row["preview"]
            for _ in range(2):
                self.assertEqual(desktop.background_preview(key), decode.return_value)
            self.assertEqual(decode.call_count, 1)
            image.write_bytes(b"new version")
            desktop.background_preview(key)
            self.assertEqual(decode.call_count, 2)
            image.unlink()
            self.assertEqual(desktop.background_preview(key), "")

    def test_wifi_password_uses_stdin_and_never_returns_in_errors(self):
        network = {"ssid": "Cafe: Guest", "security": "WPA2", "known": False}
        def command(*args, **kwargs):
            if args[:3] == ("network", "wifi", "list"):
                return json.dumps([network])
            if args[:3] == ("network", "wifi", "connect"):
                self.assertEqual(args[-2:], ("--", "Cafe: Guest"))
                self.assertNotIn("secret-password", args)
                self.assertEqual(kwargs["stdin"], "secret-password\n")
                raise desktop.ToolError("Failed with secret-password")
            self.fail(f"Unexpected operation {args}")
        with patch.object(desktop, "om", side_effect=command):
            selected = desktop.dispatch("wifi", "select", {"ssid": network["ssid"]})
            self.assertEqual(selected["fields"][0]["type"], "password")
            self.assertNotIn("value", selected["fields"][0])
            result = desktop.dispatch("wifi", "connect", {"ssid": network["ssid"], "password": "secret-password"})
            self.assertNotIn("secret-password", json.dumps(result))
            self.assertIn("[redacted]", result["error"])

    def test_wifi_revalidates_network_and_rejects_multiline_credentials(self):
        with patch.object(desktop, "om", return_value='[{"ssid":"known"}]') as om:
            self.assertIn("error", desktop.dispatch("wifi", "connect", {"ssid": "unknown"}))
            self.assertIn("error", desktop.dispatch("wifi", "connect", {"ssid": "known", "password": "a\nb"}))
            self.assertTrue(all(call.args[:3] == ("network", "wifi", "list") for call in om.call_args_list))

    def test_service_restart_and_logs_only_accept_current_user_units(self):
        units = {"example.service": {"active": "active", "description": "Example"}}
        with patch.object(desktop, "services", return_value=units), patch.object(desktop, "run", return_value="log") as run:
            self.assertIn("error", desktop.dispatch("services", "restart", {"unit": "--system"}))
            run.assert_not_called()
            self.assertEqual(desktop.dispatch("services", "log", {"unit": "example.service"})["text"], "log")
            run.assert_called_once_with(["journalctl", "--user", "-u", "example.service", "-n", "150", "--no-pager", "-o", "short"])
            run.reset_mock()
            result = desktop.dispatch("services", "restart", {"unit": "example.service"})
            self.assertIn("restarted", result["note"])
            run.assert_called_once_with(["systemctl", "--user", "restart", "example.service"], timeout=45)

    def test_privileged_commands_come_from_fixed_catalog(self):
        result = desktop.dispatch("install", "review", {"key": "browser/firefox"})
        self.assertEqual(result["terminal"], "omarchy install browser firefox")
        self.assertIn("Enter", result["note"])
        self.assertIn("error", desktop.dispatch("install", "review", {"key": "browser/firefox; touch x"}))
        self.assertEqual(desktop.dispatch("updates", "review")["terminal"], "omarchy update")
        self.assertIn("error", desktop.dispatch("remove", "review", {"key": "terminal/foot"}))

    def test_diagnostics_require_explicit_action_and_never_use_sudo(self):
        with patch.object(desktop, "run", return_value="diagnostic output") as run:
            self.assertIn("actions", desktop.dispatch("doctor"))
            run.assert_not_called()
            result = desktop.dispatch("doctor", "diagnose")
            self.assertEqual(result["text"], "diagnostic output")
            run.assert_called_once_with(["omarchy-debug", "--no-sudo", "--print"], timeout=120)

    def test_missing_tool_is_an_inline_error(self):
        with patch.object(desktop, "run", side_effect=desktop.ToolError("omarchy is not installed.")):
            self.assertEqual(desktop.dispatch("appearance.theme")["error"], "omarchy is not installed.")

    def test_bluetooth_rejects_unlisted_device(self):
        with patch.object(desktop, "bluetooth_devices", return_value=[]), patch.object(desktop, "om") as om:
            self.assertIn("error", desktop.dispatch("bluetooth", "forget", {"address": "00:11:22:33:44:55"}))
            om.assert_not_called()

    def test_notifications_read_history_without_executing_payloads(self):
        path = self.home / ".local/state/omarchy/notifications/history.json"
        path.parent.mkdir(parents=True)
        path.write_text(json.dumps([{"summary": "Notice", "app": "Test", "body": "<script>bad</script>"}]))
        with patch.object(desktop, "run", return_value="off") as run:
            result = desktop.dispatch("notifications")
            self.assertEqual(result["rows"][0]["title"], "Notice")
            self.assertEqual(result["rows"][0]["detail"], "<script>bad</script>")
            run.assert_called_once_with(["omarchy-shell", "notifications", "isDnd"])

    def test_process_errors_are_bounded(self):
        fake = subprocess.CompletedProcess(["omarchy"], 1, "", "x" * 3000)
        with patch.object(desktop.subprocess, "run", return_value=fake):
            with self.assertRaises(desktop.ToolError) as error:
                desktop.run(["omarchy", "theme", "list"])
            self.assertLessEqual(len(str(error.exception)), 1200)


if __name__ == "__main__":
    unittest.main()
