#!/usr/bin/python3
"""Pure guardian regression tests: no desktop, D-Bus, process or monitor access."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import tempfile
from types import SimpleNamespace
import subprocess
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[4]
spec = importlib.util.spec_from_file_location("exclusive", ROOT / "src_assets/linux/assets/kwin-exclusive.py")
exclusive = importlib.util.module_from_spec(spec)
spec.loader.exec_module(exclusive)
IDENTITY = {"boot": "current-boot", "session": "current-kwin", "socket": [1, 2]}


def output(name="DP-1", enabled=True, priority=1):
    """A connector with mode IDs that are intentionally separate from geometry."""
    return {"name": name, "id": 1, "enabled": enabled, "connected": True,
            "pos": {"x": 100, "y": 0}, "rotation": 1, "scale": 1.25,
            "priority": priority, "replicationSource": 0, "currentModeId": "7",
            "preferredModes": ["7"],
            "modes": [{"id": "7", "size": {"width": 1920, "height": 1080}, "refreshRate": 59.94}]}


def recovery_state():
    """A saved active recovery from the same fake compositor session."""
    return {"version": 2, "identity": dict(IDENTITY),
            "outputs": exclusive.snapshot_outputs([output()]),
            "windows": [{"id": "saved-window", "output": "DP-1", "geometry": {"x": 150, "y": 100, "width": 600, "height": 400},
                         "maximized": 0, "fullscreen": False, "minimized": False}], "plasma": None}


class ExclusiveTest(unittest.TestCase):
    """Check semantic restore, durable snapshots and degraded recovery."""

    def setUp(self):
        patcher = patch.object(exclusive.Guardian, "cursor_target", return_value=None)
        patcher.start()
        self.addCleanup(patcher.stop)
        patcher = patch.object(exclusive, "plasma_snapshot", return_value=None)
        patcher.start()
        self.addCleanup(patcher.stop)
        patcher = patch.object(exclusive, "recovery_identity", return_value=IDENTITY)
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_resize_refits_without_replacing_snapshot_or_panel_heights(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            guardian = exclusive.Guardian(path, None)
            guardian.state = recovery_state()
            guardian.state["policy"] = "mirror"
            guardian.active_output = "Virtual-Sunshine-test"
            exclusive.atomic_save(path, guardian.state)
            before = path.read_bytes()
            physical, target = output(), output(guardian.active_output)
            target.update(id=2, pos={"x": 0, "y": 0})
            physical.update(priority=2, replicationSource=2)
            with patch.object(exclusive, "outputs", return_value=[physical, target]), \
                    patch.object(exclusive, "doctor"), patch.object(exclusive, "replication"), \
                    patch.object(guardian, "script", return_value=True) as script, \
                    patch.object(guardian, "prepare") as prepare, patch.object(guardian, "move_plasma") as plasma:
                guardian.resize(guardian.active_output)
                prepare.assert_not_called()
                plasma.assert_not_called()
                self.assertIn("setMaximize(true,true)", script.call_args[0][0])
                self.assertIn("pending[String(w.internalId)]", script.call_args[0][0])
            self.assertEqual(path.read_bytes(), before)

    @unittest.skipUnless(shutil.which("node"), "JavaScript replay requires node")
    def test_phone_fit_waits_for_output_and_maximize_and_bounds_unresponsive_clients(self):
        """Replay delayed Wayland states, later client sizes, dialogs and hidden windows."""
        with tempfile.TemporaryDirectory() as directory:
            guardian = exclusive.Guardian(Path(directory) / "state.json", None)
            with patch.object(guardian, "script", return_value=True) as script:
                guardian.fit_windows("Virtual-Porta-test")
            self.assertTrue(script.call_args.kwargs["keep"])
            replay = r"""
const assert=require('node:assert/strict');
const code=require('node:fs').readFileSync(0,'utf8'), timers=[], queued=[];
const area={x:0,y:0,width:720,height:1560}, physical={name:'physical'}, target={name:'Virtual-Porta-test',geometry:area};
const KWin={MaximizeArea:0};
let tick=0, added, result, available=false;
function QTimer(){this.timeout={connect:f=>this.callback=f};this.start=()=>timers.push(this);}
function rect(g){return {...g};}
function screen(){return available ? target : undefined;}
function report(value){result=value;}
function client(id,options={}) {
 let geometry={x:1600,y:100,width:600,height:800}, queuedMax=false;
 const w={internalId:id,output:physical,maximizeMode:0,fullScreen:false,normalWindow:true,
  resizeable:true,maximizable:true,minimized:false,writes:0,normalWrites:0,...options,
  get frameGeometry(){return {...geometry};},
  set frameGeometry(g){if(this.maximizeMode!==3)++this.normalWrites;geometry={...g};},
  setMaximize(v,h){
   assert.equal(this.output,target,'maximize used the old monitor');
   assert.equal(v,true);assert.equal(h,true);++this.writes;
   if(id==='stuck' || queuedMax)return;
   queuedMax=true;
   queued.push({at:tick+7,apply:()=>{this.maximizeMode=3;geometry={...area};}});
  },
  lateClientSize(){geometry={x:0,y:0,width:1100,height:800};}
 };
 return w;
}
const clients=[client('small'),client('stuck'),client('hidden',{minimized:true}),
 client('dragged',{move:true}),client('dialog',{normalWindow:false}),
 client('partial',{maximizeMode:1}),client('fullscreen',{fullScreen:true}),
 client('locked',{maximizable:false})];
function windows(){return clients;}
const workspace={clientArea:()=>area,windowAdded:{connect:f=>added=f},sendClientToScreen(w,s){
 ++w.writes;
 if(!w.routing){w.routing=true;queued.push({at:tick+2,apply:()=>{w.output=s;}});}
}};
eval(code);
assert.equal(result,true,'connect must acknowledge before clients converge');
assert.equal(clients[0].writes,0,'output does not exist yet');
available=true;
for(tick=1;tick<=45;++tick){
 for(const job of queued.filter(j=>j.at===tick))job.apply();
 timers[0].callback();
 if(tick===5)assert.equal(clients[0].maximizeMode,0);
 if(tick===14)clients[0].lateClientSize();
}
assert.equal(clients[0].maximizeMode,3,'small normal window never maximized');
assert.deepEqual(clients[0].frameGeometry,area,'late client resize escaped the viewport');
assert.equal(clients[0].normalWrites,0,'normal preferred size was clamped');
assert.equal(clients[5].maximizeMode,3,'partial maximization was not completed');
assert.equal(clients[2].writes,0,'hidden client was reconfigured');
assert.equal(clients[3].writes,0,'user drag was overwritten');
assert.equal(clients[4].maximizeMode,0,'dialog was maximized');
assert.equal(clients[4].frameGeometry.x,120,'offscreen dialog was not clamped');
assert.equal(clients[6].maximizeMode,0,'fullscreen state was changed');
assert.equal(clients[7].maximizeMode,0,'rule-locked window was maximized');
assert.equal(clients[7].frameGeometry.x,120,'rule-locked window was not clamped');
const writes=clients.map(w=>w.writes);
for(tick=46;tick<=80;++tick)timers[0].callback();
assert.deepEqual(clients.map(w=>w.writes),writes,'unresponsive client retries were unbounded');
const fresh=client('new');clients.push(fresh);added(fresh);
for(tick=81;tick<=96;++tick){for(const job of queued.filter(j=>j.at===tick))job.apply();timers[0].callback();}
assert.equal(fresh.maximizeMode,3,'new window missed phone fitting');
"""
            result = subprocess.run(["node", "-e", replay], input=script.call_args.args[0], capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_phone_fit_starts_after_layout_and_panels(self):
        with tempfile.TemporaryDirectory() as directory:
            guardian = exclusive.Guardian(Path(directory) / "state.json", None)
            guardian.state = recovery_state()
            physical, target = output(), output("Virtual-Porta-test")
            target.update(id=2, pos={"x": 0, "y": 0})
            physical.update(priority=2, replicationSource=2)
            steps = []
            with patch.object(exclusive, "outputs", return_value=[physical, target]), \
                    patch.object(exclusive, "doctor", side_effect=lambda _: steps.append("outputs")), \
                    patch.object(exclusive, "replication", side_effect=lambda _: steps.append("mirrors")), \
                    patch.object(guardian, "prepare"), \
                    patch.object(guardian, "move_plasma", side_effect=lambda *_: steps.append("panels")), \
                    patch.object(guardian, "fit_windows", side_effect=lambda _: steps.append("windows")):
                guardian.enter(target["name"])
            self.assertEqual(steps, ["outputs", "mirrors", "panels", "windows"])

    def test_resize_requires_active_owner_without_desktop_access(self):
        with tempfile.TemporaryDirectory() as directory:
            guardian = exclusive.Guardian(Path(directory) / "state.json", None)
            with patch.object(exclusive, "outputs") as outputs:
                with self.assertRaises(RuntimeError):
                    guardian.resize("Virtual-Sunshine-test")
                guardian.state = recovery_state()
                guardian.active_output = "Virtual-Sunshine-other"
                with self.assertRaises(RuntimeError):
                    guardian.resize("Virtual-Sunshine-test")
                outputs.assert_not_called()

    def test_snapshot_excludes_owned_outputs_and_no_window_content(self):
        saved = exclusive.snapshot_outputs([output(), output("Virtual-Sunshine-test")])
        self.assertEqual([o["name"] for o in saved], ["DP-1"])
        self.assertNotIn("modes", saved[0])
        self.assertEqual(saved[0]["mode"]["refreshRate"], 59.94)

    def test_refuses_disabled_original_or_no_original(self):
        live = output(enabled=False)
        with self.assertRaises(RuntimeError):
            exclusive.snapshot_outputs([live])
        with self.assertRaises(RuntimeError):
            exclusive.snapshot_outputs([output("Virtual-Sunshine-test")])

    def test_replication_snapshot_uses_connector_names_not_unstable_ids(self):
        first, second = output(), output("HDMI-A-1", priority=2)
        second["id"] = 2
        first["replicationSource"] = 2
        saved = exclusive.snapshot_outputs([first, second])
        self.assertEqual(saved[0]["replication"], "HDMI-A-1")

    def test_restore_resolves_mode_ids_and_keeps_fractional_scale(self):
        live = output()
        saved = exclusive.snapshot_outputs([live])
        live["id"] = 9
        live["modes"][0]["id"] = live["currentModeId"] = "changed"
        args = exclusive.restore_args(saved, [live])
        self.assertIn("output.9.mode.changed", args)
        self.assertIn("output.9.scale.1.25", args)
        self.assertIn("output.9.position.100,0", args)
        self.assertTrue(exclusive.restored(saved, [live]))
        self.assertFalse(any("disable" in arg or "dpms" in arg for arg in args))

    def test_emergency_restore_without_snapshot_needs_no_desktop(self):
        with tempfile.TemporaryDirectory() as directory:
            env = os.environ.copy()
            env.update(XDG_STATE_HOME=directory, XDG_RUNTIME_DIR=directory,
                       WAYLAND_DISPLAY="not-a-session", DBUS_SESSION_BUS_ADDRESS="unix:path=" + directory + "/not-a-bus")
            result = subprocess.run([sys.executable, str(Path(exclusive.__file__)), "restore"], env=env, capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_readback_rejects_silent_mode_scale_priority_or_position_failure(self):
        saved = exclusive.snapshot_outputs([output()])
        for key, value in [("scale", 1), ("priority", 2), ("enabled", False),
                           ("pos", {"x": 0, "y": 0}), ("rotation", 2)]:
            changed = output()
            changed[key] = value
            self.assertFalse(exclusive.restored(saved, [changed]), key)
        changed = output()
        changed["modes"][0]["size"] = {"width": 1280, "height": 720}
        self.assertFalse(exclusive.restored(saved, [changed]))

    def test_preferred_fallback_enables_physical_outputs_only(self):
        live = [output(enabled=False), output("Virtual-Sunshine-test")]
        args = exclusive.fallback_args(live)
        self.assertIn("output.1.enable", args)
        self.assertIn("output.1.mode.7", args)
        self.assertEqual(sum(a.endswith(".enable") for a in args), 1)

    def test_persisted_snapshot_has_private_mode_and_is_not_replaced_on_reconnect(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            guardian = exclusive.Guardian(path, None)
            with patch.object(exclusive, "outputs", return_value=[output()]), patch.object(guardian, "script", return_value=[]):
                guardian.prepare()
                original = path.read_bytes()
                guardian.prepare()
            self.assertEqual(path.read_bytes(), original)
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)
            self.assertEqual(json.loads(original)["windows"], [])

    def test_failed_persistence_never_runs_an_output_transaction(self):
        with tempfile.TemporaryDirectory() as directory:
            guardian = exclusive.Guardian(Path(directory) / "state.json", None)
            with patch.object(exclusive, "outputs", return_value=[output()]), patch.object(guardian, "script", return_value=[]) as script, patch.object(exclusive, "atomic_save", side_effect=OSError("disk full")), patch.object(exclusive, "doctor") as doctor:
                with self.assertRaises(OSError):
                    guardian.prepare()
                self.assertIsNone(guardian.state)
                script.assert_called_once()  # Only the read-only window snapshot.
                doctor.assert_not_called()

    def test_rejected_exact_restore_falls_back_and_retains_snapshot(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            exclusive.atomic_save(path, recovery_state())
            guardian = exclusive.Guardian(path, None)
            wrong = output()
            wrong["pos"] = {"x": 0, "y": 0}
            with patch.object(guardian, "unload"), patch.object(guardian, "recover_desktop") as desktop, patch.object(exclusive, "outputs", return_value=[wrong]), patch.object(exclusive, "doctor") as doctor:
                with self.assertRaisesRegex(RuntimeError, "snapshot retained"):
                    guardian.restore()
            self.assertTrue(path.exists())
            self.assertEqual(doctor.call_count, 2)
            self.assertIn("output.1.enable", doctor.call_args.args[0])
            desktop.assert_called_once()
            self.assertEqual(json.loads(path.read_text())["output_recovery"], "degraded")

    def test_corrupt_snapshot_has_no_session_authority_and_is_archived(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            path.write_text("{interrupted disk write")
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "unload") as unload, patch.object(exclusive, "doctor") as doctor:
                guardian.restore()
            self.assertFalse(path.exists())
            self.assertEqual(next(Path(directory).glob("state.stale-*.json")).read_text(), "{interrupted disk write")
            doctor.assert_not_called()
            unload.assert_not_called()

    def test_foreign_boot_or_compositor_never_changes_current_layout(self):
        for key in ("boot", "session"):
            with self.subTest(key=key), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "state.json"
                state = recovery_state()
                state["identity"][key] = "previous"
                exclusive.atomic_save(path, state)
                guardian = exclusive.Guardian(path, None)
                with patch.object(exclusive, "doctor") as doctor, patch.object(guardian, "unload") as unload:
                    guardian.restore()
                doctor.assert_not_called()
                unload.assert_not_called()
                self.assertFalse(path.exists())
                self.assertEqual(len(list(Path(directory).glob("state.stale-*.json"))), 1)

    def test_persistent_window_mismatch_detaches_originals_and_next_guardians_prepare(self):
        """Unresponsive originals survive every guardian without blocking new sessions."""
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            original = recovery_state()
            exclusive.atomic_save(path, original)
            for restart in range(3):
                guardian = exclusive.Guardian(path, None)
                with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), \
                        patch.object(exclusive, "doctor"), patch.object(guardian, "script", return_value=False):
                    guardian.recover_previous()
                    guardian.restore()  # EOF must not replay or delete pending originals.
                archives = list(Path(directory).glob("state.windows-pending-*.json"))
                self.assertEqual(len(archives), restart + 1)
                for archive in archives:
                    retained = json.loads(archive.read_text())
                    self.assertEqual(retained["windows"], original["windows"])
                    self.assertEqual(retained["output_recovery"], "exact")
                    self.assertNotIn("window_abandoned", retained)
                    self.assertEqual(archive.stat().st_mode & 0o777, 0o600)
                self.assertFalse(path.exists())
                self.assertIsNone(guardian.state)
                with patch.object(exclusive, "outputs", return_value=[output()]), \
                        patch.object(guardian, "script", return_value=original["windows"]):
                    guardian.prepare()
                self.assertNotIn("output_recovery", json.loads(path.read_text()))
                self.assertEqual(json.loads(path.read_text())["windows"], original["windows"])

    def test_pending_archive_rename_or_sync_failure_keeps_active_transaction(self):
        for failure in ("rename", "sync"):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "state.json"
                exclusive.atomic_save(path, recovery_state())
                guardian = exclusive.Guardian(path, None)
                with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), \
                        patch.object(exclusive, "doctor"), patch.object(guardian, "restore_windows", side_effect=exclusive.PendingWindowsError(["saved-window"])):
                    # Output intent and exact-result persistence precede archival.
                    sync = patch.object(exclusive, "sync_directory", side_effect=[None, None, OSError("sync failed"), None])
                    replace = Path.replace
                    def rename_active(source, destination):
                        if source == path:
                            raise OSError("rename failed")
                        return replace(source, destination)
                    rename = patch.object(Path, "replace", autospec=True, side_effect=rename_active)
                    with (sync if failure == "sync" else rename):
                        with self.assertRaises(OSError):
                            guardian.restore()
                self.assertTrue(path.exists())
                self.assertIsNotNone(guardian.state)
                self.assertFalse(list(Path(directory).glob("state.windows-pending-*.json")))
                with self.assertRaisesRegex(RuntimeError, "Previous recovery is incomplete"):
                    guardian.prepare()

    def test_non_window_failures_cannot_detach_pending_originals(self):
        for failure in ("plasma", "panel", "readback", "window-script", "window-save", "closing", "identity"):
            with self.subTest(failure=failure), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "state.json"
                original = recovery_state()
                exclusive.atomic_save(path, original)
                guardian = exclusive.Guardian(path, None)
                with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), \
                        patch.object(exclusive, "doctor"), patch.object(guardian, "script", return_value=False):
                    if failure == "plasma":
                        error = patch.object(guardian, "restore_plasma", side_effect=RuntimeError("missing Plasma assignment"))
                    elif failure == "panel":
                        error = patch.object(guardian, "restore_panel_heights", side_effect=RuntimeError("panel restore failed"))
                    elif failure == "readback":
                        error = patch.object(exclusive, "restored", side_effect=[True, False])
                    elif failure == "window-script":
                        error = patch.object(guardian, "script", side_effect=RuntimeError("window script not acknowledged"))
                    elif failure == "window-save":
                        error = patch.object(guardian, "restore_windows_attempt", side_effect=OSError("snapshot write failed"))
                    elif failure == "identity":
                        error = patch.object(exclusive, "recovery_identity", side_effect=RuntimeError("identity unavailable"))
                    else:
                        error = patch.object(exclusive, "operation_timeout", side_effect=exclusive.SessionClosingError("closing"))
                    with error, self.assertRaises((RuntimeError, OSError)):
                        guardian.recover_previous()
                self.assertTrue(path.exists())
                retained = json.loads(path.read_text())
                self.assertEqual(retained["windows"], original["windows"])
                self.assertFalse(list(Path(directory).glob("state.windows-pending-*.json")))
                if retained.get("output_recovery"):
                    with self.assertRaisesRegex(RuntimeError, "Previous recovery is incomplete"):
                        guardian.prepare()

    def test_interrupted_output_transaction_reconciles_successful_live_readback(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            state = recovery_state()
            state["output_recovery"] = "restoring"
            exclusive.atomic_save(path, state)
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), patch.object(exclusive, "doctor") as doctor, patch.object(guardian, "script", return_value=True):
                guardian.recover_previous()
            doctor.assert_not_called()
            self.assertFalse(path.exists())

    def test_interrupted_or_degraded_output_restore_retries_in_same_session(self):
        for marker in ("restoring", "degraded"):
            with self.subTest(marker=marker), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "state.json"
                state = recovery_state()
                state["output_recovery"] = marker
                exclusive.atomic_save(path, state)
                guardian = exclusive.Guardian(path, None)
                wrong = output()
                wrong["pos"] = {"x": 0, "y": 0}
                live = [wrong]
                def apply(args):
                    live[:] = [output()]
                with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", side_effect=lambda: live), patch.object(exclusive, "doctor", side_effect=apply) as doctor, patch.object(guardian, "script", return_value=True):
                    guardian.recover_previous()
                doctor.assert_called_once()
                self.assertFalse(path.exists())

    def test_interrupted_or_degraded_recovery_with_unplugged_replication_source(self):
        """An unplugged saved source must not bypass physical fallback recovery."""
        for marker in ("restoring", "degraded"):
            with self.subTest(marker=marker), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "state.json"
                physical, source = output(), output("HDMI-A-1", priority=2)
                source["id"] = 2
                physical["replicationSource"] = source["id"]
                state = recovery_state()
                state["outputs"] = exclusive.snapshot_outputs([physical, source])
                state["output_recovery"] = marker
                exclusive.atomic_save(path, state)
                guardian = exclusive.Guardian(path, None)
                live = [output()]
                self.assertFalse(exclusive.restored(state["outputs"], live))
                with patch.object(guardian, "unload"), patch.object(guardian, "recover_desktop") as desktop, \
                        patch.object(exclusive, "outputs", return_value=live), patch.object(exclusive, "doctor") as doctor, \
                        patch.object(exclusive, "replication"):
                    with self.assertRaisesRegex(RuntimeError, "Degraded desktop recovery completed"):
                        guardian.restore()
                doctor.assert_called_once_with(exclusive.fallback_args(live))
                self.assertIn("output.1.enable", doctor.call_args.args[0])
                desktop.assert_called_once()
                self.assertEqual(json.loads(path.read_text())["output_recovery"], "degraded")

    def test_recovery_readback_failure_still_retries_exact_restore(self):
        """A failed initial query or property read cannot prevent a restore attempt."""
        for marker in ("restoring", "degraded"):
            for failure in ("outputs", "restored"):
                with self.subTest(marker=marker, failure=failure), tempfile.TemporaryDirectory() as directory:
                    path = Path(directory) / "state.json"
                    state = recovery_state()
                    state["output_recovery"] = marker
                    exclusive.atomic_save(path, state)
                    guardian = exclusive.Guardian(path, None)
                    calls = 0
                    original = getattr(exclusive, failure)

                    def readback(*args):
                        nonlocal calls
                        calls += 1
                        if calls == 1:
                            raise RuntimeError("readback failed")
                        return [output()] if failure == "outputs" else original(*args)

                    with patch.object(guardian, "unload"), patch.object(guardian, "script", return_value=True), \
                            patch.object(exclusive, "outputs", return_value=[output()]), \
                            patch.object(exclusive, failure, side_effect=readback), patch.object(exclusive, "doctor") as doctor:
                        guardian.restore()
                    doctor.assert_called_once()
                    self.assertFalse(path.exists())

    def test_successful_deletion_syncs_directory_after_unlink(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            exclusive.atomic_save(path, recovery_state())
            guardian = exclusive.Guardian(path, None)
            observed = []
            with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), patch.object(exclusive, "doctor"), patch.object(guardian, "script", return_value=True), patch.object(exclusive, "sync_directory", side_effect=lambda _: observed.append(path.exists())):
                guardian.restore()
            self.assertEqual(observed, [True, True, True, False])

    def test_output_phase_retains_snapshot_and_defers_final_window_configures(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            exclusive.atomic_save(path, recovery_state())
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), patch.object(exclusive, "doctor"), patch.object(guardian, "restore_windows") as windows:
                guardian.restore(finish=False)
            windows.assert_not_called()
            self.assertTrue(path.exists())
            self.assertEqual(json.loads(path.read_text())["output_recovery"], "exact")

    def test_completed_windows_are_not_replayed_but_pending_windows_survive_restart(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            state = recovery_state()
            state["windows"].append(dict(state["windows"][0], id="still-pending"))
            exclusive.atomic_save(path, state)
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "script", return_value={"completed": ["saved-window"], "mismatches": ["still-pending"]}) as attempts:
                for _ in range(2):
                    with self.assertRaisesRegex(RuntimeError, "Window restore incomplete"):
                        guardian.restore_windows(guardian.state)
            attempts.assert_called_once()
            self.assertEqual(json.loads(path.read_text())["window_recovery"], ["saved-window"])
            self.assertNotIn("window_abandoned", json.loads(path.read_text()))
            restarted = exclusive.Guardian(path, None)
            with patch.object(restarted, "script", return_value=True) as script:
                restarted.restore_windows(restarted.state)
            script.assert_called_once()
            code = script.call_args.args[0]
            self.assertNotIn('"id": "saved-window"', code)
            self.assertIn('"id": "still-pending"', code)
            self.assertEqual(restarted.state["window_recovery"], ["saved-window", "still-pending"])

    def test_failed_window_and_plasma_restore_retains_originals_without_replaying_windows(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            state = recovery_state()
            state["windows"].append(dict(state["windows"][0], id="slow-window"))
            exclusive.atomic_save(path, state)
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), patch.object(exclusive, "doctor"), patch.object(guardian, "script", return_value={"completed": ["saved-window"], "mismatches": ["slow-window"]}) as script, patch.object(guardian, "restore_plasma", side_effect=RuntimeError("Plasma mismatch")):
                for _ in range(2):
                    with self.assertRaisesRegex(RuntimeError, "Plasma mismatch"):
                        guardian.restore()
            script.assert_called_once()
            self.assertEqual(json.loads(path.read_text())["window_recovery"], ["saved-window"])
            self.assertNotIn("window_abandoned", json.loads(path.read_text()))

    def test_script_without_acknowledgement_uses_total_window_budget(self):
        """A stuck client/script cannot spend five seconds per D-Bus operation."""
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            exclusive.atomic_save(path, recovery_state())
            reporter = SimpleNamespace(name="test", pending={})
            guardian = exclusive.Guardian(path, reporter)
            clock = [0.0]
            timeouts = []

            def command(*args, **kwargs):
                timeouts.append(kwargs["timeout"])
                clock[0] += 0.1
                return SimpleNamespace(stdout="1")

            def wait(timeout):
                timeouts.append(timeout)
                clock[0] += timeout
                return False

            event = SimpleNamespace(wait=wait)
            with patch.object(exclusive.time, "monotonic", side_effect=lambda: clock[0]), patch.object(exclusive.subprocess, "run", side_effect=command), patch.object(exclusive.threading, "Event", return_value=event):
                with self.assertRaisesRegex(TimeoutError, "time budget exhausted"):
                    guardian.restore_windows(guardian.state)
            self.assertEqual(clock[0], exclusive.WINDOW_TIMEOUT)
            self.assertEqual(timeouts, [2.5, 2.4, 2.3, 2.2])
            self.assertEqual(reporter.pending, {})
            self.assertNotIn("window_abandoned", json.loads(path.read_text()))

    def test_recovery_deadline_is_shared_by_output_finish_and_eof(self):
        """Timed-out desktop recovery retains its file without getting another budget."""
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            exclusive.atomic_save(path, recovery_state())
            guardian = exclusive.Guardian(path, None)
            clock = [0.0]

            def command(*args, **kwargs):
                clock[0] += kwargs["timeout"]
                raise subprocess.TimeoutExpired(args[0], kwargs["timeout"])

            with patch.object(exclusive.time, "monotonic", side_effect=lambda: clock[0]), patch.object(exclusive.subprocess, "run", side_effect=command) as run, patch.object(exclusive, "recovery_identity", side_effect=lambda: exclusive.run("identity")):
                for finish in (False, True, True):
                    with self.assertRaises((subprocess.TimeoutExpired, TimeoutError)):
                        guardian.restore(finish=finish)
            self.assertEqual(clock[0], exclusive.RECOVERY_TIMEOUT)
            self.assertEqual([call.kwargs["timeout"] for call in run.call_args_list], [5, 2])
            self.assertTrue(path.exists())

    def test_restart_recovers_saved_windows_and_rolls_back_pending_preparation(self):
        for pending in (False, True):
            with self.subTest(snapshot_pending=pending), tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "state.json"
                state = recovery_state()
                if pending:
                    state["snapshot_pending"] = True
                exclusive.atomic_save(path, state)
                guardian = exclusive.Guardian(path, None)
                with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), patch.object(exclusive, "doctor"), patch.object(guardian, "restore_windows") as windows, patch.object(guardian, "rollback_snapshot") as rollback:
                    guardian.recover_previous()
                self.assertEqual(rollback.call_count, int(pending))
                self.assertEqual(windows.call_count, int(not pending))
                self.assertFalse(path.exists())
                self.assertIsNone(guardian.state)
                with patch.object(exclusive, "outputs", return_value=[output()]), patch.object(guardian, "script", return_value=[]):
                    guardian.prepare()
                self.assertIsNone(guardian.recovery_deadline)

    def test_failed_pending_preparation_rollback_retains_durable_originals(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            state = recovery_state()
            state["snapshot_pending"] = True
            exclusive.atomic_save(path, state)
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "unload"), patch.object(guardian, "script", return_value=False):
                with self.assertRaisesRegex(RuntimeError, "snapshot rollback incomplete"):
                    guardian.recover_previous()
            self.assertEqual(json.loads(path.read_text()), state)

    def test_window_fast_path_never_waits_or_retries_completed_windows(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            exclusive.atomic_save(path, recovery_state())
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "script", return_value=True) as script, patch.object(exclusive.time, "sleep") as sleep:
                guardian.restore_windows(guardian.state)
                guardian.restore_windows(guardian.state)
            script.assert_called_once()
            sleep.assert_not_called()

    @unittest.skipUnless(shutil.which("node"), "JavaScript replay requires node")
    def test_window_timer_yields_to_user_and_never_revisits_completed_windows(self):
        """Replay a stuck client next to a completed window and a user resize."""
        with tempfile.TemporaryDirectory() as directory:
            guardian = exclusive.Guardian(Path(directory) / "state.json", None)
            saved = recovery_state()
            saved["windows"] += [dict(saved["windows"][0], id="stuck"), dict(saved["windows"][0], id="dragged")]
            with patch.object(guardian, "script", return_value=False) as script:
                with self.assertRaisesRegex(RuntimeError, "Window restore incomplete"):
                    guardian.restore_windows(saved)
            code = script.call_args.args[0]
            replay = r"""
const assert=require('node:assert/strict');
const code=require('node:fs').readFileSync(0,'utf8').replace(/var DEADLINE=\d+;/,'var DEADLINE=2500;');
const target={name:'DP-1'}, timers=[];
let now=0;Date.now=()=>now;
function QTimer(){this.timeout={connect:f=>this.callback=f};this.start=()=>timers.push(this);this.stop=()=>this.stopped=true;}
function rect(g){return {...g};}
function screen(){return target;}
let result;
function report(value){result=value;}
function client(id){
    let geometry={x:0,y:0,width:720,height:1504};
    return {internalId:id,output:target,maximizeMode:0,fullScreen:false,minimized:false,
        desktops:[],activities:[],resize:id==='dragged',writes:0,
        get frameGeometry(){return {...geometry};},
        set frameGeometry(g){++this.writes;if(id!=='stuck') geometry={...g};},
        setMaximize(){++this.writes;}};
}
const clients=['saved-window','stuck','dragged'].map(client);
function windows(){return clients;}
const workspace={desktops:[],sendClientToScreen(w,s){w.output=s;}};
eval(code);
let completedWrites;
for(let n=0;n<40;++n){
    assert.equal(timers[0].stopped,undefined);
    now+=50;timers[0].callback();
    if(n===7) {
        completedWrites=clients[0].writes;
        clients[0].frameGeometry={x:500,y:600,width:700,height:800};
    }
}
assert.equal(timers[0].stopped,true);
assert.deepEqual(result.completed.sort(),['dragged','saved-window']);
assert.deepEqual(result.mismatches.map(w=>w.id),['stuck']);
assert.equal(clients[0].writes,completedWrites+1,'completed placement was replayed');
assert.deepEqual(clients[0].frameGeometry,{x:500,y:600,width:700,height:800});
assert.equal(clients[2].writes,0,'user resize was overwritten');
// A delayed script invocation must not mutate any window after its deadline.
timers.length=0;result=undefined;now+=10000;
const before=clients.map(w=>w.writes);
eval(code);timers[0].callback();
assert.equal(timers[0].stopped,true);
assert.deepEqual(clients.map(w=>w.writes),before);
"""
            result = subprocess.run(["node", "-e", replay], input=code, capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)

    @unittest.skipUnless(shutil.which("node"), "JavaScript replay requires node")
    def test_stuck_geometry_restores_temporary_window_states_at_budget_end(self):
        """An unresponsive configure must not leave originals visible/unmaximized."""
        for maximized, fullscreen, minimized in [(0, False, True), (3, False, False), (0, True, False), (1, True, True)]:
            for late_tick in (False, True):
                with self.subTest(maximized=maximized, fullscreen=fullscreen, minimized=minimized, late_tick=late_tick), tempfile.TemporaryDirectory() as directory:
                    path = Path(directory) / "state.json"
                    saved = recovery_state()
                    saved["windows"][0].update(maximized=maximized, fullscreen=fullscreen,
                                              minimized=minimized, normalGeometry=saved["windows"][0]["geometry"])
                    exclusive.atomic_save(path, saved)
                    guardian = exclusive.Guardian(path, None)
                    with patch.object(guardian, "script", return_value={"completed": [], "mismatches": ["saved-window"]}) as script:
                        for _ in range(2):  # EOF must not replay geometry or lose the record.
                            with self.assertRaisesRegex(RuntimeError, "Window restore incomplete"):
                                guardian.restore_windows(guardian.state)
                    script.assert_called_once()
                    self.assertEqual(json.loads(path.read_text())["windows"], saved["windows"])
                    self.assertNotIn("window_abandoned", json.loads(path.read_text()))
                    replay = r"""
const assert=require('node:assert/strict');
const input=JSON.parse(require('node:fs').readFileSync(0,'utf8'));
let now=0,result,activeTimer,geometryWrites=0;
Date.now=()=>now;
const target={name:'DP-1'}, original={x:0,y:0,width:300,height:700};
const w={internalId:'saved-window',output:target,maximizeMode:input.maximized,fullScreen:input.fullscreen,
 minimized:input.minimized,desktops:[],activities:[],
 get frameGeometry(){return {...original};},set frameGeometry(g){++geometryWrites;},
 setMaximize(v,h){this.maximizeMode=Number(v)|Number(h)*2;}};
const workspace={desktops:[],sendClientToScreen(w,s){w.output=s;}};
function windows(){return [w];}function screen(){return target;}
function rect(g){return {...g};}function report(value){result=value;}
function QTimer(){activeTimer=this;this.timeout={connect:f=>this.callback=f};this.start=()=>{};this.stop=()=>this.stopped=true;}
eval(input.code.replace(/var DEADLINE=\d+;/,'var DEADLINE=2500;'));
now=50;activeTimer.callback();
assert.equal(w.minimized,false);assert.equal(w.maximizeMode,0);assert.equal(w.fullScreen,false);
for(let tick=2;tick<=40 && !activeTimer.stopped;++tick){now=input.late_tick?5000:tick*50;activeTimer.callback();}
assert.equal(activeTimer.stopped,true);
assert.equal(w.maximizeMode,input.maximized,'temporary unmaximize leaked after failure');
assert.equal(w.fullScreen,input.fullscreen,'temporary fullscreen exit leaked after failure');
assert.equal(w.minimized,input.minimized,'temporary unminimize leaked after failure');
assert.deepEqual(result.completed,[]);assert.deepEqual(result.mismatches.map(w=>w.id),['saved-window']);
assert.deepEqual(w.frameGeometry,original,'failed geometry must remain unresolved');
"""
                    result = subprocess.run(["node", "-e", replay], input=json.dumps(dict(code=script.call_args.args[0],
                                            maximized=maximized, fullscreen=fullscreen, minimized=minimized, late_tick=late_tick)),
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_unsettled_normal_geometry_rolls_back_before_discarding_snapshot(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            guardian = exclusive.Guardian(path, None)
            with patch.object(exclusive, "outputs", return_value=[output()]), patch.object(guardian, "unload"), patch.object(guardian, "script", side_effect=[[], None, True]):
                with self.assertRaisesRegex(RuntimeError, "Normal window geometry snapshot did not converge"):
                    guardian.prepare()
            self.assertIsNone(guardian.state)
            self.assertFalse(path.exists())

    def test_snapshot_timeout_has_durable_originals_and_rolls_back(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            guardian = exclusive.Guardian(path, None)
            rows = recovery_state()["windows"]
            rows[0]["maximized"] = 3
            calls = []

            def script(code):
                calls.append(code)
                if len(calls) == 1:
                    return rows
                durable = json.loads(path.read_text())
                self.assertTrue(durable["snapshot_pending"])
                self.assertEqual(durable["windows"], rows)
                if len(calls) == 2:
                    raise RuntimeError("KWin script did not acknowledge its operation")
                return True

            with patch.object(exclusive, "outputs", return_value=[output()]), patch.object(guardian, "unload"), patch.object(guardian, "script", side_effect=script), patch.object(exclusive, "doctor") as doctor:
                with self.assertRaisesRegex(RuntimeError, "did not acknowledge"):
                    guardian.prepare()
                doctor.assert_not_called()
            self.assertEqual(len(calls), 3)
            self.assertIsNone(guardian.state)
            self.assertFalse(path.exists())

    def test_interrupted_snapshot_survives_failed_rollback_and_restart(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            guardian = exclusive.Guardian(path, None)
            with patch.object(exclusive, "outputs", return_value=[output()]), patch.object(guardian, "unload"), patch.object(guardian, "script", side_effect=[recovery_state()["windows"], RuntimeError("timeout"), False]):
                with self.assertRaisesRegex(RuntimeError, "snapshot rollback incomplete"):
                    guardian.prepare()
            self.assertTrue(json.loads(path.read_text())["snapshot_pending"])
            restarted = exclusive.Guardian(path, None)
            with self.assertRaisesRegex(RuntimeError, "Previous recovery is incomplete"):
                restarted.prepare()
            with patch.object(restarted, "unload"), patch.object(restarted, "script", return_value=True), patch.object(exclusive, "doctor") as doctor:
                restarted.restore()
                doctor.assert_not_called()
            self.assertIsNone(restarted.state)
            self.assertFalse(path.exists())

    @unittest.skipUnless(shutil.which("node"), "JavaScript replay requires node")
    def test_stateful_windows_keep_normal_rectangle_after_recovery_and_state_exit(self):
        """Replay capture, timeout/unload/close/error rollback and later state exit."""
        with tempfile.TemporaryDirectory() as directory:
            guardian = exclusive.Guardian(Path(directory) / "state.json", None)
            with patch.object(exclusive, "outputs", return_value=[output()]), patch.object(guardian, "script", return_value=[]) as script:
                guardian.prepare()
            snapshot = script.call_args_list[0].args[0]
            prepare = "var rows=result;\n" + script.call_args.args[0].split(";\n", 1)[1]
            guardian.state["windows"] = recovery_state()["windows"]
            with patch.object(guardian, "script", return_value=True) as script:
                guardian.rollback_snapshot()
            rollback = "var SAVED=durableRows;\n" + script.call_args.args[0].split(";\n", 1)[1]
            saved = recovery_state()
            with patch.object(guardian, "script", return_value=True) as script:
                guardian.restore_windows(saved)
            restore = script.call_args.args[0].split(";\n", 1)[1]
            for maximized, fullscreen, scenario in [(m, f, s) for m, f in [(1, False), (2, False), (3, False), (0, True), (3, True)]
                                                    for s in ("restore", "timeout-before-capture", "timeout-after-capture", "closed", "script-error", "unresponsive", "minimized")]:
                with self.subTest(maximized=maximized, fullscreen=fullscreen, scenario=scenario):
                    replay = r"""
const assert=require('node:assert/strict');
const input=JSON.parse(require('node:fs').readFileSync(0,'utf8'));
Date.now=()=>0; // Synthetic timer ticks must not depend on the host's scheduling.
const normal={x:150,y:100,width:600,height:400}, bounds={x:100,y:0,width:1920,height:1080};
const copy=g=>({...g});
let geometry=copy(normal), normalRestore=copy(normal), fullscreenRestore=copy(normal), result, readError=false;
const target={name:'DP-1'}, timers=[];
const w={internalId:'saved-window',output:target,maximizeMode:0,fullScreen:false,minimized:false,
    desktops:[],activities:[],deleted:false,normalWindow:true,
    get frameGeometry(){if(readError){readError=false;throw Error('capture failure');}return copy(geometry);},set frameGeometry(g){geometry=copy(g);},
    setMaximize(v,h){
        const old=this.maximizeMode, mode=Number(v)|Number(h)*2;
        if(old===mode) return;
        if(!(old&1)){normalRestore.y=geometry.y;normalRestore.height=geometry.height;}
        if(!(old&2)){normalRestore.x=geometry.x;normalRestore.width=geometry.width;}
        this.maximizeMode=mode;
        geometry={x:mode&2?bounds.x:normalRestore.x,y:mode&1?bounds.y:normalRestore.y,
                  width:mode&2?bounds.width:normalRestore.width,height:mode&1?bounds.height:normalRestore.height};
    }};
let full=false;
Object.defineProperty(w,'fullScreen',{get(){return full;},set(value){
    if(value===full) return;
    if(value){fullscreenRestore=copy(geometry);geometry=copy(bounds);}else geometry=copy(fullscreenRestore);
    full=value;
}});
const workspace={stackingOrder:[w],screens:[target],desktops:[],sendClientToScreen(w,s){w.output=s;}};
function QTimer(){this.timeout={connect:f=>{this.callback=f;}};this.start=()=>timers.push(this);this.stop=()=>{this.stopped=true;};}
function tick(){for(let n=0;n<130 && timers.some(t=>!t.stopped);++n) for(const t of timers) if(!t.stopped) t.callback();}
function report(value){result=value;}
function rect(g){return copy(g);}
function windows(){return w.deleted ? [] : [w];}
function screen(){return target;}
w.setMaximize(!!(input.maximized&1),!!(input.maximized&2));w.fullScreen=input.fullscreen;
if(input.scenario==='minimized') w.minimized=true;
eval(input.snapshot);
const durableRows=JSON.parse(JSON.stringify(result)), originalBounds=copy(w.frameGeometry);
if(input.scenario==='unresponsive' || input.scenario==='minimized') {
    // A client that never acknowledges the state change (Electron while minimized).
    let writes=0;w.setMaximize=()=>{++writes;};
    Object.defineProperty(w,'fullScreen',{get(){return full;},set(){++writes;}});
    eval(input.prepare);tick();
    assert.ok(Array.isArray(result),'a stuck window must not block the virtual output');
    assert.equal(result[0].normalGeometry,undefined);
    assert.equal(w.maximizeMode,input.maximized);assert.equal(w.fullScreen,input.fullscreen);
    assert.deepEqual(w.frameGeometry,originalBounds);
    if(input.scenario==='minimized') assert.equal(writes,0,'minimized windows are left alone');
    process.exit(0);
}
eval(input.prepare);
if(input.scenario.startsWith('timeout')) {
    assert.equal(w.maximizeMode,0);assert.equal(w.fullScreen,false);
    if(input.scenario==='timeout-after-capture') {timers[0].callback();timers[0].callback();}
    timers.forEach(t=>t.stop()); // Unloading destroys the script's rollback timer.
    eval(input.rollback);tick();
    assert.equal(result,true);
    assert.equal(w.maximizeMode,input.maximized);assert.equal(w.fullScreen,input.fullscreen);
    assert.deepEqual(w.frameGeometry,originalBounds);
    w.fullScreen=false;w.setMaximize(false,false);assert.deepEqual(w.frameGeometry,normal);
} else if(input.scenario==='closed') {
    w.deleted=true;tick();assert.deepEqual(result,[],'closed windows must not prevent convergence');
} else if(input.scenario==='script-error') {
    readError=true;tick();assert.equal(result,null);
    assert.equal(w.maximizeMode,input.maximized);assert.equal(w.fullScreen,input.fullscreen);
    assert.deepEqual(w.frameGeometry,originalBounds);
} else {
tick();
assert.ok(Array.isArray(result),'snapshot must converge');
const SAVED=result;
assert.deepEqual(SAVED[0].normalGeometry,normal);
// Phone routing can alter both the current size and the internal restore size.
w.fullScreen=false;w.setMaximize(false,false);w.frameGeometry={x:0,y:0,width:320,height:700};
w.setMaximize(true,true);
eval(input.restore);tick();
assert.deepEqual(result.mismatches,[]);
assert.equal(w.maximizeMode,input.maximized);assert.equal(w.fullScreen,input.fullscreen);
w.fullScreen=false;w.setMaximize(false,false);
assert.deepEqual(w.frameGeometry,normal,'later state exit must restore original normal rectangle');
}
"""
                    result = subprocess.run(["node", "-e", replay], input=json.dumps({"snapshot": snapshot, "prepare": prepare, "restore": restore,
                                            "rollback": rollback, "scenario": scenario, "maximized": maximized, "fullscreen": fullscreen}),
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_plasma_waits_for_connectors_and_verifies_assignments(self):
        guardian = exclusive.Guardian(Path("/not-a-recovery-state-file"), None)
        guardian.state = {"plasma": {"desktops": [{"id": 1, "output": "DP-1"}], "panels": []}}
        with patch.object(exclusive, "plasma_script", side_effect=[False, True]) as script, patch.object(exclusive.time, "sleep"):
            guardian.restore_plasma()
        self.assertEqual(script.call_count, 2)
        with patch.object(exclusive, "plasma_script", return_value=False):
            with self.assertRaisesRegex(RuntimeError, "Plasma restore incomplete"):
                guardian.restore_plasma(timeout=0)

    def test_plasma_failure_preserves_state_and_still_restores_windows(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            exclusive.atomic_save(path, recovery_state())
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), patch.object(exclusive, "doctor"), patch.object(guardian, "restore_plasma", side_effect=RuntimeError("Plasma mismatch")), patch.object(guardian, "script", return_value=True) as windows:
                with self.assertRaisesRegex(RuntimeError, "Plasma mismatch"):
                    guardian.restore()
            windows.assert_called_once()
            self.assertEqual(json.loads(path.read_text())["output_recovery"], "exact")

    def test_degraded_recovery_targets_an_available_physical_desktop(self):
        with tempfile.TemporaryDirectory() as directory:
            guardian = exclusive.Guardian(Path(directory) / "state.json", None)
            guardian.state = recovery_state()
            physical, virtual = output(), output("Virtual-Sunshine-test")
            physical["priority"], virtual["priority"] = 2, 1
            virtual["id"] = 2
            with patch.object(exclusive, "outputs", return_value=[virtual, physical]), patch.object(guardian, "move_plasma") as plasma, patch.object(guardian, "script", return_value=True):
                guardian.recover_desktop()
            plasma.assert_called_once_with("DP-1")

    def test_degraded_window_timeout_abandons_windows_without_raising(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            exclusive.atomic_save(path, recovery_state())
            guardian = exclusive.Guardian(path, None)
            with patch.object(exclusive, "outputs", return_value=[output()]), patch.object(guardian, "move_plasma"), patch.object(guardian, "script", side_effect=TimeoutError("no acknowledgement")):
                guardian.recover_desktop()
            saved = json.loads(path.read_text())
            self.assertEqual(saved["window_abandoned"], [w["id"] for w in saved["windows"]])

    def test_touch_panel_height_follows_client_scale(self):
        for scale, height in [(1, 44), (1.5, 44), (2, 56), (2.5, 70), (4, 112)]:
            self.assertEqual(exclusive.touch_panel_height(scale), height)

    def test_panel_height_restore_is_durable_and_not_replayed(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            state = recovery_state()
            state["plasma"] = {"panels": [{"id": 7, "output": "DP-1", "height": 44}]}
            exclusive.atomic_save(path, state)
            guardian = exclusive.Guardian(path, None)
            with patch.object(exclusive, "plasma_script", return_value=False):
                with self.assertRaisesRegex(RuntimeError, "Panel thickness restore incomplete"):
                    guardian.restore_panel_heights()
            self.assertEqual(json.loads(path.read_text())["panel_recovery"], "restoring")
            restarted = exclusive.Guardian(path, None)
            with patch.object(exclusive, "plasma_script", return_value=True):
                restarted.restore_panel_heights()
            self.assertEqual(json.loads(path.read_text())["panel_recovery"], "exact")
            restarted = exclusive.Guardian(path, None)
            with patch.object(exclusive, "plasma_script") as script:
                restarted.restore_panel_heights()
            script.assert_not_called()

    def test_panel_height_failure_keeps_snapshot_but_restores_windows(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "state.json"
            state = recovery_state()
            state["plasma"] = {"panels": [{"id": 7, "output": "DP-1", "height": 44}]}
            exclusive.atomic_save(path, state)
            guardian = exclusive.Guardian(path, None)
            with patch.object(guardian, "unload"), patch.object(exclusive, "outputs", return_value=[output()]), patch.object(exclusive, "doctor"), patch.object(exclusive, "plasma_script", return_value=False), patch.object(guardian, "restore_plasma"), patch.object(guardian, "script", return_value=True) as windows:
                with self.assertRaisesRegex(RuntimeError, "Panel thickness restore incomplete"):
                    guardian.restore()
            windows.assert_called_once()
            self.assertEqual(json.loads(path.read_text())["panel_recovery"], "restoring")
            self.assertEqual(json.loads(path.read_text())["output_recovery"], "exact")

    def test_legacy_snapshots_do_not_invent_panel_heights(self):
        guardian = exclusive.Guardian(Path("/not-a-recovery-state-file"), None)
        guardian.state = {"plasma": {"panels": [{"id": 7, "output": "DP-1"}]}}
        with patch.object(exclusive, "plasma_script") as script:
            guardian.restore_panel_heights()
        script.assert_not_called()

    def test_recovery_parking_moves_only_owned_virtual_outputs(self):
        with tempfile.TemporaryDirectory() as directory:
            guardian = exclusive.Guardian(Path(directory) / "state.json", None)
            physical, virtual = output(), output("Virtual-Sunshine-test")
            virtual["id"] = 2
            with patch.object(exclusive, "outputs", return_value=[physical, virtual]), patch.object(exclusive, "doctor") as doctor:
                guardian.park_virtual_outputs()
            self.assertEqual(doctor.call_args.args[0], ["output.2.position.1736,0"])

    def test_closing_session_prevents_all_recovery_subprocesses(self):
        """A bus/compositor teardown does not consume another D-Bus timeout."""
        exclusive.OPERATION.session_closing = lambda: True
        try:
            with patch.object(exclusive.subprocess, "run") as run:
                with self.assertRaises(exclusive.SessionClosingError):
                    exclusive.run("qdbus6")
            run.assert_not_called()
        finally:
            del exclusive.OPERATION.session_closing

    def test_session_loss_checks_selected_socket_bus_and_logind_closing(self):
        import socket
        with tempfile.TemporaryDirectory() as directory, socket.socket(socket.AF_UNIX) as endpoint:
            endpoint.bind(str(Path(directory) / "private-wayland"))
            disconnected = exclusive.threading.Event()
            self.assertFalse(exclusive.session_closing(directory, "private-wayland", disconnected))
            with patch.object(Path, "read_text", return_value="STATE=closing\n"):
                self.assertTrue(exclusive.session_closing(directory, "private-wayland", disconnected, "test-session"))
            disconnected.set()
            self.assertTrue(exclusive.session_closing(directory, "private-wayland", disconnected))
            disconnected.clear()
            self.assertTrue(exclusive.session_closing(directory, "removed-wayland", disconnected))

    @unittest.skipUnless(shutil.which("node"), "JavaScript replay requires node")
    def test_restore_waits_for_delayed_wayland_state_and_geometry_acknowledgements(self):
        """Replay state changes taking 300ms and configure commits taking 200ms."""
        for maximized, fullscreen, minimized, cross_output in [(3, False, False, False), (0, True, False, False), (0, False, True, False), (3, False, False, True), (0, True, False, True)]:
            with self.subTest(maximized=maximized, fullscreen=fullscreen, minimized=minimized, cross_output=cross_output), tempfile.TemporaryDirectory() as directory:
                guardian = exclusive.Guardian(Path(directory) / "state.json", None)
                saved = recovery_state()
                normal = saved["windows"][0]["geometry"]
                if cross_output:
                    normal["x"] = 1505
                bounds = dict(x=100, y=0, width=1920, height=1080)
                saved["windows"][0].update(normalGeometry=normal, maximized=maximized, fullscreen=fullscreen,
                                           minimized=minimized, geometry=bounds if maximized or fullscreen else normal)
                with patch.object(guardian, "script", return_value=True) as script:
                    guardian.restore_windows(saved)
                replay = r"""
const assert=require('node:assert/strict');
const input=JSON.parse(require('node:fs').readFileSync(0,'utf8'));
let ticks=0, now=0, queued=[], result, timers=[], normal={...input.normal};
Date.now=()=>now;
const target={name:'DP-1'}, other={name:'DP-2'}, phone={x:0,y:0,width:400,height:900};
let geometry={...phone}, mode=input.maximized, full=input.fullscreen, hidden=input.minimized;
function schedule(key,delay,f){if(!queued.some(q=>q.key===key)) queued.push({key,at:ticks+delay,f});}
const w={internalId:'saved-window',output:target,desktops:[],activities:[],
 get maximizeMode(){return mode;},
 setMaximize(v,h){let next=Number(v)|Number(h)*2;if(next===mode)return;
    schedule('mode',6,()=>{if(mode===0)normal={...geometry};mode=next;geometry={...(mode?(w.output===target?input.bounds:{...input.bounds,x:1380}):normal)};});},
 get fullScreen(){return full;},set fullScreen(next){if(next===full)return;
    schedule('full',6,()=>{if(!full)normal={...geometry};full=next;geometry={...(full?(w.output===target?input.bounds:{...input.bounds,x:1380}):normal)};});},
 get minimized(){return hidden;},set minimized(next){hidden=next;},
 get frameGeometry(){return {...geometry};},set frameGeometry(next){
    if(next.width===input.normal.width && next.height===input.normal.height) {
      assert.equal(mode,0,'normal configure was issued before unmaximize acknowledgement');
      assert.equal(full,false,'normal configure was issued before fullscreen exit acknowledgement');
    } else {
      assert.equal(mode,input.maximized);assert.equal(full,input.fullscreen);
    }
    if(!hidden)schedule('geometry',4,()=>{geometry={...next};if(!mode && !full)normal={...next};
      w.output=next.x>1300?other:target;});
 }};
const workspace={desktops:[],sendClientToScreen(w,s){w.output=s;}};
function windows(){return [w];}function screen(){return target;}
function rect(g){return {...g};}function report(value){result=value;}
function QTimer(){this.timeout={connect:f=>this.callback=f};this.start=()=>timers.push(this);this.stop=()=>this.stopped=true;}
eval(input.code);
for(ticks=1;ticks<=40 && !timers[0].stopped;++ticks){
 now+=50;const ready=queued.filter(q=>q.at<=ticks);queued=queued.filter(q=>q.at>ticks);ready.forEach(q=>q.f());
 timers[0].callback();
}
assert.deepEqual(result.mismatches,[]);assert.deepEqual(result.completed,['saved-window']);
assert.equal(mode,input.maximized);assert.equal(full,input.fullscreen);assert.equal(hidden,input.minimized);
assert.deepEqual(normal,input.normal,'normal rectangle must survive a later state exit');
"""
                result = subprocess.run(["node", "-e", replay], input=json.dumps(dict(code=script.call_args.args[0], normal=normal,
                                        bounds=bounds, maximized=maximized, fullscreen=fullscreen, minimized=minimized)),
                                        capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode, 0, result.stderr)



class EffectsTest(unittest.TestCase):
    """Verify effect ownership and crash recovery without a compositor or config I/O."""

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name) / "kwin-exclusive.json"
        self.guardian = exclusive.Guardian(self.path, None)
        self.loaded = set(exclusive.REDUCED_EFFECTS)
        self.settings = {}
        self.calls = []
        for name, replacement in (("recovery_identity", lambda: IDENTITY),
                                  ("effect_setting", lambda name: self.settings.get(name, "unset")),
                                  ("effect_call", self.effect_call)):
            patcher = patch.object(exclusive, name, replacement)
            patcher.start()
            self.addCleanup(patcher.stop)

    def effect_call(self, method, name):
        """Model runtime effects and prove the durable record precedes mutations."""
        self.calls.append((method, name))
        if method == "isEffectLoaded":
            return "true" if name in self.loaded else "false"
        saved = json.loads(self.guardian.effects_path.read_text())
        self.assertIn(name, saved["unloaded"])
        if method == "unloadEffect":
            self.loaded.discard(name)
        elif method == "loadEffect":
            self.loaded.add(name)
            return "true"
        else:
            self.fail(method)

    def test_multiple_sessions_keep_one_original_until_last_stops(self):
        self.guardian.reduce_effects(1)
        original = self.guardian.effects_path.read_bytes()
        self.guardian.reduce_effects(2)
        self.guardian.reduce_effects(1)
        self.assertEqual(self.guardian.effects_path.read_bytes(), original)
        self.assertFalse(self.loaded)
        self.guardian.reduce_effects(0)
        self.assertEqual(self.loaded, set(exclusive.REDUCED_EFFECTS))
        self.assertEqual(sum(m == "unloadEffect" for m, _ in self.calls), 2)
        self.assertEqual(sum(m == "loadEffect" for m, _ in self.calls), 2)
        self.assertFalse(self.guardian.effects_path.exists())
        self.assertFalse(self.path.exists())

    def test_option_off_does_not_query_or_persist_effects(self):
        self.guardian.reduce_effects(1, enabled=False)
        self.assertEqual(self.calls, [])
        self.assertFalse(self.guardian.effects_path.exists())

    def test_only_initially_loaded_effects_are_owned(self):
        self.loaded.remove("backgroundcontrast")
        self.guardian.reduce_effects(1)
        self.assertEqual(list(self.guardian.effects["unloaded"]), ["blur"])
        self.guardian.restore_all()
        self.assertEqual(self.loaded, {"blur"})
        self.assertNotIn(("loadEffect", "backgroundcontrast"), self.calls)

    def test_effects_already_loaded_by_user_are_not_reloaded(self):
        self.guardian.reduce_effects(1)
        self.loaded.add("blur")
        self.guardian.restore_effects()
        self.assertNotIn(("loadEffect", "blur"), self.calls)
        self.assertIn(("loadEffect", "backgroundcontrast"), self.calls)

    def test_user_explicit_disable_is_left_disabled(self):
        self.guardian.reduce_effects(1)
        self.settings["blur"] = "false"
        self.guardian.restore_effects()
        self.assertEqual(self.loaded, {"backgroundcontrast"})
        self.assertNotIn(("loadEffect", "blur"), self.calls)
        self.assertFalse(self.guardian.effects_path.exists())

    def test_runtime_loaded_effect_with_initially_disabled_setting_is_restored(self):
        self.settings["blur"] = "false"
        self.guardian.reduce_effects(1)
        self.guardian.restore_effects()
        self.assertEqual(self.loaded, set(exclusive.REDUCED_EFFECTS))

    def test_crash_record_is_recovered_on_next_start_even_with_option_off(self):
        self.guardian.reduce_effects(1)
        self.guardian = exclusive.Guardian(self.path, None)
        self.guardian.recover_previous()
        self.guardian.reduce_effects(1, enabled=False)
        self.assertEqual(self.loaded, set(exclusive.REDUCED_EFFECTS))
        self.assertFalse(self.guardian.effects_path.exists())

    def test_foreign_session_is_archived_without_effect_calls(self):
        self.guardian.reduce_effects(1)
        self.guardian.effects["identity"] = {"boot": "old"}
        exclusive.atomic_save(self.guardian.effects_path, self.guardian.effects)
        self.calls.clear()
        self.guardian.restore_effects()
        self.assertFalse(self.loaded)
        self.assertEqual(self.calls, [])
        self.assertTrue(list(self.path.parent.glob("kwin-effects.stale-*.json")))

    def test_intent_survives_kill_after_unload_and_before_readback(self):
        real_call = self.effect_call
        def interrupted(method, name):
            result = real_call(method, name)
            if method == "unloadEffect":
                raise InterruptedError("simulated kill")
            return result
        with patch.object(exclusive, "effect_call", side_effect=interrupted):
            with self.assertRaises(InterruptedError):
                self.guardian.reduce_effects(1)
        self.guardian = exclusive.Guardian(self.path, None)
        self.guardian.recover_previous()
        self.assertEqual(self.loaded, set(exclusive.REDUCED_EFFECTS))

    def test_intent_before_unload_does_not_reload_an_already_loaded_effect(self):
        with patch.object(exclusive, "effect_call", side_effect=lambda method, name:
                          "true" if method == "isEffectLoaded" else (_ for _ in ()).throw(InterruptedError())):
            with self.assertRaises(InterruptedError):
                self.guardian.reduce_effects(1)
        self.guardian = exclusive.Guardian(self.path, None)
        self.calls.clear()
        self.guardian.recover_previous()
        self.assertFalse(any(method == "loadEffect" for method, _ in self.calls))

    def test_failed_load_retains_only_pending_effect_and_retry_respects_new_user_state(self):
        self.guardian.reduce_effects(1)
        real_call = self.effect_call
        def fail_blur(method, name):
            return "false" if (method, name) == ("loadEffect", "blur") else real_call(method, name)
        with patch.object(exclusive, "effect_call", side_effect=fail_blur):
            with self.assertRaisesRegex(RuntimeError, "did not reload"):
                self.guardian.restore_effects()
        self.assertEqual(list(json.loads(self.guardian.effects_path.read_text())["unloaded"]), ["blur"])
        self.loaded.add("blur")
        self.calls.clear()
        self.guardian = exclusive.Guardian(self.path, None)
        self.guardian.recover_previous()
        self.assertEqual(self.calls, [("isEffectLoaded", "blur")])

    def test_effect_restore_runs_even_when_display_restore_fails(self):
        self.guardian.reduce_effects(1)
        with patch.object(self.guardian, "restore", side_effect=RuntimeError("display failed")):
            with self.assertRaisesRegex(RuntimeError, "display failed"):
                self.guardian.restore_all()
        self.assertEqual(self.loaded, set(exclusive.REDUCED_EFFECTS))

    def test_display_only_restore_does_not_release_active_effect_ownership(self):
        self.guardian.reduce_effects(1)
        self.guardian.restore()
        self.assertFalse(self.loaded)
        self.assertTrue(self.guardian.effects_path.exists())
        self.guardian.restore_all()





class PortaBrandingTest(unittest.TestCase):
    """Both generations of virtual outputs are excluded from physical recovery."""

    def test_new_and_legacy_virtual_prefixes(self):
        for name in ("Virtual-Porta-123-0", "Virtual-Sunshine-123-0"):
            self.assertTrue(exclusive.owned(output(name)))
        for name in ("DP-1", "HDMI-A-1", "Virtual-unrelated-0"):
            self.assertFalse(exclusive.owned(output(name)))

if __name__ == "__main__":
    unittest.main()
