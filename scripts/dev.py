#!/usr/bin/env python3
"""EasyMrp build entry points used by scripts/dev.sh."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
import tomllib
import zipfile

ROOT = Path(__file__).resolve().parent.parent
PARENT = ROOT.parent
BUILD = ROOT / "build"
DIST = ROOT / "dist"
TARGET = "aarch64-unknown-linux-gnu"
TIER = "lite"
ENTRY = "bin/easy-mrp"
APP_SOURCES = ["main.c", "settings.c", "layout.c", "logic.c", "program_data.c", "mrp_meta.c",
               "text_edit.c", "pinyin.c"]
CORE_SOURCES = [
    "audio.c", "midi_synth.c", "bridge.c", "fileLib.c", "network.c", "vmrp.c", "utils.c",
    "rbtree.c", "memory.c", "cJSON.c", "guest_memory.c", "arm_runtime.c",
    "cfunction_patch.c",
    "resource_pack.c", "miniz.c", "miniz_tdef.c",
    "miniz_tinfl.c", "miniz_zip.c",
]


def _first_existing(candidates: list[Path | None]) -> Path | None:
    for candidate in candidates:
        if candidate and candidate.exists():
            return candidate
    return None


def find_zig() -> Path:
    env = os.environ.get("ZIG")
    found = _first_existing([
        Path(env) if env else None,
        PARENT / ".tools" / "zig-py" / "ziglang" / "zig.exe",
        PARENT / ".tools" / "zig" / "zig.exe",
    ])
    if not found:
        which = shutil.which("zig")
        found = Path(which) if which else None
    if not found:
        raise SystemExit("zig was not found. Set ZIG=/path/to/zig (Zig 0.13.x is recommended).")
    return found


def find_cargo() -> Path:
    env = os.environ.get("CARGO")
    found = _first_existing([
        Path(env) if env else None,
        PARENT / ".tools" / "cargo" / "bin" / ("cargo.exe" if sys.platform == "win32" else "cargo"),
    ])
    if not found:
        which = shutil.which("cargo")
        if which:
            found = Path(which)
    if not found:
        raise SystemExit(
            "cargo was not found. Install the aarch64-unknown-linux-gnu target, "
            "or set CARGO to a cargo executable.")
    return found


def find_sdl_include() -> Path:
    env = os.environ.get("SDL2_INCLUDE")
    candidates = [
        Path(env) if env else None,
        PARENT / ".tools" / "sdl2-inc",
        ROOT / "third_party" / "SDL2" / "include",
    ]
    found = _first_existing(candidates)
    if not found or not (found / "SDL2" / "SDL.h").is_file():
        raise SystemExit(
            "SDL2 headers were not found. Set SDL2_INCLUDE to a directory containing SDL2/SDL.h "
            "(for example the include directory of SDL2 2.32.10).")
    return found


def find_sdl_lib() -> Path:
    env = os.environ.get("GIZLET_SDL2_LIB")
    found = _first_existing([
        Path(env) if env else None,
        PARENT / ".tools" / "runtime1" / "lib" / "libSDL2-2.0.so.0",
        ROOT / "third_party" / "runtime1" / "libSDL2-2.0.so.0",
    ])
    if not found:
        raise SystemExit(
            "Runtime 1's libSDL2-2.0.so.0 was not found. Set GIZLET_SDL2_LIB to its path.")
    return found


def find_sdl_dll() -> Path:
    env = os.environ.get("SDL2_DLL")
    found = _first_existing([
        Path(env) if env else None,
        PARENT / ".tools" / "sdl2-win" / "sdl2dll" / "dll" / "SDL2.dll",
        ROOT / "third_party" / "SDL2" / "SDL2.dll",
        BUILD / "preview" / "SDL2.dll",
    ])
    if not found:
        raise SystemExit("SDL2.dll was not found. Set SDL2_DLL to the SDL2 2.32.x x64 DLL.")
    return found


def run(command: list[str], *, cwd: Path = ROOT, env: dict | None = None) -> None:
    printable = " ".join(str(part) for part in command)
    print(f"+ {printable}", flush=True)
    result = subprocess.run([str(part) for part in command], cwd=str(cwd), env=env)
    if result.returncode != 0:
        raise SystemExit(result.returncode)


def _host_target() -> str | None:
    if sys.platform == "win32":
        return "x86_64-windows-gnu"
    return None


def test_command(_: list[str]) -> int:
    zig = find_zig()
    out_dir = BUILD / "tests"
    out_dir.mkdir(parents=True, exist_ok=True)
    exe = out_dir / ("test_core.exe" if sys.platform == "win32" else "test_core")
    command = [str(zig), "cc"]
    target = _host_target()
    if target:
        command += ["-target", target]
    command += [
        "-std=c11", "-O2", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
        f"-I{ROOT / 'src'}",
        str(ROOT / "tests" / "test_core.c"),
        str(ROOT / "src" / "settings.c"),
        str(ROOT / "src" / "layout.c"),
        str(ROOT / "src" / "logic.c"),
        str(ROOT / "src" / "program_data.c"),
        str(ROOT / "src" / "mrp_meta.c"),
        str(ROOT / "src" / "cfunction_patch.c"),
        str(ROOT / "src" / "text_edit.c"),
        str(ROOT / "src" / "pinyin.c"),
        "-o", str(exe),
    ]
    run(command)
    run([str(exe)])

    resource_exe = out_dir / ("test_resource_pack.exe" if sys.platform == "win32" else "test_resource_pack")
    resource_command = [str(zig), "cc"]
    if target:
        resource_command += ["-target", target]
    resource_command += [
        "-std=gnu11", "-O2", "-w", f"-I{ROOT / 'src'}",
        str(ROOT / "tests" / "test_resource_pack.c"),
        str(ROOT / "src" / "resource_pack.c"),
        str(ROOT / "src" / "miniz.c"),
        str(ROOT / "src" / "miniz_tdef.c"),
        str(ROOT / "src" / "miniz_tinfl.c"),
        str(ROOT / "src" / "miniz_zip.c"),
        "-o", str(resource_exe),
    ]
    run(resource_command)
    with tempfile.TemporaryDirectory(prefix="easymrp-resource-test-") as temp:
        run([str(resource_exe), str(ROOT / "runtime" / "mythroad.zip"), temp])
    return 0


def compile_preview() -> Path:
    if sys.platform != "win32":
        raise SystemExit(
            "The desktop preview is built for Windows x64. On this host, use `./scripts/dev.sh test`, "
            "`./scripts/dev.sh package aarch64-unknown-linux-gnu`, and test the resulting .gzl on a handheld.")
    zig = find_zig()
    sdl_inc = find_sdl_include()
    sdl_dll = find_sdl_dll()
    out_dir = BUILD / "preview"
    out_dir.mkdir(parents=True, exist_ok=True)
    exe = out_dir / "easymrp-preview.exe"
    sources = [str(ROOT / "src" / name) for name in APP_SOURCES]
    command = [
        str(zig), "cc", "-target", "x86_64-windows-gnu", "-std=c11", "-O2", "-w",
        "-DEASYMRP_PREVIEW", "-DSDL_MAIN_HANDLED", f"-I{ROOT / 'src'}", f"-I{sdl_inc}",
        *sources, str(sdl_dll), "-o", str(exe),
    ]
    run(command)
    shutil.copy2(sdl_dll, out_dir / "SDL2.dll")
    print(f"Preview: {exe}")
    return exe


def build_command(args: list[str]) -> int:
    compile_preview()
    return 0


def run_command(args: list[str]) -> int:
    if args and args[0] == "--":
        args = args[1:]
    exe = compile_preview()
    env = os.environ.copy()
    return subprocess.run([str(exe), *args], cwd=str(ROOT), env=env).returncode


def compile_rust_core() -> Path:
    """Build the rdynarmic A32 backend static library for AArch64 Linux."""
    cargo = find_cargo()
    core = ROOT / "rust" / "core"
    env = os.environ.copy()
    tools = PARENT / ".tools"
    local_rustup = tools / "rustup"
    local_cargo = tools / "cargo"
    if local_rustup.is_dir():
        env.setdefault("RUSTUP_HOME", str(local_rustup))
        if sys.platform == "win32":
            env.setdefault("RUSTUP_TOOLCHAIN", "stable-x86_64-pc-windows-gnu")
    if local_cargo.is_dir():
        env.setdefault("CARGO_HOME", str(local_cargo))
    env.setdefault("CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER", "rust-lld")
    target_dir = BUILD / "rust-core"
    env.setdefault("CARGO_TARGET_DIR", str(target_dir))
    run([
        str(cargo), "build", "--lib", "--release", "--locked",
        "--target", TARGET,
        "--manifest-path", str(core / "Cargo.toml"),
    ], cwd=core, env=env)
    lib = target_dir / TARGET / "release" / "libeasy_mrp_core.a"
    if not lib.is_file():
        raise SystemExit(f"Rust core static library was not produced: {lib}")
    print(f"Rust core static library: {lib} ({lib.stat().st_size} bytes)")
    return lib


def compile_aarch64() -> Path:
    zig = find_zig()
    sdl_inc = find_sdl_include()
    sdl_lib = find_sdl_lib()
    rust_core = compile_rust_core()
    out_dir = BUILD / "aarch64"
    out_dir.mkdir(parents=True, exist_ok=True)
    exe = out_dir / "easy-mrp"
    sources = [str(ROOT / "src" / name) for name in (*APP_SOURCES, *CORE_SOURCES)]
    command = [
        str(zig), "cc", "-target", "aarch64-linux-gnu.2.36", "-std=gnu11", "-D_GNU_SOURCE",
        "-O2", "-w", "-DVMRP",
        f"-I{ROOT / 'src'}", f"-I{ROOT / 'src' / 'header'}", f"-I{sdl_inc}",
        *sources, "-Wl,--no-as-needed", str(rust_core), str(sdl_lib),
        "-lgcc_s",
        "-Wl,-rpath,$ORIGIN/../runtime/lib", "-Wl,--allow-shlib-undefined",
        # Release binaries do not ship DWARF/symbol tables.  Keeping them
        # inflated the ARM64 executable to 5.15 MB (about 3.06 MB was debug
        # data); stripping symbols cuts roughly 0.69 MB from the compressed
        # store package without changing generated code.
        "-s", "-lpthread", "-lm", "-ldl", "-lrt", "-o", str(exe),
    ]
    run(command)
    print(f"aarch64 binary: {exe} ({exe.stat().st_size} bytes)")
    return exe


def descriptor_for_asset(spec_asset: dict) -> dict:
    result = {
        "name": spec_asset["name"],
        "kind": spec_asset.get("kind", "dir"),
        "mount": spec_asset.get("mount", ""),
        "download": bool(spec_asset.get("download", True)),
        "required": bool(spec_asset.get("required", True)),
    }
    for key in ("title", "titles", "detect"):
        if key in spec_asset:
            result[key] = spec_asset[key]
    return result


def build_manifest(spec: dict, package: dict) -> dict:
    manifest = {
        "schema": 3,
        "kind": "app",
        "id": spec["id"],
        "name": spec["name"],
        "version": spec["version"],
        "runtime": spec["runtime"],
        "target": package["target"],
        "tier": package["tier"],
        "entry": package["entry"],
        "icon": "icon.png",
        "platform": spec.get("platform", "native"),
    }
    if spec.get("assets"):
        manifest["schema"] = 5
        manifest["assets"] = [descriptor_for_asset(asset) for asset in spec.get("assets", [])]
    for key in ("names", "description", "descriptions", "color"):
        if key in spec:
            manifest[key] = spec[key]
    return manifest


def write_checksums(stage: Path) -> list[Path]:
    checksums = stage / "CHECKSUMS"
    files = sorted(path for path in stage.rglob("*") if path.is_file() and path != checksums)
    lines = []
    for path in files:
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        lines.append(f"{digest}  {path.relative_to(stage).as_posix()}\n")
    checksums.write_text("".join(lines), encoding="utf-8", newline="\n")
    return files


def package_command(args: list[str]) -> int:
    targets = [arg for arg in args if not arg.startswith("-")]
    if targets and targets != [TARGET]:
        raise SystemExit(f"Only {TARGET} is supported; got: {', '.join(targets)}")
    spec = tomllib.loads((ROOT / "gizlet.toml").read_text(encoding="utf-8"))
    packages = [p for p in spec.get("packages", []) if p.get("target") == TARGET]
    if len(packages) != 1:
        raise SystemExit("gizlet.toml must declare exactly one aarch64-unknown-linux-gnu package")
    package = packages[0]
    if package.get("tier") != TIER:
        raise SystemExit("This packer expects the tier = \"lite\" package")
    exe = compile_aarch64()

    stage_root = BUILD / "package" / "easy-mrp"
    if stage_root.exists():
        shutil.rmtree(stage_root)
    (stage_root / "bin").mkdir(parents=True)
    (stage_root / "runtime" / "lib").mkdir(parents=True)
    (stage_root / "assets" / "fonts").mkdir(parents=True)
    (stage_root / "licenses").mkdir(parents=True)

    shutil.copy2(exe, stage_root / "bin" / "easy-mrp")
    shutil.copy2(ROOT / "runtime" / "cfunction.ext", stage_root / "runtime" / "cfunction.ext")
    shutil.copy2(ROOT / "runtime" / "mythroad.zip", stage_root / "runtime" / "mythroad.zip")
    for path in sorted((ROOT / "runtime" / "lib").iterdir()):
        if path.is_file():
            shutil.copy2(path, stage_root / "runtime" / "lib" / path.name)
    for path in sorted((ROOT / "assets" / "fonts").iterdir()):
        if path.is_file():
            shutil.copy2(path, stage_root / "assets" / "fonts" / path.name)
    shutil.copy2(ROOT / "assets" / "app-icon.rgba", stage_root / "assets" / "app-icon.rgba")
    shutil.copy2(ROOT / "LICENSE", stage_root / "licenses" / "EasyMrp-GPL-3.0.txt")
    shutil.copy2(ROOT / "THIRD_PARTY_NOTICES.md", stage_root / "licenses" / "THIRD_PARTY_NOTICES.md")
    notices = ROOT / "licenses"
    if notices.is_dir():
        for path in sorted(notices.iterdir()):
            if path.is_file():
                shutil.copy2(path, stage_root / "licenses" / path.name)
    shutil.copy2(ROOT / "store" / "icon.png", stage_root / "icon.png")

    manifest = build_manifest(spec, package)
    (stage_root / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    write_checksums(stage_root)

    DIST.mkdir(exist_ok=True)
    # Short, human-friendly package filename: easymrp-<version>.gzl.  The
    # manifest inside still carries the hosted reverse-DNS id, target and tier;
    # gizlet-publish reads those fields to match packages, not the filename.
    short_name = "".join(ch for ch in spec["name"].lower() if ch.isalnum()) or "mrp"
    output = DIST / f"{short_name}-{spec['version']}.gzl"
    executable_paths = {"bin/easy-mrp"}
    files = sorted(path for path in stage_root.rglob("*") if path.is_file())
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9, allowZip64=False) as archive:
        for path in files:
            relative = path.relative_to(stage_root).as_posix()
            info = zipfile.ZipInfo(relative, date_time=(2024, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3
            mode = 0o100755 if relative in executable_paths else 0o100644
            info.external_attr = mode << 16
            info.flag_bits |= 0x800  # UTF-8 file names
            archive.writestr(info, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
    print(f"Package: {output} ({output.stat().st_size} bytes)")
    return 0


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: dev.py run|build|test|package [args...]", file=sys.stderr)
        return 2
    command = sys.argv[1]
    args = sys.argv[2:]
    if command == "test":
        return test_command(args)
    if command == "build":
        return build_command(args)
    if command == "run":
        return run_command(args)
    if command == "package":
        return package_command(args)
    print(f"Unknown command: {command}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
