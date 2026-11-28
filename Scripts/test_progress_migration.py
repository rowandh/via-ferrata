#!/usr/bin/env python3
"""Prepare isolated UE save fixtures; pass --run to launch their editor/PIE checks.

Uses the compiled Pawn's real BeginPlay and UE SaveGame serialization. Content and
binaries are shared read-only by convention; all configuration and saves are local
to each fresh fixture. One ordinary PIE ascent improves a record while preserving
the saved completion and time on another course.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time


CURRENT_SLOT = "ViaFerrataProgressV2"
PANDILLO_COURSE = 1


def hashes(folder):
    return {str(path.relative_to(folder)): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted(folder.rglob("*.sav"))}


def in_editor(unreal):
    root = Path(unreal.Paths.project_dir()).resolve()
    config = json.loads((root / "progress-fixture.json").read_text())
    assert root == Path(config["fixture"]).resolve(), "Wrong test project"
    saved = Path(unreal.Paths.project_saved_dir()).resolve()
    assert saved == root / "Saved" and not saved.is_symlink(), "Save isolation failed"
    saves = saved / "SaveGames"
    saves.mkdir(parents=True, exist_ok=True)
    assert not list(saves.iterdir()), "Fixture must start without saves"
    save_class = unreal.load_class(None, "/Script/ViaFerrata.FerrataSave")
    pawn_class = unreal.load_class(None, "/Script/ViaFerrata.FerrataPawn")
    assert save_class and pawn_class, "Compiled classes missing"
    expected_pandillo = config.get("pandillo_best_seconds")
    expected_records = {PANDILLO_COURSE: expected_pandillo}
    for slot, completed, seconds in config["seeds"]:
        save = unreal.GameplayStatics.create_save_game_object(save_class)
        save.set_editor_property("camaleno_completed", completed)
        save.set_editor_property("best_seconds", seconds)
        if slot == CURRENT_SLOT and expected_pandillo is not None:
            save.set_editor_property("later_course_best_seconds", expected_records)
        assert unreal.GameplayStatics.save_game_to_slot(save, slot, 0), "Fixture seed failed"
    before = hashes(saves)
    assert len(before) == len(config["seeds"]), "Unexpected save location"
    pandillo_before = None
    if expected_pandillo is not None:
        seeded_game = unreal.GameplayStatics.load_game_from_slot(CURRENT_SLOT, 0)
        assert seeded_game, "Seeded V2 progress did not load"
        seeded_records = dict(seeded_game.get_editor_property("later_course_best_seconds").items())
        assert seeded_records == expected_records, "Pandillo record did not survive the seed save/load"
        pandillo_before = seeded_records[PANDILLO_COURSE]
    level = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    assert level.load_level("/Game/Maps/Camaleno"), "Map load failed"
    unreal.EditorPythonScripting.set_keep_python_script_alive(True)
    actions = [("confirm", .65), ("confirm", .65)]
    for row in range(1, 29):
        if row == 6:
            continue
        if row == 7:
            actions.append(("move_right", .8))
        actions.append(("move_left" if 11 <= row <= 14 else "move_up", .8))
        if row == 24:
            actions.append(("brace", 4.2))
        if row in (4, 10, 14, 19, 24):
            actions.extend([(method, .65) for method in
                            ("toggle_left_clip", "toggle_left_clip", "toggle_right_clip", "toggle_right_clip")])
        if row == 9:
            actions.append(("brace", 3.4))
        if row == 17:
            actions.append(("move_right", .8))
        if row == 22:
            actions.append(("brace", 5.7))
    state = {"handle": None, "started": time.monotonic(), "observed": None,
             "initial_checked": False, "action_index": 0, "next_action": 0, "actions": [],
             "ending": False, "release_at": 0, "release_ticks": 0,
             "end_requested": 0, "ended_at": None, "cleanup_failed": False}

    def finish(passed, error=None):
        if state["ending"]:
            return
        state["ending"] = True
        after = hashes(saves)
        files_valid = before == after
        if config["ascent"]:
            current_file = CURRENT_SLOT + ".sav"
            files_valid = (current_file in after and before.get(current_file) != after[current_file]
                           and {p: digest for p, digest in before.items() if p != current_file}
                           == {p: digest for p, digest in after.items() if p != current_file})
        result = {"case": config["case"], "passed": passed and files_valid,
                  "observed": state["observed"], "before": before, "after": after,
                  "error": error, "actions": state["actions"],
                  "cleanup": "awaiting PIE teardown and notification grace",
                  "note": "Real Pawn BeginPlay in isolated PIE. The ordinary ascent also checks the production summit writer."}
        (root / "result.json").write_text(json.dumps(result, indent=2))
        try:
            world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_game_world()
            controller = unreal.GameplayStatics.get_player_controller(world, 0) if world else None
            if controller:
                unreal.WidgetLibrary.set_input_mode_ui_only_ex(
                    controller, None, unreal.MouseLockMode.DO_NOT_LOCK, True)
                controller.set_editor_property("show_mouse_cursor", True)
        except Exception as cleanup_error:
            state["cleanup_failed"] = True
            result.update(passed=False, error=str(cleanup_error), cleanup="input release failed")
            (root / "result.json").write_text(json.dumps(result, indent=2))
            return
        state["release_at"] = time.monotonic()

    def tick(_delta):
        if state["ending"]:
            if state["cleanup_failed"]:
                return  # Preserve the failure once; external timeout stops the unsafe PIE session.
            if not state["end_requested"]:
                state["release_ticks"] += 1
                # UIOnly releases capture and disables game input. Let Slate
                # process that reply before requesting viewport destruction.
                if state["release_ticks"] >= 3 and time.monotonic() - state["release_at"] >= .5:
                    state["end_requested"] = time.monotonic()
                    level.editor_request_end_play()
                return
            # EndPlay is queued: allow viewport/world teardown on later frames.
            if (level.is_in_play_in_editor()
                    or unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_game_world() is not None):
                if state["ended_at"] is not None:
                    report = json.loads((root / "result.json").read_text())
                    report.update(passed=False, error="PIE restarted during cleanup grace")
                    (root / "result.json").write_text(json.dumps(report, indent=2))
                    state["ended_at"] = None
                    level.editor_request_end_play()
                if time.monotonic() - state["end_requested"] > 20:
                    report = json.loads((root / "result.json").read_text())
                    report.update(passed=False, error="PIE teardown exceeded 20 seconds")
                    (root / "result.json").write_text(json.dumps(report, indent=2))
                    # The external process timeout handles a stuck engine; do not
                    # force editor shutdown while its PIE viewport is still alive.
                return
            if state["ended_at"] is None:
                state["ended_at"] = time.monotonic()
            # Keep Slate and ICU alive while asynchronous PIE notifications expire.
            if time.monotonic() - state["ended_at"] >= 10:
                report = json.loads((root / "result.json").read_text())
                report["cleanup"] = "PIE ended; 10-second notification grace completed; awaiting process exit"
                (root / "result.json").write_text(json.dumps(report, indent=2))
                unreal.unregister_slate_post_tick_callback(state["handle"])
                unreal.EditorPythonScripting.set_keep_python_script_alive(False)
                unreal.SystemLibrary.quit_editor()
            return
        try:
            if time.monotonic() - state["started"] > 120:
                raise RuntimeError("PIE verification exceeded 120 seconds")
            world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_game_world()
            if not world:
                return
            pawns = unreal.GameplayStatics.get_all_actors_of_class(world, pawn_class)
            if not pawns:
                return
            pawn = pawns[0]
            if not state["initial_checked"]:
                observed = {"completed": bool(pawn.get_editor_property("camaleno_completed")),
                            "best_seconds": float(pawn.get_editor_property("best_seconds"))}
                state["observed"] = observed
                expected = config["expected"]
                assert observed == expected, f"Expected {expected}; got {observed}"
                assert hashes(saves) == before, "BeginPlay modified fixture saves"
                state["initial_checked"] = True
                if not config["ascent"]:
                    finish(True)
                    return
            now = unreal.GameplayStatics.get_time_seconds(world)
            if now < state["next_action"]:
                return
            if state["action_index"] < len(actions):
                method, delay = actions[state["action_index"]]
                getattr(pawn, method)()
                state["actions"].append({"method": method, "world_seconds": now})
                state["action_index"] += 1
                state["next_action"] = now + delay
                return
            assert pawn.get_editor_property("screen") == unreal.FerrataScreen.RESULT, "Ascent did not finish"
            seconds = float(pawn.get_editor_property("climb_seconds"))
            assert 0 < seconds < config["expected"]["best_seconds"], "Ascent did not improve the seeded record"
            assert pawn.get_editor_property("best_seconds") == seconds, "Pawn did not update its best time"
            saved_game = unreal.GameplayStatics.load_game_from_slot(CURRENT_SLOT, 0)
            assert saved_game, "Summit did not save V2"
            assert saved_game.get_editor_property("camaleno_completed"), "V2 completion not saved"
            assert saved_game.get_editor_property("best_seconds") == seconds, "V2 time differs from actual ascent"
            saved_records = dict(saved_game.get_editor_property("later_course_best_seconds").items())
            assert saved_records == expected_records, "Camaleño summit changed the saved Pandillo record"
            state["observed"].update(summit_seconds=seconds, pandillo_before_seconds=pandillo_before,
                                     pandillo_after_seconds=saved_records[PANDILLO_COURSE])
            finish(True)
        except Exception as error:
            finish(False, str(error))

    state["handle"] = unreal.register_slate_post_tick_callback(tick)
    level.editor_request_begin_play()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true", help="Launch UE; default only prepares fixtures")
    parser.add_argument("--engine")
    parser.add_argument("--null-rhi", action="store_true", help="Run save logic with Slate's null renderer; does not validate rendered PIE teardown")
    parser.add_argument("--case", choices=("legacy_only", "current_wins", "playtest_ignores_progress",
                                           "ordinary_ascent_writes_v2"), help="Run only one fixture")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    tests = root / "Saved" / "Tests"
    tests.mkdir(parents=True, exist_ok=True)
    session = Path(tempfile.mkdtemp(prefix="progress-migration-", dir=tests))
    legacy = ["ViaFerrataProgress", True, 90.0]
    current = [CURRENT_SLOT, False, 120.0]
    current_with_pandillo = [CURRENT_SLOT, True, 1800.0]
    cases = [("legacy_only", [legacy], {"completed": True, "best_seconds": 0.0}, False, False),
             ("current_wins", [legacy, current], {"completed": False, "best_seconds": 120.0}, False, False),
             ("playtest_ignores_progress", [legacy, current], {"completed": False, "best_seconds": 0.0}, True, False),
             ("ordinary_ascent_writes_v2", [legacy, current_with_pandillo],
              {"completed": True, "best_seconds": 1800.0}, False, True)]
    if args.case:
        cases = [case for case in cases if case[0] == args.case]
    for name, seeds, expected, playtest, ascent in cases:
        fixture = session / name
        fixture.mkdir()
        shutil.copy2(root / "ViaFerrata.uproject", fixture / "ViaFerrata.uproject")
        shutil.copytree(root / "Config", fixture / "Config")
        for directory in ("Content", "Binaries"):
            assert (root / directory).is_dir(), f"Missing {directory}; build/prepare first"
            (fixture / directory).symlink_to(root / directory, target_is_directory=True)
        (fixture / "Saved").mkdir()
        config = {"fixture": str(fixture), "case": name, "seeds": seeds,
                  "expected": expected, "playtest": playtest, "ascent": ascent}
        if ascent:
            config["pandillo_best_seconds"] = 83.75
        (fixture / "progress-fixture.json").write_text(json.dumps(config, indent=2))
    print(f"Prepared isolated fixtures: {session}", flush=True)
    if not args.run:
        print("No Unreal process launched. Re-run with --run when engine execution is available.")
        return
    from project import editor, find_engine
    binary = editor(find_engine(args.engine))
    env = os.environ.copy()
    xcode = Path("/Applications/Xcode.app/Contents/Developer")
    if xcode.exists():
        env["DEVELOPER_DIR"] = str(xcode)
    reports = []
    for name, _, _, playtest, _ in cases:
        fixture = session / name
        # ExecutePythonScript retains a Slate notification until module shutdown;
        # UE 5.8 can destroy its deferred update after ICU. PY avoids that notifier.
        command = [str(binary), str(fixture / "ViaFerrata.uproject"), "-unattended", "-nosplash",
                   "-nosound", "-windowed", "-ResX=960", "-ResY=540",
                   "-abslog=" + str(fixture / "Saved" / "Migration.log"),
                   "-EnablePython", "-ExecCmds=py " + str(Path(__file__).resolve())]
        if playtest:
            command.append("-VFAutoPlay=ascent")
        if args.null_rhi:
            command.append("-nullrhi")
        subprocess.run(command, cwd=fixture, env=env, check=True, timeout=150)
        report_path = fixture / "result.json"
        assert report_path.exists(), f"Missing native result: {fixture}"
        report = json.loads(report_path.read_text())
        report["clean_process_exit"] = True
        report["renderer"] = "null" if args.null_rhi else "native"
        report_path.write_text(json.dumps(report, indent=2))
        reports.append(report)
        assert report["passed"], f"Native save migration failed: {report}"
    (session / "result.json").write_text(json.dumps({"passed": True, "cases": reports}, indent=2))
    print(f"Native save migration checks passed: {session / 'result.json'}")


try:
    import unreal
except ModuleNotFoundError as error:
    if error.name != "unreal":
        raise
    unreal = None

if unreal is not None:
    try:
        in_editor(unreal)
    except Exception as error:
        root = Path(unreal.Paths.project_dir()).resolve()
        saved = Path(unreal.Paths.project_saved_dir()).resolve()
        marker = root / "progress-fixture.json"
        if marker.is_file() and saved == root / "Saved" and not saved.is_symlink():
            config = json.loads(marker.read_text())
            if root == Path(config["fixture"]).resolve():
                (root / "result.json").write_text(json.dumps({
                    "case": config["case"], "passed": False, "error": str(error),
                    "stage": "fixture initialization"}, indent=2))
        raise
elif __name__ == "__main__":
    main()
