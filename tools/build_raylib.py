#!/usr/bin/env python3
"""Build the pinned SDL-free raylib dependency in project-local build storage."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
from pathlib import Path
import platform
import re
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--platform", choices=("native", "web", "memory"), default="native")
    parser.add_argument("--mode", choices=("debug", "release"), default="debug")
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--sanitize", action="store_true")
    # Test-only: real GLFW/OpenGL graphics with miniaudio's null playback
    # device, for CI machines that have a display but no sound hardware.
    parser.add_argument("--null-audio", action="store_true")
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--cache-dir", default=os.environ.get("RAYLIB_CACHE_DIR") or None,
                        help="Shared compiled-artifact cache directory ('none' disables)")
    parser.add_argument("--jobs", type=int, default=None,
                        help="Parallel jobs for cmake --build (default: RAYLIB_JOBS, "
                             "CMAKE_BUILD_PARALLEL_LEVEL, or min(cpu_count, 8))")
    args = parser.parse_args()
    jobs = resolve_jobs(args.jobs)
    cache_dir = resolve_cache_dir(args.cache_dir)
    pin = json.loads((ROOT / "vendor/raylib/manifest.json").read_text(encoding="utf-8"))
    # The commit names the folder inside the archive and the URL names the
    # archive, so a bump that changes one and not the other (a half-applied
    # Renovate update, say) would keep building the old source under the new
    # version. Refuse it here rather than trust the two to stay in step.
    if not pin["url"].endswith("/" + pin["commit"]):
        raise SystemExit("vendor/raylib/manifest.json: url is not the archive of the pinned commit")
    build = args.build_dir.resolve()
    build.mkdir(parents=True, exist_ok=True)
    output = build / "build"
    patches_bytes = (ROOT / "vendor/raylib/patches.json").read_bytes()
    db_bytes = (ROOT / "vendor/raylib/gamecontrollerdb/gamecontrollerdb.txt").read_bytes()
    cache_entry: Path | None = None
    if cache_dir is not None:
        compiler_id = compiler_fingerprint(args.cc, args.platform)
        if compiler_id:
            script_bytes = Path(__file__).read_bytes()
            key = artifact_cache_key(pin, patches_bytes, db_bytes, script_bytes, args, compiler_id)
            cache_entry = cache_dir / key
            if (not (output / "CMakeCache.txt").is_file()
                    and restore_cached_artifacts(cache_entry, build, pin["commit"])):
                prune_old_sources(build, "raylib-" + pin["commit"])
                print(f"build_raylib: restored cached artifacts ({key})")
                return
    archive = resolve_archive(args.archive, cache_dir, build, pin)
    source = extract_source(archive, build, pin["commit"])
    prune_old_sources(build, source.name)
    patches = json.loads((ROOT / "vendor/raylib/patches.json").read_text(encoding="utf-8"))
    for name, replacements in patches.items():
        path = source / name
        original = text = path.read_text(encoding="utf-8")
        for replacement in replacements:
            before, after = replacement["before"], replacement["after"]
            # A tree extracted by an earlier run is already patched. Look for
            # the result first: an "after" that keeps its "before" (a hunk
            # that only appends lines) would otherwise apply again each run.
            if text.count(after) == 1:
                continue
            if text.count(before) == 1:
                text = text.replace(before, after, 1)
            else:
                raise SystemExit(f"raylib patch does not match pinned source: {name}")
        if text != original:
            path.write_text(text, encoding="utf-8", newline="\n")
    write_gamepad_mappings(source, pin["gamecontrollerdb"])
    # A new pin extracts a new raylib-<commit> folder, and CMake refuses to
    # reuse a build tree configured from another source folder. Start that
    # tree afresh. Only the folder name is compared: CMake may spell the
    # absolute path differently from Python (C:/ against /c/ under MSYS2).
    cache = output / "CMakeCache.txt"
    if cache.is_file():
        homes = [line.split("=", 1)[1] for line in
                 cache.read_text(encoding="utf-8", errors="replace").splitlines()
                 if line.startswith("CMAKE_HOME_DIRECTORY:")]
        if not homes or homes[0].replace("\\", "/").rstrip("/").rsplit("/", 1)[-1] != source.name:
            shutil.rmtree(output)
    generator = "MinGW Makefiles" if os.name == "nt" else "Unix Makefiles"
    command = ["cmake", "-G", generator, "-S", str(source), "-B", str(output),
               "-DBUILD_EXAMPLES=OFF", "-DBUILD_SHARED_LIBS=OFF",
               "-DUSE_EXTERNAL_GLFW=OFF", "-DGLFW_BUILD_WAYLAND=OFF",
               "-DCUSTOMIZE_BUILD=OFF",
               "-DCMAKE_BUILD_TYPE=" + ("Debug" if args.mode == "debug" else "Release")]
    if args.platform == "web":
        # Size over speed for the download, like the Makefile's WEB_OPT. CMake
        # appends its Release flags (-O3) after CMAKE_C_FLAGS, so set them.
        command = [resolve_emcmake(), *command, "-DPLATFORM=Web", "-DCMAKE_C_FLAGS_RELEASE=-Os -DNDEBUG"]
    else:
        command += ["-DPLATFORM=" + ("Memory" if args.platform == "memory" else "Desktop"),
                    "-DCMAKE_C_COMPILER=" + args.cc]
        if args.mode == "release" and os.name != "nt":
            # Release executables link as PIE on Linux; the static library
            # must be position independent regardless of compiler defaults.
            command += ["-DCMAKE_POSITION_INDEPENDENT_CODE=ON"]
    # config.h wraps every SUPPORT_* default in #ifndef and the sources test
    # them with #if, so a -D...=0 here switches one feature off and leaves the
    # other upstream defaults alone, especially EndDrawing's automatic
    # polling/pacing. CUSTOMIZE_BUILD stays OFF: that mode drops config.h and
    # turns on extra features unless every option is pinned explicitly.
    #
    # The game and editor are 2D, draw with the built-in font, load only PNG
    # images and QOA (or WAV) sounds, and use GenImageColor (outside the generation
    # block) as their only generated image. Everything else is compiled out:
    # 3D models, other file formats, image export and procedural images, the
    # compression/hash helpers, input recording, gestures, the 3D camera,
    # clipboard images, and the F12 screenshot shortcut.
    flags = ["-ffp-contract=off",
             "-DSUPPORT_SCREEN_CAPTURE=0", "-DSUPPORT_MODULE_RMODELS=0",
             *(f"-DSUPPORT_FILEFORMAT_{name}=0" for name in
               ("BMP", "GIF", "QOI", "DDS", "TTF", "FNT", "OGG", "MP3", "XM", "MOD")),
             "-DSUPPORT_IMAGE_EXPORT=0", "-DSUPPORT_IMAGE_GENERATION=0",
             "-DSUPPORT_COMPRESSION_API=0", "-DSUPPORT_AUTOMATION_EVENTS=0",
             "-DSUPPORT_GESTURES_SYSTEM=0", "-DSUPPORT_CAMERA_SYSTEM=0",
             "-DSUPPORT_CLIPBOARD_IMAGE=0"]
    if args.platform == "memory" or args.null_audio:
        # Only miniaudio's null backend: playback "succeeds" without hardware.
        flags += ["-DMA_ENABLE_ONLY_SPECIFIC_BACKENDS", "-DMA_ENABLE_NULL"]
    if args.mode == "debug":
        # Debug builds debug this project, not the pinned raylib: keep its
        # symbols and asserts (CMake's Debug type) but optimize it. Unoptimized,
        # the Memory backend's software rasterizer and miniaudio's resampler
        # take over half the CPU time of every test, smoke and replay run.
        flags += ["-O2"]
    if args.mode == "release" and args.platform != "web" and platform.system() != "Darwin":
        # One section per function and per global, so the Makefile's
        # -Wl,--gc-sections can drop the raylib code the game never calls
        # (see GC_CFLAGS there). Apple's linker strips unused code per
        # symbol (-dead_strip) and needs no compile flag for it.
        flags += ["-ffunction-sections", "-fdata-sections"]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    if flags:
        command += ["-DCMAKE_C_FLAGS=" + " ".join(flags)]
    subprocess.run(command, check=True)
    subprocess.run(["cmake", "--build", str(output), "--parallel", str(jobs)], check=True)
    # Ordered text/shortcut commands chain the public callbacks of raylib's
    # GLFW backend. The Memory suite uses this header for test-owned callbacks.
    include = output / "raylib/include/GLFW"
    include.mkdir(exist_ok=True)
    shutil.copy2(source / "src/external/glfw/include/GLFW/glfw3.h", include / "glfw3.h")
    if cache_entry is not None:
        save_cached_artifacts(cache_entry, build, source)
    # libraylib.a is deliberately not touched here. When CMake found nothing
    # to rebuild, the library keeps its old timestamp, so the game objects that
    # depend on it are not recompiled. The Makefile records a successful run in
    # its own build-done.stamp file instead.


# What the build reads from the source archive: the library sources (with the
# bundled GLFW and the other single-file dependencies under src/external/),
# the CMake helper scripts, and the files at the top of the archive
# (CMakeLists.txt, CMakeOptions.txt, LICENSE and friends). The archive also
# carries examples/ (72 MB unpacked) and projects/ (9 MB), which nothing here
# compiles: BUILD_EXAMPLES is OFF.
BUILT_FOLDERS = ("src", "cmake")
OLD_SOURCE_NAME = re.compile(r"raylib-[0-9a-f]{40}")


def is_built_member(name: str, top: str, is_dir: bool) -> bool:
    """True when an archive member is part of what CMake builds.

    `top` is the archive's single top folder, raylib-<commit>. A member is
    kept when it is that folder itself, a file directly inside it, or
    anything in one of BUILT_FOLDERS. The other folders (examples/,
    projects/, parser/ ...) are not even created.
    """
    parts = name.rstrip("/").split("/")
    if parts[0] != top:
        return False
    if len(parts) == 1:
        return True
    if len(parts) == 2 and not is_dir:
        return True
    return parts[1] in BUILT_FOLDERS


def extract_source(archive: Path, build: Path, commit: str) -> Path:
    """Unpack the parts of the pinned archive that are built; return the tree.

    The tree is build/raylib-<commit>. An existing one is reused as it is
    (the caller re-applies the patches, which is a no-op when present). A new
    one is unpacked into a scratch folder first and renamed into place at the
    end, so an interrupted run never leaves a half-unpacked tree that the
    next run would take for a complete one.

    filter="data" is tarfile's own safety check: it refuses absolute paths,
    "..", links that point outside the destination and device files.
    """
    top = "raylib-" + commit
    source = build / top
    if (source / "CMakeLists.txt").is_file() and (source / "src").is_dir():
        return source
    scratch = build / f".extract-{os.getpid()}"
    shutil.rmtree(scratch, ignore_errors=True)
    try:
        with tarfile.open(archive, "r:gz") as package:
            members = [member for member in package.getmembers()
                       if is_built_member(member.name, top, member.isdir())]
            package.extractall(scratch, members=members, filter="data")
        if not (scratch / top / "CMakeLists.txt").is_file() or not (scratch / top / "src").is_dir():
            raise SystemExit(f"raylib archive has no {top}/CMakeLists.txt and {top}/src")
        if source.exists():
            shutil.rmtree(source)
        os.replace(scratch / top, source)
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    return source


def prune_old_sources(build: Path, keep: str) -> list[str]:
    """Delete the source trees of other pins from this build directory.

    Every raylib upgrade unpacks a new raylib-<commit> folder and the old
    one was never removed, so a long-lived build directory (or a CI cache)
    kept growing. Only folders directly inside `build` whose name is
    raylib-<40 hex digits> are touched; anything else a person put there
    stays. Returns the names removed, for the caller's log and the tests.
    """
    removed = []
    for entry in sorted(build.iterdir()):
        if entry.name == keep or not OLD_SOURCE_NAME.fullmatch(entry.name):
            continue
        if entry.is_symlink() or not entry.is_dir():
            continue
        shutil.rmtree(entry)
        removed.append(entry.name)
    for name in removed:
        print(f"build_raylib: removed the unpacked source of an older pin, {name}")
    return removed


MAPPING_PLATFORMS = (("WIN32", "platform:Windows"), ("COCOA", "platform:Mac OS X"),
                     ("LINUX", "platform:Linux"))


def write_gamepad_mappings(source: Path, pin: dict) -> None:
    """Regenerate GLFW's built-in gamepad mappings from the pinned database.

    Our input only reads controllers GLFW has a gamepad mapping for, so the
    mappings compiled into GLFW decide which pads work at all. This is GLFW's
    own update_mappings step (CMake/GenerateMappings.cmake) in Python, fed the
    checksum-pinned copy of SDL_GameControllerDB in vendor/raylib/ instead of
    a live download: Windows, macOS and Linux lines go, in file order, into
    the placeholders of the archive's own mappings.h.in, whose notices and
    built-in XInput entries stay as upstream wrote them.
    """
    database = ROOT / "vendor/raylib/gamecontrollerdb/gamecontrollerdb.txt"
    payload = database.read_bytes()
    if hashlib.sha256(payload).hexdigest() != pin["sha256"]:
        raise SystemExit(f"{database.relative_to(ROOT)} does not match its pinned checksum")
    groups: dict[str, list[str]] = {name: [] for name, _ in MAPPING_PLATFORMS}
    for line in payload.decode("utf-8").splitlines():
        if not line[:1] or line[0] not in "0123456789abcdefABCDEF":
            continue
        if '"' in line or "\\" in line:
            raise SystemExit("gamecontrollerdb.txt: a mapping would not be a plain C string")
        for name, marker in MAPPING_PLATFORMS:
            if marker in line:
                groups[name].append(f'"{line}",')
                break
    folder = source / "src/external/glfw/src"
    text = (folder / "mappings.h.in").read_text(encoding="utf-8")
    for name, lines in groups.items():
        placeholder = f"@GLFW_{name}_MAPPINGS@"
        if text.count(placeholder) != 1 or not lines:
            raise SystemExit(f"GLFW mappings.h.in: cannot fill {placeholder}")
        text = text.replace(placeholder, "\n".join(lines))
    target = folder / "mappings.h"
    if target.read_text(encoding="utf-8") != text:
        target.write_text(text, encoding="utf-8", newline="\n")


def resolve_jobs(explicit: int | None) -> int:
    """Resolve parallel build jobs for cmake --build."""
    if explicit is not None:
        if explicit < 1:
            raise SystemExit("--jobs must be at least 1")
        return explicit
    for env_name in ("RAYLIB_JOBS", "CMAKE_BUILD_PARALLEL_LEVEL"):
        raw = os.environ.get(env_name, "").strip()
        if raw:
            try:
                value = int(raw)
            except ValueError as exc:
                raise SystemExit(f"{env_name} must be a positive integer") from exc
            if value < 1:
                raise SystemExit(f"{env_name} must be at least 1")
            return value
    return min(os.cpu_count() or 2, 8)


def resolve_cache_dir(raw: str | None) -> Path | None:
    """Return the resolved artifact cache path, or None when caching is disabled."""
    if raw is None:
        return None
    cleaned = raw.strip()
    if not cleaned or cleaned.lower() == "none":
        return None
    return Path(cleaned).resolve()


def _archive_matches(path: Path, expected_sha256: str) -> bool:
    try:
        return path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == expected_sha256
    except OSError:
        return False


def _download_verified_archive(pin: dict) -> bytes:
    with urllib.request.urlopen(pin["url"], timeout=120) as response:
        payload = response.read()
    if hashlib.sha256(payload).hexdigest() != pin["sha256"]:
        raise SystemExit("raylib archive checksum mismatch")
    return payload


def _atomic_write_bytes(target: Path, payload: bytes) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_name(target.name + f".{os.getpid()}.part")
    try:
        partial.write_bytes(payload)
        os.replace(partial, target)
    finally:
        partial.unlink(missing_ok=True)


def resolve_archive(args_archive: Path | None, cache_dir: Path | None,
                    build: Path, pin: dict) -> Path:
    """Resolve and verify the pinned raylib source archive.

    Explicit --archive paths fail closed on checksum mismatch. Without
    --archive, caching stores commit-keyed archives under cache_dir/archives/
    on a best-effort basis and never unlinks a shared file, falling back to a
    build-local archive if the cache is unwritable or busy on Windows.
    """
    expected = pin["sha256"]
    if args_archive is not None:
        if args_archive.is_file():
            if not _archive_matches(args_archive, expected):
                raise SystemExit("raylib archive checksum mismatch")
            return args_archive
        payload = _download_verified_archive(pin)
        try:
            _atomic_write_bytes(args_archive, payload)
        except OSError:
            if _archive_matches(args_archive, expected):
                return args_archive
            raise
        if not _archive_matches(args_archive, expected):
            raise SystemExit("raylib archive checksum mismatch")
        return args_archive

    local = build / "source.tar.gz"
    if cache_dir is not None:
        shared = cache_dir / "archives" / f"raylib-{pin['commit'][:12]}.tar.gz"
        if _archive_matches(shared, expected):
            return shared
        payload = _download_verified_archive(pin)
        try:
            _atomic_write_bytes(shared, payload)
            return shared
        except OSError as exc:
            if _archive_matches(shared, expected):
                return shared
            sys.stderr.write(
                f"build_raylib: warning: could not store shared archive ({exc}); using build directory\n"
            )
            _atomic_write_bytes(local, payload)
            return local

    if _archive_matches(local, expected):
        return local
    payload = _download_verified_archive(pin)
    _atomic_write_bytes(local, payload)
    return local


def compiler_fingerprint(cc: str, platform_name: str) -> str:
    """Return a stable identity and version string for the compiler binary."""
    binary = shutil.which("emcc") if platform_name == "web" else (shutil.which(cc) or cc)
    if not binary:
        return ""
    try:
        resolved = str(Path(binary).resolve())
    except OSError:
        resolved = binary
    try:
        result = subprocess.run([binary, "--version"], capture_output=True, text=True, check=False)
    except OSError:
        return ""
    if result.returncode != 0:
        return ""
    lines = (result.stdout + result.stderr).splitlines()
    header = [line.strip() for line in lines[:2] if line.strip()]
    if platform_name == "web":
        # setup-emsdk installs under /home/runner/work/_temp/... on a cache miss
        # and under $GITHUB_WORKSPACE/emsdk-cache/... on a cache hit while
        # shipping identical compilers, so omit the binary path for web builds.
        return "\n".join(header)
    return "\n".join([resolved, *header])


def artifact_cache_key(pin: dict, patches_bytes: bytes, db_bytes: bytes,
                       script_bytes: bytes, args, compiler_id: str) -> str:
    """Content-addressed cache key covering all inputs that shape libraylib.a."""
    env_names = (
        "SDKROOT",
        "MACOSX_DEPLOYMENT_TARGET",
        "CMAKE_OSX_SYSROOT",
        "CMAKE_OSX_ARCHITECTURES",
        "CFLAGS",
        "CPPFLAGS",
        "LDFLAGS",
    )
    hasher = hashlib.sha256()
    parts = (
        pin["sha256"],
        pin["commit"],
        pin["gamecontrollerdb"]["sha256"],
        args.platform,
        args.mode,
        "sanitize" if args.sanitize else "nosanitize",
        "nullaudio" if args.null_audio else "deviceaudio",
        compiler_id,
        platform.system(),
        platform.machine(),
        os.name,
        *(f"{name}={os.environ.get(name, '')}" for name in env_names),
    )
    for part in parts:
        hasher.update(part.encode("utf-8"))
        hasher.update(b"\0")
    for blob in (patches_bytes, db_bytes, script_bytes):
        hasher.update(str(len(blob)).encode("ascii"))
        hasher.update(b":")
        hasher.update(blob)
        hasher.update(b"\0")
    return hasher.hexdigest()[:24]


def _copy_notice_files(source: Path, dest_root: Path) -> None:
    """Copy the upstream notice files tools/package_release.py reads."""
    dest_root.mkdir(parents=True, exist_ok=True)
    license_file = source / "LICENSE"
    if license_file.is_file():
        shutil.copyfile(license_file, dest_root / "LICENSE")
    glfw_license = source / "src/external/glfw/LICENSE.md"
    if glfw_license.is_file():
        target = dest_root / "src/external/glfw/LICENSE.md"
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(glfw_license, target)
    external_dir = source / "src/external"
    if external_dir.is_dir():
        ext_dst = dest_root / "src/external"
        ext_dst.mkdir(parents=True, exist_ok=True)
        for path in sorted(external_dir.iterdir()):
            if path.is_file() and path.suffix in {".h", ".c"}:
                shutil.copyfile(path, ext_dst / path.name)


def restore_cached_artifacts(entry: Path, build: Path, commit: str) -> bool:
    """Materialize cached libraylib.a, headers and notices into `build` if complete."""
    meta_path = entry / "meta.json"
    lib_src = entry / "libraylib.a"
    inc_src = entry / "include"
    notices_src = entry / "notices"
    if (not meta_path.is_file() or not lib_src.is_file()
            or not (inc_src / "raylib.h").is_file()
            or not (notices_src / "LICENSE").is_file()):
        return False
    try:
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return False
    if meta.get("key") != entry.name or meta.get("commit") != commit:
        return False
    lib_dst = build / "build/raylib/libraylib.a"
    inc_dst = build / "build/raylib/include"
    source_dst = build / ("raylib-" + commit)
    try:
        lib_dst.parent.mkdir(parents=True, exist_ok=True)
        if inc_dst.exists():
            shutil.rmtree(inc_dst)
        shutil.copytree(inc_src, inc_dst, copy_function=shutil.copyfile)
        shutil.copyfile(lib_src, lib_dst)
        shutil.copytree(notices_src, source_dst, dirs_exist_ok=True, copy_function=shutil.copyfile)
    except OSError as exc:
        lib_dst.unlink(missing_ok=True)
        shutil.rmtree(inc_dst, ignore_errors=True)
        sys.stderr.write(f"build_raylib: warning: could not restore cache entry ({exc})\n")
        return False
    return True


def save_cached_artifacts(entry: Path, build: Path, source: Path) -> None:
    """Atomically publish compiled libraylib.a, headers and notices to the cache."""
    lib_src = build / "build/raylib/libraylib.a"
    inc_src = build / "build/raylib/include"
    if not lib_src.is_file() or not (inc_src / "raylib.h").is_file() or entry.exists():
        return
    stage = entry.parent / f".stage-{entry.name}-{os.getpid()}"
    try:
        entry.parent.mkdir(parents=True, exist_ok=True)
        shutil.rmtree(stage, ignore_errors=True)
        stage.mkdir(parents=True)
        shutil.copyfile(lib_src, stage / "libraylib.a")
        shutil.copytree(inc_src, stage / "include", copy_function=shutil.copyfile)
        _copy_notice_files(source, stage / "notices")
        (stage / "meta.json").write_text(
            json.dumps({"key": entry.name, "commit": source.name.removeprefix("raylib-")}) + "\n",
            encoding="utf-8",
        )
        os.replace(stage, entry)
    except OSError as exc:
        # Cache persistence is best-effort: keep a successful raylib build usable.
        sys.stderr.write(f"build_raylib: warning: could not save cache entry ({exc})\n")
    finally:
        shutil.rmtree(stage, ignore_errors=True)


def resolve_emcmake() -> str:
    """Resolve emcmake (emcmake.bat on Windows) without shell=True."""
    emcmake = shutil.which("emcmake")
    if not emcmake:
        raise SystemExit("emcmake is required on PATH for WebAssembly builds")
    return emcmake


if __name__ == "__main__":
    main()
