"""Isolated tests for the Pulse flow tools. No desktop or GPG access."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import flow_tools as flow


class FlowTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=__import__("os").environ.get("TMPDIR"))
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.apps = root / "applications"
        self.apps.mkdir()
        (self.apps / "editor.desktop").write_text("[Desktop Entry]\nType=Application\nName=Editor\nStartupWMClass=Editor\nExec=editor\n")
        self.patches = patch.multiple(flow, STATE=root / "state", CONFIG=root / "config",
                                      BIN=root / "bin", DESKTOP_DIRS=(self.apps,))
        self.patches.start()
        self.addCleanup(self.patches.stop)
        self.root = root

    def call(self, route, op, **data):
        result = flow.dispatch(route, op, data)
        self.assertNotIn("error", result, result)
        return result

    def test_routes_and_missing_hyprland(self):
        with patch.object(flow, "run", side_effect=ValueError("hyprctl is unavailable")), patch.object(flow, "plugin_list", side_effect=ValueError("offline")):
            for route in flow.ROUTES:
                self.assertIn("title", self.call(route, "open"))
        self.assertIn("error", flow.dispatch("unknown", "open"))

    def test_workflow_build_review_and_run(self):
        self.call("workflows", "append", kind="launch", stepApp="editor.desktop")
        self.call("workflows", "append", kind="workspace", stepWorkspace="3")
        self.call("workflows", "append", kind="notify")
        self.call("workflows", "move", index="2")
        self.call("workflows", "save", name="Morning")
        review = self.call("workflows", "review")
        self.assertIn("Switch to workspace 3", review["rows"][2]["title"])
        digest = review["actions"][0]["data"]["digest"]
        with patch.object(flow, "launch") as launch, patch.object(flow, "hypr_dispatch") as switch, patch.object(flow, "run") as run:
            result = self.call("workflows", "run", digest=digest)
        self.assertEqual(result["title"], "Workflow complete")
        launch.assert_called_once_with("editor.desktop")
        switch.assert_called_once_with("workspace", 3)
        run.assert_called_once_with(["notify-send", "Pulse", "Workflow complete"])
        self.call("workflows", "remove", index="0")
        self.assertIn("error", flow.dispatch("workflows", "run", dict(digest=digest)))

    def test_workflow_rejects_commands_and_bad_ids(self):
        for fields in (dict(kind="command"), dict(kind="launch", stepApp="../../evil"), dict(kind="workspace", stepWorkspace="1;rm")):
            self.assertIn("error", flow.dispatch("workflows", "append", fields))
        self.assertIn("error", flow.dispatch("workflows", "review", {}))

    def test_layout_save_and_restore(self):
        window = dict(address="0x123", mapped=True, pid=1, **{"class": "Editor"},
                      workspace=dict(id=2, name="2"), floating=True, at=[10, 20], size=[500, 400])
        with patch.object(flow, "clients", return_value=[window]):
            self.call("workspaces", "save", name="Desk")
            with patch.object(flow, "hypr_dispatch") as dispatch:
                result = self.call("workspaces", "restore", layout="Desk")
            self.assertEqual(result["title"], "Layout restored")
            self.assertEqual(dispatch.call_count, 3)
            dispatch.assert_any_call("movetoworkspacesilent", "2,address:0x123")

    def test_layout_restore_waits_for_distinct_windows(self):
        first = {"class": "Editor", "address": "0x1"}
        second = dict(first, address="0x2")
        third = dict(first, address="0x3")
        flow.save({"layouts": {"Desk": [dict(app="editor.desktop", workspace=i) for i in [1, 2, 3]]}})
        polls = [[first], [first, second], [first, second, third]]
        with patch.object(flow, "clients", side_effect=polls), patch.object(flow, "launch"), \
             patch.object(flow.time, "sleep"), patch.object(flow, "place_window") as place:
            self.call("workspaces", "restore", layout="Desk")
        self.assertEqual([call.args[0] for call in place.call_args_list], [first, second, third])

    def test_lua_dispatch_validates_targets_and_only_retries_unknown_dispatchers(self):
        with patch.object(flow, "run", return_value="ok") as run:
            flow.hypr_dispatch("movetoworkspacesilent", "special:pulse-focus,address:0xab")
            run.assert_called_once_with(["hyprctl", "dispatch",
                'hl.dsp.window.move({ workspace = "special:pulse-focus", follow = false, window = "address:0xab" })'])
            for arg in ("1,address:0x12;", "2,address:0x1\n", "special:other,address:0x2"):
                with self.assertRaises(ValueError):
                    flow.hypr_dispatch("movetoworkspacesilent", arg)
            self.assertEqual(run.call_count, 1)
        with patch.object(flow, "run", side_effect=[ValueError("Unknown dispatcher"), "ok"]) as run:
            flow.hypr_dispatch("workspace", 3)
            self.assertEqual(run.call_args.args[0], ["hyprctl", "dispatch", "workspace", "3"])
        with patch.object(flow, "run", side_effect=ValueError("timed out")) as run:
            with self.assertRaises(ValueError):
                flow.hypr_dispatch("togglefloating", "address:0x1")
            self.assertEqual(run.call_count, 1)

    def test_focus_hides_and_restores_only_same_window(self):
        window = dict(address="0x123", pid=4, **{"class": "Discord"}, workspace=dict(id=2, name="2"))
        def dispatch(action, arg):
            self.assertEqual(action, "movetoworkspacesilent")
            if arg.startswith("special:"):
                window["workspace"] = dict(id=-99, name="special:pulse-focus")
            else:
                window["workspace"] = dict(id=2, name="2")
        with patch.object(flow, "clients", return_value=[window]), patch.object(flow, "hypr_dispatch", side_effect=dispatch):
            focus = dict(classes=["discord"], windows={})
            flow.hide_distractions(focus)
            self.assertEqual(window["workspace"]["name"], "special:pulse-focus")
            flow.restore_distractions(focus)
            self.assertEqual(window["workspace"]["name"], "2")
            self.assertFalse(focus["windows"])

    def test_focus_pause_resume(self):
        with patch.object(flow, "spawn_watch"), patch.object(flow, "focus_tick", return_value=True):
            self.call("focus", "start", minutes="25", classes="")
            paused = self.call("focus", "pause")
            self.assertIn("remaining", paused["subtitle"])
            self.call("focus", "resume")
            self.call("focus", "stop")
            self.assertEqual(flow.load()["focus"]["status"], "finished")
        self.assertIn("error", flow.dispatch("focus", "start", dict(minutes="999")))

    def test_binding_review_apply_and_remove(self):
        main = flow.CONFIG / "hypr/bindings.lua"
        main.parent.mkdir(parents=True)
        main.write_text("-- Existing user config\n")
        conflict = dict(modmask=64, key="b", description="Old browser")
        def commands(args, **kwargs):
            if args == ["hyprctl", "configerrors"]:
                return ""
            return "ok"
        with patch.object(flow, "live_conflicts", return_value=[conflict]), patch.object(flow, "run", side_effect=commands):
            review = self.call("bindings", "review", key="super+b", choice="browser")
            self.assertIn("Old browser", review["rows"][0]["subtitle"])
            args = review["actions"][0]["data"]
            self.call("bindings", "apply", **args)
            managed = main.with_name("pulse-bindings.lua")
            self.assertIn('o.rebind("SUPER + B"', managed.read_text())
            self.assertIn("dofile(", main.read_text())
            removal = self.call("bindings", "review-remove", key="SUPER + B")
            self.call("bindings", "apply", **removal["actions"][0]["data"])
            self.assertNotIn("o.rebind", managed.read_text())

    def test_binding_rollback_on_invalid_config(self):
        main = flow.CONFIG / "hypr/bindings.lua"
        main.parent.mkdir(parents=True)
        main.write_text("-- original\n")
        with patch.object(flow, "run", side_effect=lambda args, **kw: "bad syntax" if args[-1] == "configerrors" else "ok"):
            with self.assertRaises(ValueError):
                flow.apply_shortcuts({"SUPER + B": "browser"})
        self.assertEqual(main.read_text(), "-- original\n")
        self.assertFalse(main.with_name("pulse-bindings.lua").exists())

    def test_launcher_is_managed_and_safe(self):
        with patch.object(flow, "plugin_list", return_value=[]):
            self.call("extensions", "create", name="My Editor", app="editor.desktop")
            path = flow.BIN / "pulse-launch-my-editor"
            self.assertIn("exec gtk-launch 'editor.desktop'", path.read_text())
            self.assertTrue(path.stat().st_mode & 0o100)
            self.call("extensions", "remove", name="My Editor")
            self.assertFalse(path.exists())
        self.assertIn("error", flow.dispatch("extensions", "create", dict(name="Bad", app="x;evil")))

    def test_backup_excludes_private_data_and_restores_only_portable_settings(self):
        folder = self.root / "sync"
        folder.mkdir()
        flow.save(dict(workflows={"Morning": [dict(kind="notify", secret="never")]},
                       layouts={}, focus=dict(token="private"), chats=["private"], shortcuts={"private": "private"}))
        def crypt(raw, password, decrypt=False):
            if password != "test password":
                raise ValueError("Bad passphrase")
            if decrypt:
                if not raw.startswith(b"encrypted:"):
                    raise ValueError("Invalid ciphertext")
                return raw[len(b"encrypted:"):]
            return b"encrypted:" + raw
        with patch.object(flow, "gpg_crypt", side_effect=crypt):
            self.call("sync", "backup", folder=str(folder), password="test password")
            raw = (folder / flow.BACKUP_NAME).read_bytes()
            for private in (b"secret", b"private", b"chats", b"shortcuts"):
                self.assertNotIn(private, raw)
            flow.save(dict(workflows={}, layouts={}, focus={"status": "paused"}))
            self.call("sync", "restore", folder=str(folder), password="test password")
            self.assertEqual(flow.load()["focus"]["status"], "paused")
            self.assertEqual(flow.load()["workflows"]["Morning"], [{"kind": "notify"}])
            self.assertIn("error", flow.dispatch("sync", "restore", dict(folder=str(folder), password="wrong")))

    def test_backup_rejects_unrelated_file_and_symlink(self):
        folder = self.root / "sync"
        folder.mkdir()
        target = self.root / "unrelated"
        target.write_bytes(b"unrelated")
        (folder / flow.BACKUP_NAME).symlink_to(target)
        self.assertIn("error", flow.dispatch("sync", "backup", dict(folder=str(folder), password="test password")))
        self.assertEqual(target.read_bytes(), b"unrelated")

    def test_gpg_passphrase_never_appears_in_arguments(self):
        with patch.object(flow, "run", return_value=b"cipher") as run:
            self.assertEqual(flow.gpg_crypt(b"plain", "test password"), b"cipher")
            args, kwargs = run.call_args
            self.assertNotIn("test password", args[0])
            self.assertEqual(kwargs["input"], b"plain")
            self.assertIn("--passphrase-fd", args[0])


if __name__ == "__main__":
    unittest.main()
