#!/usr/bin/env python3
"""tools/build_raylib.py unpacks only what is built and prunes older pins.

No network, CMake or compiler is used: the test builds a tiny fake source
archive with the same layout as raylib's and calls the two helper functions
that the build script runs before CMake.
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import os
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import build_raylib  # noqa: E402

_HOST_ENV_KEYS = (
    "RAYLIB_CACHE_DIR",
    "RAYLIB_JOBS",
    "CMAKE_BUILD_PARALLEL_LEVEL",
    "SDKROOT",
    "MACOSX_DEPLOYMENT_TARGET",
    "CMAKE_OSX_SYSROOT",
    "CMAKE_OSX_ARCHITECTURES",
    "CFLAGS",
    "CPPFLAGS",
    "LDFLAGS",
    "EMSDK",
    "EM_CONFIG",
)


@contextlib.contextmanager
def _clean_build_env(**overrides: str):
    saved = {key: os.environ.get(key) for key in _HOST_ENV_KEYS}
    try:
        for key in _HOST_ENV_KEYS:
            os.environ.pop(key, None)
        os.environ.update(overrides)
        yield
    finally:
        for key, value in saved.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


COMMIT = "a" * 40
OLD_COMMIT = "b" * 40
TOP = "raylib-" + COMMIT


def add_file(package: tarfile.TarFile, name: str, text: str = "x\n") -> None:
    payload = text.encode("utf-8")
    info = tarfile.TarInfo(name)
    info.size = len(payload)
    package.addfile(info, io.BytesIO(payload))


def add_dir(package: tarfile.TarFile, name: str) -> None:
    info = tarfile.TarInfo(name)
    info.type = tarfile.DIRTYPE
    info.mode = 0o755
    package.addfile(info)


def fake_archive(path: Path, extra=None) -> None:
    """A tar.gz shaped like GitHub's raylib archive, a few bytes per file."""
    with tarfile.open(path, "w:gz") as package:
        for folder in ("", "/src", "/src/external", "/src/external/glfw", "/cmake",
                       "/examples", "/examples/core", "/projects", "/logo"):
            add_dir(package, TOP + folder)
        add_file(package, TOP + "/CMakeLists.txt", "project(raylib)\n")
        add_file(package, TOP + "/CMakeOptions.txt")
        add_file(package, TOP + "/LICENSE", "zlib\n")
        add_file(package, TOP + "/src/raylib.h", "/* raylib */\n")
        add_file(package, TOP + "/src/external/glfw/LICENSE.md")
        add_file(package, TOP + "/cmake/LibraryConfigurations.cmake")
        add_file(package, TOP + "/examples/core/core_basic_window.c")
        add_file(package, TOP + "/projects/README.md")
        add_file(package, TOP + "/logo/raylib.png")
        if extra:
            extra(package)


def expect_exit(action, label: str) -> None:
    try:
        action()
    except (SystemExit, tarfile.TarError):
        return
    raise AssertionError(label)


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        archive = root / "source.tar.gz"
        fake_archive(archive)

        # Only what CMake builds is unpacked.
        build = root / "build-dir"
        build.mkdir()
        source = build_raylib.extract_source(archive, build, COMMIT)
        assert source == build / TOP
        for kept in ("CMakeLists.txt", "CMakeOptions.txt", "LICENSE", "src/raylib.h",
                     "src/external/glfw/LICENSE.md", "cmake/LibraryConfigurations.cmake"):
            assert (source / kept).is_file(), f"{kept} was not unpacked"
        for skipped in ("examples", "projects", "logo"):
            assert not (source / skipped).exists(), f"{skipped}/ was unpacked"
        assert not list(build.glob(".extract-*")), "the scratch folder was left behind"

        # A tree that is already there is reused, not unpacked over: the
        # patches applied to it by an earlier run must survive.
        (source / "src/raylib.h").write_text("/* patched */\n", encoding="utf-8")
        assert build_raylib.extract_source(archive, build, COMMIT) == source
        assert (source / "src/raylib.h").read_text(encoding="utf-8") == "/* patched */\n"

        # Older pins are removed; this pin and unrelated folders stay.
        old = build / ("raylib-" + OLD_COMMIT)
        (old / "src").mkdir(parents=True)
        (old / "src/raylib.h").write_text("old\n", encoding="utf-8")
        for name in ("build", "raylib-notes", "raylib-" + "c" * 39):
            (build / name).mkdir()
        (build / ("raylib-" + "d" * 40)).write_text("a file, not a tree\n", encoding="utf-8")
        outside = root / ("raylib-" + "e" * 40)
        outside.mkdir()
        removed = build_raylib.prune_old_sources(build, source.name)
        assert removed == [old.name], removed
        assert not old.exists() and source.is_dir()
        for name in ("build", "raylib-notes", "raylib-" + "c" * 39, "raylib-" + "d" * 40):
            assert (build / name).exists(), f"{name} is not an old source tree but was removed"
        assert outside.is_dir(), "pruning left the build directory"
        assert build_raylib.prune_old_sources(build, source.name) == []

        # An archive of another commit has no folder for this pin: fail
        # instead of leaving an empty tree for CMake to trip over.
        other = root / "other"
        other.mkdir()
        expect_exit(lambda: build_raylib.extract_source(archive, other, OLD_COMMIT),
                    "an archive without the pinned folder was accepted")
        assert not (other / ("raylib-" + OLD_COMMIT)).exists()
        assert not list(other.glob(".extract-*"))

        # tarfile's "data" filter still guards the members that are unpacked:
        # a file that would land outside the destination stops the build.
        hostile = root / "hostile.tar.gz"
        fake_archive(hostile, lambda package: add_file(package, TOP + "/src/../../../escaped.txt"))
        target = root / "hostile-build"
        target.mkdir()
        expect_exit(lambda: build_raylib.extract_source(hostile, target, COMMIT),
                    "a path that leaves the build directory was unpacked")
        assert not (root / "escaped.txt").exists() and not (target / TOP).exists()

    # The member filter itself, including names that only look alike.
    keep = build_raylib.is_built_member
    assert keep(TOP, TOP, True) and keep(TOP + "/LICENSE", TOP, False)
    assert keep(TOP + "/src", TOP, True) and keep(TOP + "/src/rcore.c", TOP, False)
    assert not keep(TOP + "/examples", TOP, True)
    assert not keep(TOP + "/examples/core/x.c", TOP, False)
    assert not keep(TOP + "/srcs/x.c", TOP, False)
    assert not keep("other/src/x.c", TOP, False)

    # Resolve emcmake through PATH (handles emcmake.bat on Windows without shell=True).
    with patch.object(build_raylib.shutil, "which", return_value=r"C:\emsdk\emcmake.bat") as which:
        assert build_raylib.resolve_emcmake() == r"C:\emsdk\emcmake.bat"
        which.assert_called_once_with("emcmake")
    with patch.object(build_raylib.shutil, "which", return_value=None):
        expect_exit(build_raylib.resolve_emcmake, "missing emcmake must raise SystemExit")

    # write_gamepad_mappings & main argument validation / cmake command assembly.
    db_bytes = (
        "# comment\n"
        "03000000010000000100000001000000,PadA,a:b0,platform:Windows,\n"
        "03000000020000000200000002000000,PadB,a:b0,platform:Mac OS X,\n"
        "03000000030000000300000003000000,PadC,a:b0,platform:Linux,\n"
    ).encode("utf-8")
    db_sha = hashlib.sha256(db_bytes).hexdigest()
    with tempfile.TemporaryDirectory() as tmp2:
        root2 = Path(tmp2)
        db_file = root2 / "vendor/raylib/gamecontrollerdb/gamecontrollerdb.txt"
        db_file.parent.mkdir(parents=True)
        db_file.write_bytes(db_bytes)
        src_tree = root2 / TOP
        glfw_src = src_tree / "src/external/glfw/src"
        glfw_inc = src_tree / "src/external/glfw/include/GLFW"
        glfw_src.mkdir(parents=True)
        glfw_inc.mkdir(parents=True)
        (glfw_inc / "glfw3.h").write_text("/* h */\n", encoding="utf-8")
        (glfw_src / "mappings.h.in").write_text(
            "@GLFW_WIN32_MAPPINGS@\n@GLFW_COCOA_MAPPINGS@\n@GLFW_LINUX_MAPPINGS@\n",
            encoding="utf-8",
        )
        (glfw_src / "mappings.h").write_text("old\n", encoding="utf-8")
        with patch.object(build_raylib, "ROOT", root2):
            build_raylib.write_gamepad_mappings(src_tree, {"sha256": db_sha})
            mapped = (glfw_src / "mappings.h").read_text(encoding="utf-8")
            assert '"03000000010000000100000001000000,PadA,a:b0,platform:Windows,",' in mapped
            assert '"03000000020000000200000002000000,PadB,a:b0,platform:Mac OS X,",' in mapped
            assert '"03000000030000000300000003000000,PadC,a:b0,platform:Linux,",' in mapped
            # Calling again leaves mappings.h identical.
            build_raylib.write_gamepad_mappings(src_tree, {"sha256": db_sha})
            expect_exit(lambda: build_raylib.write_gamepad_mappings(src_tree, {"sha256": "0" * 64}),
                        "bad gamecontrollerdb checksum must fail")
            # Reject quotes/backslashes inside mapping strings.
            bad_db = b'03000000010000000100000001000000,"Bad",platform:Linux,\n'
            db_file.write_bytes(bad_db)
            expect_exit(
                lambda: build_raylib.write_gamepad_mappings(src_tree, {"sha256": hashlib.sha256(bad_db).hexdigest()}),
                "quote in mapping line must fail",
            )

        # main(): archive SHA mismatch, stale CMAKE_HOME_DIRECTORY wipe, and cmake flags.
        db_file.write_bytes(db_bytes)
        archive2 = root2 / "source.tar.gz"
        def add_glfw_extras(pkg):
            add_dir(pkg, TOP + "/src/external/glfw/include")
            add_dir(pkg, TOP + "/src/external/glfw/include/GLFW")
            add_file(pkg, TOP + "/src/external/glfw/include/GLFW/glfw3.h", "/* h */\n")
            add_dir(pkg, TOP + "/src/external/glfw/src")
            add_file(pkg, TOP + "/src/external/glfw/src/mappings.h.in",
                     "@GLFW_WIN32_MAPPINGS@\n@GLFW_COCOA_MAPPINGS@\n@GLFW_LINUX_MAPPINGS@\n")
            add_file(pkg, TOP + "/src/external/glfw/src/mappings.h", "old\n")
        fake_archive(archive2, extra=add_glfw_extras)
        arch_sha = hashlib.sha256(archive2.read_bytes()).hexdigest()
        (root2 / "vendor/raylib/manifest.json").write_text(json.dumps({
            "version": "6.2",
            "commit": COMMIT,
            "url": f"https://example.invalid/{COMMIT}",
            "sha256": arch_sha,
            "gamecontrollerdb": {"sha256": db_sha},
        }), encoding="utf-8")
        (root2 / "vendor/raylib/patches.json").write_text("{}", encoding="utf-8")
        bdir = root2 / "bdir"
        (bdir / "build").mkdir(parents=True)
        (bdir / "build/CMakeCache.txt").write_text(f"CMAKE_HOME_DIRECTORY:PATH=/tmp/raylib-{OLD_COMMIT}\n", encoding="utf-8")
        (bdir / "build/stale.txt").write_text("stale\n", encoding="utf-8")

        cmds = []
        def fake_cmake(cmd, **kw):
            cmds.append(cmd)
            if len(cmd) >= 2 and cmd[1] == "--build":
                (bdir / "build/raylib/include").mkdir(parents=True, exist_ok=True)
        with (
            _clean_build_env(RAYLIB_CACHE_DIR="none"),
            patch.object(build_raylib, "ROOT", root2),
            patch.object(build_raylib.subprocess, "run", side_effect=fake_cmake),
            patch.object(sys, "argv", [
                "build_raylib.py", "--build-dir", str(bdir), "--platform", "native",
                "--mode", "debug", "--null-audio", "--sanitize", "--archive", str(archive2),
            ]),
        ):
            build_raylib.main()
        assert not (bdir / "build/stale.txt").exists(), "stale CMakeCache directory was not wiped"
        assert "-DPLATFORM=Desktop" in cmds[0]
        cflags_arg = next(a for a in cmds[0] if a.startswith("-DCMAKE_C_FLAGS="))
        assert "-DMA_ENABLE_NULL" in cflags_arg and "-fsanitize=address,undefined" in cflags_arg

        (root2 / "vendor/raylib/manifest.json").write_text(json.dumps({
            "version": "6.2", "commit": COMMIT, "url": "https://example.invalid/wrong",
            "sha256": arch_sha, "gamecontrollerdb": {"sha256": db_sha},
        }), encoding="utf-8")
        with (
            _clean_build_env(RAYLIB_CACHE_DIR="none"),
            patch.object(build_raylib, "ROOT", root2),
            patch.object(sys, "argv", ["build_raylib.py", "--build-dir", str(bdir), "--archive", str(archive2)]),
        ):
            expect_exit(build_raylib.main, "mismatched url/commit in manifest must fail")

        # Shared compiled-artifact cache: miss builds and saves, second build-dir hits without CMake.
        (root2 / "vendor/raylib/manifest.json").write_text(json.dumps({
            "version": "6.2",
            "commit": COMMIT,
            "url": f"https://example.invalid/{COMMIT}",
            "sha256": arch_sha,
            "gamecontrollerdb": {"sha256": db_sha},
        }), encoding="utf-8")
        cache_dir = root2 / "shared-cache"
        b1 = root2 / "out1/raylib"
        b2 = root2 / "out2/raylib"
        b3 = root2 / "out3/raylib"
        b4 = root2 / "out4/raylib"
        b5 = root2 / "out5/raylib"
        seen_cmds: list[list[str]] = []
        cc_ver = {"text": "clang version 17.0.0\n"}

        def fake_build_and_cc(cmd, **kw):
            seen_cmds.append(cmd)
            if len(cmd) >= 2 and cmd[1] == "--version":
                return subprocess.CompletedProcess(cmd, 0, stdout=cc_ver["text"], stderr="")
            if len(cmd) >= 2 and cmd[1] == "--build":
                out_dir = Path(cmd[2])
                (out_dir / "raylib/include").mkdir(parents=True, exist_ok=True)
                (out_dir / "raylib/include/raylib.h").write_text("/* cached raylib */\n", encoding="utf-8")
                (out_dir / "raylib/libraylib.a").write_bytes(b"fake-libraylib")
            return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

        with (
            _clean_build_env(),
            patch.object(build_raylib, "ROOT", root2),
            patch.object(build_raylib.subprocess, "run", side_effect=fake_build_and_cc),
        ):
            # 1) Cache miss builds with --jobs 2 and saves to cache.
            with patch.object(sys, "argv", [
                "build_raylib.py", "--build-dir", str(b1), "--platform", "memory",
                "--mode", "debug", "--archive", str(archive2),
                "--cache-dir", str(cache_dir), "--jobs", "2",
            ]):
                build_raylib.main()
            build_cmd = next(c for c in seen_cmds if len(c) >= 2 and c[1] == "--build")
            assert "--parallel" in build_cmd and build_cmd[build_cmd.index("--parallel") + 1] == "2", build_cmd
            entries = [p for p in cache_dir.iterdir() if p.is_dir()]
            assert len(entries) == 1, entries

            # 2) Second build-dir hits cache without running CMake.
            seen_cmds.clear()
            with patch.object(sys, "argv", [
                "build_raylib.py", "--build-dir", str(b2), "--platform", "memory",
                "--mode", "debug", "--archive", str(archive2),
                "--cache-dir", str(cache_dir),
            ]):
                build_raylib.main()
            assert not any(c[0] == "cmake" for c in seen_cmds), seen_cmds
            assert (b2 / "build/raylib/libraylib.a").read_bytes() == b"fake-libraylib"
            assert (b2 / "build/raylib/include/raylib.h").is_file()
            assert (b2 / "build/raylib/include/GLFW/glfw3.h").is_file()
            assert (b2 / f"{TOP}/LICENSE").is_file()
            assert (b2 / f"{TOP}/src/external/glfw/LICENSE.md").is_file()

            # 3) Changing mode misses cache.
            seen_cmds.clear()
            with patch.object(sys, "argv", [
                "build_raylib.py", "--build-dir", str(b3), "--platform", "memory",
                "--mode", "release", "--archive", str(archive2),
                "--cache-dir", str(cache_dir),
            ]):
                build_raylib.main()
            assert any(c[0] == "cmake" for c in seen_cmds), seen_cmds

            # 4) Changing compiler version misses cache.
            cc_ver["text"] = "clang version 18.0.0\n"
            seen_cmds.clear()
            with patch.object(sys, "argv", [
                "build_raylib.py", "--build-dir", str(b4), "--platform", "memory",
                "--mode", "debug", "--archive", str(archive2),
                "--cache-dir", str(cache_dir),
            ]):
                build_raylib.main()
            assert any(c[0] == "cmake" for c in seen_cmds), seen_cmds

            # 5) --cache-dir none disables caching.
            cc_ver["text"] = "clang version 17.0.0\n"
            seen_cmds.clear()
            with patch.object(sys, "argv", [
                "build_raylib.py", "--build-dir", str(b5), "--platform", "memory",
                "--mode", "debug", "--archive", str(archive2),
                "--cache-dir", "none",
            ]):
                build_raylib.main()
            assert any(c[0] == "cmake" for c in seen_cmds), seen_cmds

            # 6) Cache-restored dir (notices only, no CMakeCache.txt) rebuilds cleanly on cache miss.
            seen_cmds.clear()
            with patch.object(sys, "argv", [
                "build_raylib.py", "--build-dir", str(b2), "--platform", "memory",
                "--mode", "release", "--archive", str(archive2),
                "--cache-dir", "none",
            ]):
                build_raylib.main()
            assert any(c[0] == "cmake" for c in seen_cmds), seen_cmds
            assert (b2 / f"{TOP}/CMakeLists.txt").is_file() and (b2 / f"{TOP}/src").is_dir()

            # 7) Cache save OSError warns without failing a successful build.
            b6 = root2 / "out6/raylib"
            unwritable = root2 / "unwritable-cache"
            stderr_buf = io.StringIO()
            real_copyfile = build_raylib.shutil.copyfile
            def fail_cache_copy(src, dst, *args, **kw):
                if str(unwritable) in str(dst):
                    raise OSError("disk full")
                return real_copyfile(src, dst, *args, **kw)
            with (
                patch.object(build_raylib.shutil, "copyfile", side_effect=fail_cache_copy),
                patch.object(sys, "stderr", stderr_buf),
                patch.object(sys, "argv", [
                    "build_raylib.py", "--build-dir", str(b6), "--platform", "memory",
                    "--mode", "release", "--archive", str(archive2),
                    "--cache-dir", str(unwritable),
                ]),
            ):
                build_raylib.main()
            assert "warning: could not save cache entry" in stderr_buf.getvalue(), stderr_buf.getvalue()

            # 8) Shared commit-keyed archives under cache_dir/archives survive a pin upgrade.
            pin_cache = root2 / "pin-cache"
            new_commit = "c" * 40
            new_top = f"raylib-{new_commit}"
            archive_new = root2 / "source-new.tar.gz"
            def add_glfw_new(pkg):
                add_dir(pkg, new_top + "/src/external/glfw/include")
                add_dir(pkg, new_top + "/src/external/glfw/include/GLFW")
                add_file(pkg, new_top + "/src/external/glfw/include/GLFW/glfw3.h", "/* h */\n")
                add_dir(pkg, new_top + "/src/external/glfw/src")
                add_file(pkg, new_top + "/src/external/glfw/src/mappings.h.in",
                         "@GLFW_WIN32_MAPPINGS@\n@GLFW_COCOA_MAPPINGS@\n@GLFW_LINUX_MAPPINGS@\n")
                add_file(pkg, new_top + "/src/external/glfw/src/mappings.h", "old\n")
            with tarfile.open(archive_new, "w:gz") as pkg:
                add_dir(pkg, new_top)
                add_file(pkg, new_top + "/CMakeLists.txt", "# cmake\n")
                add_file(pkg, new_top + "/LICENSE", "zlib\n")
                add_dir(pkg, new_top + "/src")
                add_file(pkg, new_top + "/src/raylib.h", "/* h */\n")
                add_dir(pkg, new_top + "/src/external/glfw")
                add_file(pkg, new_top + "/src/external/glfw/LICENSE.md", "zlib\n")
                add_glfw_new(pkg)
            new_bytes = archive_new.read_bytes()
            old_bytes = archive2.read_bytes()
            # Pre-populate the old commit archive, then build against the new pin.
            old_cached_arch = pin_cache / "archives" / f"raylib-{COMMIT[:12]}.tar.gz"
            old_cached_arch.parent.mkdir(parents=True, exist_ok=True)
            old_cached_arch.write_bytes(old_bytes)
            (root2 / "vendor/raylib/manifest.json").write_text(json.dumps({
                "version": "6.3",
                "commit": new_commit,
                "url": f"https://example.invalid/{new_commit}",
                "sha256": hashlib.sha256(new_bytes).hexdigest(),
                "gamecontrollerdb": {"sha256": db_sha},
            }), encoding="utf-8")

            class FakeResp:
                def __init__(self, data: bytes) -> None:
                    self._data = data
                def read(self) -> bytes:
                    return self._data
                def __enter__(self) -> "FakeResp":
                    return self
                def __exit__(self, *args) -> None:
                    return None

            b7 = root2 / "out7/raylib"
            with (
                patch.object(build_raylib.urllib.request, "urlopen", return_value=FakeResp(new_bytes)),
                patch.object(sys, "argv", [
                    "build_raylib.py", "--build-dir", str(b7), "--platform", "memory",
                    "--mode", "debug", "--cache-dir", str(pin_cache),
                ]),
            ):
                build_raylib.main()
            assert (pin_cache / "archives" / f"raylib-{new_commit[:12]}.tar.gz").is_file()
            assert old_cached_arch.is_file()

            # 9) Cache restore OSError warns, cleans up partials, and falls back to CMake.
            b8 = root2 / "out8/raylib"
            stderr_buf = io.StringIO()
            seen_cmds.clear()
            real_copytree = build_raylib.shutil.copytree
            def fail_restore_copytree(src, dst, *args, **kw):
                if str(b8) in str(dst):
                    (b8 / "build/raylib").mkdir(parents=True, exist_ok=True)
                    (b8 / "build/raylib/libraylib.a").write_bytes(b"partial")
                    raise OSError("unreadable cache file")
                return real_copytree(src, dst, *args, **kw)
            (root2 / "vendor/raylib/manifest.json").write_text(json.dumps({
                "version": "6.2",
                "commit": COMMIT,
                "url": f"https://example.invalid/{COMMIT}",
                "sha256": arch_sha,
                "gamecontrollerdb": {"sha256": db_sha},
            }), encoding="utf-8")
            with (
                patch.object(build_raylib.shutil, "copytree", side_effect=fail_restore_copytree),
                patch.object(sys, "stderr", stderr_buf),
                patch.object(sys, "argv", [
                    "build_raylib.py", "--build-dir", str(b8), "--platform", "memory",
                    "--mode", "debug", "--archive", str(archive2),
                    "--cache-dir", str(cache_dir),
                ]),
            ):
                build_raylib.main()
            assert "warning: could not restore cache entry" in stderr_buf.getvalue(), stderr_buf.getvalue()
            assert any(c[0] == "cmake" for c in seen_cmds), seen_cmds

            # 10) Unwritable cache_dir/archives falls back cleanly to build/source.tar.gz.
            b9 = root2 / "out9/raylib"
            blocked_cache = root2 / "blocked-cache"
            blocked_cache.write_text("not a directory", encoding="utf-8")
            stderr_buf = io.StringIO()
            with (
                patch.object(build_raylib.urllib.request, "urlopen", return_value=FakeResp(old_bytes)),
                patch.object(sys, "stderr", stderr_buf),
                patch.object(sys, "argv", [
                    "build_raylib.py", "--build-dir", str(b9), "--platform", "memory",
                    "--mode", "debug", "--cache-dir", str(blocked_cache),
                ]),
            ):
                build_raylib.main()
            assert "using build directory" in stderr_buf.getvalue(), stderr_buf.getvalue()
            assert (b9 / "source.tar.gz").is_file()

            # 11) Windows-style PermissionError on shared archive replace falls back safely.
            b10 = root2 / "out10/raylib"
            win_cache = root2 / "win-cache"
            stderr_buf = io.StringIO()
            real_replace = build_raylib.os.replace
            def fail_archive_replace(src, dst):
                if "archives" in str(dst):
                    raise PermissionError("file in use")
                return real_replace(src, dst)
            with (
                patch.object(build_raylib.urllib.request, "urlopen", return_value=FakeResp(old_bytes)),
                patch.object(build_raylib.os, "replace", side_effect=fail_archive_replace),
                patch.object(sys, "stderr", stderr_buf),
                patch.object(sys, "argv", [
                    "build_raylib.py", "--build-dir", str(b10), "--platform", "memory",
                    "--mode", "debug", "--cache-dir", str(win_cache),
                ]),
            ):
                build_raylib.main()
            assert "using build directory" in stderr_buf.getvalue(), stderr_buf.getvalue()
            assert (b10 / "source.tar.gz").is_file()

            # 12) SDKROOT / MACOSX_DEPLOYMENT_TARGET alter the cache key.
            ns = argparse.Namespace(platform="memory", mode="debug", sanitize=False, null_audio=False)
            pin_obj = {"sha256": arch_sha, "commit": COMMIT, "gamecontrollerdb": {"sha256": db_sha}}
            k_base = build_raylib.artifact_cache_key(pin_obj, b"{}", db_bytes, b"s", ns, "cc")
            with _clean_build_env(SDKROOT="/sdk/a"):
                k_sdk = build_raylib.artifact_cache_key(pin_obj, b"{}", db_bytes, b"s", ns, "cc")
            with _clean_build_env(MACOSX_DEPLOYMENT_TARGET="14.0"):
                k_target = build_raylib.artifact_cache_key(pin_obj, b"{}", db_bytes, b"s", ns, "cc")
            assert len({k_base, k_sdk, k_target}) == 3, (k_base, k_sdk, k_target)

            # 13) Web fingerprints and cache keys ignore ephemeral emsdk paths.
            web_ver = {"text": "emcc (Emscripten) 6.0.13\nCopyright (C) 2026\n"}
            emcc_a = str(root2 / "temp-emsdk/emcc")
            emcc_b = str(root2 / "emsdk-cache/emcc")
            clang_a = str(root2 / "bin-a/clang")
            clang_b = str(root2 / "bin-b/clang")
            active_emcc = {"path": emcc_a}
            active_clang = {"path": clang_a}

            def fake_which(name):
                if name == "emcc":
                    return active_emcc["path"]
                if name == "emcmake":
                    return "emcmake"
                if name == "clang":
                    return active_clang["path"]
                return name

            def fake_web_run(cmd, **kw):
                seen_cmds.append(cmd)
                if len(cmd) == 2 and cmd[1] == "--version":
                    return subprocess.CompletedProcess(cmd, 0, stdout=web_ver["text"], stderr="")
                if len(cmd) >= 3 and cmd[1] == "--build":
                    lib_dir = Path(cmd[2]) / "raylib"
                    (lib_dir / "include").mkdir(parents=True, exist_ok=True)
                    (lib_dir / "libraylib.a").write_bytes(b"fake-web-libraylib")
                    (lib_dir / "include/raylib.h").write_text("/* h */\n", encoding="utf-8")
                return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

            with (
                patch.object(build_raylib.shutil, "which", side_effect=fake_which),
                patch.object(build_raylib.subprocess, "run", side_effect=fake_web_run),
            ):
                fp_web_a = build_raylib.compiler_fingerprint("emcc", "web")
                active_emcc["path"] = emcc_b
                fp_web_b = build_raylib.compiler_fingerprint("emcc", "web")
                assert fp_web_a == fp_web_b and emcc_a not in fp_web_a and emcc_b not in fp_web_b, (fp_web_a, fp_web_b)
                web_ver["text"] = "emcc (Emscripten) 6.0.14\nCopyright (C) 2026\n"
                fp_web_c = build_raylib.compiler_fingerprint("emcc", "web")
                assert fp_web_c != fp_web_a, (fp_web_a, fp_web_c)

                fp_native_a = build_raylib.compiler_fingerprint("clang", "native")
                active_clang["path"] = clang_b
                fp_native_b = build_raylib.compiler_fingerprint("clang", "native")
                assert fp_native_a != fp_native_b, (fp_native_a, fp_native_b)

                ns_web = argparse.Namespace(platform="web", mode="release", sanitize=False, null_audio=False)
                with _clean_build_env(EMSDK="/tmp/emsdk-1", EM_CONFIG="/tmp/em1/.emscripten"):
                    kw_a = build_raylib.artifact_cache_key(pin_obj, b"{}", db_bytes, b"s", ns_web, fp_web_a)
                with _clean_build_env(EMSDK="/ws/emsdk-cache", EM_CONFIG="/ws/emsdk-cache/.emscripten"):
                    kw_b = build_raylib.artifact_cache_key(pin_obj, b"{}", db_bytes, b"s", ns_web, fp_web_b)
                    kw_c = build_raylib.artifact_cache_key(pin_obj, b"{}", db_bytes, b"s", ns_web, fp_web_c)
                assert kw_a == kw_b and kw_c != kw_a, (kw_a, kw_b, kw_c)

                # End-to-end web cache miss then hit across different EMSDK/EM_CONFIG and emcc path.
                web_ver["text"] = "emcc (Emscripten) 6.0.13\nCopyright (C) 2026\n"
                web_cache = root2 / "web-cache"
                wb1 = root2 / "out-web-1/raylib-web"
                wb2 = root2 / "out-web-2/raylib-web"
                seen_cmds.clear()
                active_emcc["path"] = emcc_a
                with (
                    _clean_build_env(EMSDK="/tmp/emsdk-1", EM_CONFIG="/tmp/em1/.emscripten"),
                    patch.object(sys, "argv", [
                        "build_raylib.py", "--build-dir", str(wb1), "--platform", "web",
                        "--mode", "release", "--archive", str(archive2),
                        "--cache-dir", str(web_cache),
                    ]),
                ):
                    build_raylib.main()
                assert any(c[0] == "emcmake" for c in seen_cmds), seen_cmds

                seen_cmds.clear()
                active_emcc["path"] = emcc_b
                with (
                    _clean_build_env(EMSDK="/ws/emsdk-cache", EM_CONFIG="/ws/emsdk-cache/.emscripten"),
                    patch.object(sys, "argv", [
                        "build_raylib.py", "--build-dir", str(wb2), "--platform", "web",
                        "--mode", "release", "--archive", str(archive2),
                        "--cache-dir", str(web_cache),
                    ]),
                ):
                    build_raylib.main()
                assert not any(c[0] in ("cmake", "emcmake") for c in seen_cmds), seen_cmds
                assert (wb2 / "build/raylib/libraylib.a").read_bytes() == b"fake-web-libraylib"
                assert (wb2 / "build/raylib/include/raylib.h").is_file()
                assert (wb2 / f"{TOP}/LICENSE").is_file()

        assert build_raylib.resolve_cache_dir("none") is None
        assert build_raylib.resolve_cache_dir("") is None
        expect_exit(lambda: build_raylib.resolve_jobs(0), "--jobs 0 must fail")
    print("build_raylib_test: ok")


if __name__ == "__main__":
    main()
