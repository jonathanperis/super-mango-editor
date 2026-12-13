#!/usr/bin/env python3
"""Unit tests for tools/run_scripted_smoke.py (TW-12 / TW-20)."""

from __future__ import annotations

import contextlib
import io
import subprocess
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import run_scripted_smoke as smoke  # noqa: E402


def test_parse_and_replay_id() -> None:
    args = smoke.parse_args(["--frames", "12", "--seeds", "2", "9", "--skip-editor"])
    assert args.frames == 12 and args.seeds == [2, 9] and args.skip_editor is True
    assert smoke.replay_id(Path("x/move-right.replay")) == "move-right"
    try:
        smoke.replay_id(Path("x/unknown.replay"))
    except SystemExit:
        pass
    else:
        raise AssertionError("unsupported replay script name did not exit")


def test_selected_replays_avoids_samefileerror() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        workdir = Path(tmp) / "replays"
        workdir.mkdir()
        inplace = workdir / "move-right.replay"
        inplace.write_text("0 down right\n", encoding="utf-8")
        other_dir = Path(tmp) / "other"
        other_dir.mkdir()
        external = other_dir / "jump-right.replay"
        external.write_text("0 tap space\n", encoding="utf-8")

        args = smoke.parse_args(["--replays", str(inplace), str(external)])
        selected = smoke.selected_replays(args, workdir)
        assert selected == [inplace, workdir / "jump-right.replay"], selected
        assert (workdir / "jump-right.replay").read_text(encoding="utf-8") == "0 tap space\n"


def test_smoke_state_and_builtin_checks() -> None:
    valid = 'SMOKE_STATE {"frames":5,"elapsed":0.08333333,"paused":false,"complete":false,"x":120.0,"vy":0.0}\n'
    state = smoke.smoke_state(valid, 5)
    assert state["x"] == 120.0
    smoke.check_builtin_behavior(state, "move-right", 80.0, 5)
    smoke.check_builtin_behavior({"frames": 5, "elapsed": 0.08333333, "paused": False, "complete": False, "x": 90.0, "vy": -120.0},
                                 "jump-right", 80.0, 5)

    for bad_out in ("no state\n", valid + valid, 'SMOKE_STATE {"frames":4,"x":1.0}\n', 'SMOKE_STATE {"frames":5,"x":NaN}\n'):
        try:
            smoke.smoke_state(bad_out, 5)
        except (AssertionError, ValueError):
            pass
        else:
            raise AssertionError(f"accepted bad smoke output: {bad_out!r}")


def test_level_start_x_and_main_error_paths() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        lvl = root / "lvl.toml"
        lvl.write_text("format_version = 1\n", encoding="utf-8")
        assert smoke.level_start_x(lvl) == 80
        lvl.write_text("format_version = 1\nplayer_start_x = 144\n", encoding="utf-8")
        assert smoke.level_start_x(lvl) == 144

        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            assert smoke.main(["--frames", "0"]) == 2
        assert "--frames must be positive" in err.getvalue()

        err = io.StringIO()
        with patch.object(smoke, "ROOT", root), contextlib.redirect_stderr(err):
            assert smoke.main(["--binary", "missing", "--skip-editor"]) == 1
        assert "game binary missing" in err.getvalue()

        fake_bin = root / "game"
        fake_bin.write_text("", encoding="utf-8")
        with (
            patch.object(smoke, "ROOT", root),
            patch.object(smoke.subprocess, "run", side_effect=subprocess.TimeoutExpired(["game"], 30)),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            assert smoke.main(["--binary", "game", "--levels", str(lvl), "--skip-editor"]) == 1


def main() -> int:
    test_parse_and_replay_id()
    test_selected_replays_avoids_samefileerror()
    test_smoke_state_and_builtin_checks()
    test_level_start_x_and_main_error_paths()
    print("run_scripted_smoke_test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
