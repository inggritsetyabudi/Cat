#!/usr/bin/env python3
"""Install `claw` into the `.claw` home (ratified 2026-12-31).

Layout (one rule on every OS; GNU/Linux x86_64 is the
proven target, the Windows form is laptop-proven, and the
shim matches the toolchain's OS -- POSIX sh, or claw.cmd
execing bin/claw.exe on Windows):

    $CLAW_HOME/                  default ~/.claw
                                 (Windows: %USERPROFILE%\\.claw)
      bin/claw[.cmd]             shim: execs the selected
                                 toolchain's real compiler
      toolchains/<version>-<triple>/
        bin/claw[.exe]           the real compiler
        stdlib/                  versioned with the compiler
        lib/                     only when the source ships it
        .claw-toolchain.toml     installer manifest (hashes)
      config.toml                default-toolchain = "..."

Folders are lazy: no cache/, logs/, tmp/ or lib/ is created as
decoration; each appears with its first real file, owned by
whoever writes it. Versions sit side by side without symlinks.
Reinstalling the same version with identical content is a
no-op; the same version with different content is refused by
name (uninstall first, or install under its real version) --
a toolchain folder never silently changes meaning. The
portable tarball form stays valid: this installer also
accepts that tarball (or its extracted folder) as the source,
and using the extracted folder directly keeps working.

The installer never edits shell startup files or PATH; it
prints the one PATH line to add. Uninstall removes only what
the installer owns (a toolchain carrying its manifest, its
shim, its default-toolchain line) and leaves foreign files in
the home untouched.

Usage:
    install_claw.py install --claw-binary build/claw
    install_claw.py install --tarball claw-v0.4.0-x86_64-unknown-linux-gnu.tar.gz
    install_claw.py install --from-dir extracted/claw-v0.4.0-x86_64-unknown-linux-gnu
    install_claw.py list
    install_claw.py set-default --toolchain 0.4.0-x86_64-unknown-linux-gnu
    install_claw.py uninstall --toolchain 0.4.0-x86_64-unknown-linux-gnu

--claw-home overrides $CLAW_HOME (default ~/.claw). --version
defaults to the binary's own `claw --version`, or the tarball
name; --triple defaults to this host's triple.
"""

import argparse
import hashlib
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

MANIFEST = ".claw-toolchain.toml"
SHIM_MARKER = "# claw shim -- written by install_claw.py"
VERSION_RE = re.compile(
    r"[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?")
TRIPLE_RE = re.compile(r"[0-9A-Za-z_]+(-[0-9A-Za-z_.]+)+")
TARBALL_RE = re.compile(
    r"claw-v(?P<version>[0-9]+\.[0-9]+\.[0-9]+"
    r"(?:-[0-9A-Za-z.-]+)?)-(?P<triple>[0-9A-Za-z_.-]+)"
    r"\.tar\.gz")


def fail(message):
    raise SystemExit(f"install_claw: {message}")


def host_triple():
    machine = platform.machine().lower()
    system = platform.system().lower()
    arch = {"x86_64": "x86_64", "amd64": "x86_64",
            "aarch64": "aarch64", "arm64": "aarch64"}.get(machine)
    if arch is None:
        fail(f"unknown host architecture {machine!r}; "
             f"pass --triple explicitly")
    if system == "linux":
        return f"{arch}-unknown-linux-gnu"
    if system == "darwin":
        return f"{arch}-apple-darwin"
    if system == "windows":
        return f"{arch}-pc-windows-msvc"
    fail(f"unknown host OS {system!r}; pass --triple explicitly")


def claw_home(explicit):
    raw = explicit or os.environ.get("CLAW_HOME") or "~/.claw"
    home = pathlib.Path(raw).expanduser()
    if not home.is_absolute():
        home = pathlib.Path.cwd() / home
    home = pathlib.Path(os.path.normpath(home))
    if home == pathlib.Path(home.anchor):
        fail(f"refusing to install into the filesystem root; "
             f"CLAW_HOME names the .claw folder itself")
    if home == pathlib.Path.home():
        fail(f"refusing CLAW_HOME={home}: that is the home "
             f"directory itself; the layout home is "
             f"{home / '.claw'}")
    return home


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


# A source tree as {relative posix path: absolute file}. The
# binary lands at bin/claw, the stdlib at stdlib/, companion
# artifacts at lib/ only when the source really ships them.
def collect_tree(root, prefix, files):
    if not root.is_dir():
        fail(f"source folder not found: {root}")
    for path in sorted(root.rglob("*")):
        if path.is_symlink():
            fail(f"source contains a symlink ({path}); a "
                 f"toolchain is self-contained, so install "
                 f"from a real tree, not links out of it")
        if path.is_file():
            rel = path.relative_to(root).as_posix()
            files[f"{prefix}/{rel}"] = path
    # Empty source folders are not copied: no decoration.


def require_stdlib_package(root):
    """The stdlib is the official `std` library package: its
    claw.toml manifest and root lib.cat gate must ship with
    the compiler, or every `std.*` import fails at the gate."""
    for name in ("claw.toml", "lib.cat"):
        if not (root / name).is_file():
            fail(f"stdlib at {root} is not the official std "
                 f"package: missing {name} (the stdlib ships "
                 f"as a library package, claw.toml + lib.cat "
                 f"gate, inside the toolchain)")
    if not (root / "std").is_dir():
        fail(f"no stdlib/std in {root}; the stdlib is part "
             f"of the compiler and installs with it")


def collect_source(args):
    """Returns (files, version_hint, triple_hint)."""
    files = {}
    version_hint = triple_hint = None
    if args.tarball:
        tarball = pathlib.Path(args.tarball)
        if not tarball.is_file():
            fail(f"tarball not found: {tarball}")
        match = TARBALL_RE.fullmatch(tarball.name)
        if match:
            version_hint = match.group("version")
            triple_hint = match.group("triple")
        # Extract by hand into a temp tree: entries must stay
        # inside one top folder, and links/devices are refused
        # -- a tarball must not write outside the toolchain.
        tmp = tempfile.mkdtemp(prefix="claw-install-")
        try:
            with tarfile.open(tarball) as archive:
                members = archive.getmembers()
                tops = {pathlib.PurePosixPath(m.name).parts[0]
                        for m in members if m.name.strip("/")}
                if len(tops) != 1:
                    fail(f"tarball must contain exactly one "
                         f"top folder, found {sorted(tops)}")
                top = tops.pop()
                for member in members:
                    parts = pathlib.PurePosixPath(
                        member.name).parts
                    if (member.name.startswith("/")
                            or ".." in parts):
                        fail(f"tarball entry escapes its "
                             f"folder: {member.name}")
                    if member.issym() or member.islnk():
                        fail(f"tarball entry is a link "
                             f"({member.name}); a toolchain "
                             f"is self-contained")
                    if not member.isfile():
                        continue
                    rel = pathlib.PurePosixPath(
                        *parts[1:]).as_posix()
                    if not rel:
                        continue
                    dest = pathlib.Path(tmp) / rel
                    dest.parent.mkdir(parents=True,
                                      exist_ok=True)
                    source = archive.extractfile(member)
                    if source is None:
                        fail(f"cannot read tarball entry "
                             f"{member.name}")
                    with open(dest, "wb") as handle:
                        shutil.copyfileobj(source, handle)
            return collect_dir(pathlib.Path(tmp), files,
                               version_hint, triple_hint,
                               keep_tmp=tmp)
        except BaseException:
            shutil.rmtree(tmp, ignore_errors=True)
            raise
    if args.from_dir:
        return collect_dir(pathlib.Path(args.from_dir), files,
                           None, None)
    binary = pathlib.Path(args.claw_binary)
    if not binary.is_file():
        fail(f"claw binary not found: {binary}")
    files["bin/claw"] = binary
    stdlib = args.stdlib_dir
    if stdlib is None:
        for candidate in (binary.parent / "stdlib",
                          binary.parent.parent / "stdlib"):
            if (candidate / "std").is_dir():
                stdlib = str(candidate)
                break
    if stdlib is None:
        fail("no stdlib found beside the binary or one level "
             "above it; pass --stdlib-dir (the stdlib is "
             "part of the compiler and installs with it)")
    require_stdlib_package(pathlib.Path(stdlib))
    collect_tree(pathlib.Path(stdlib), "stdlib", files)
    if args.lib_dir:
        collect_tree(pathlib.Path(args.lib_dir), "lib", files)
    return files, None, None, None


def collect_dir(root, files, version_hint, triple_hint,
                keep_tmp=None):
    if not root.is_dir():
        fail(f"source folder not found: {root}")
    binary = None
    for candidate in (root / "claw", root / "claw.exe",
                      root / "bin" / "claw",
                      root / "bin" / "claw.exe"):
        if candidate.is_file():
            binary = candidate
            break
    if binary is None:
        fail(f"no claw binary in {root} (expected claw, "
             f"claw.exe, bin/claw or bin/claw.exe beside "
             f"stdlib/)")
    if binary.is_symlink():
        fail(f"source binary is a symlink ({binary}); a "
             f"toolchain is self-contained")
    files["bin/claw"] = binary
    require_stdlib_package(root / "stdlib")
    collect_tree(root / "stdlib", "stdlib", files)
    if (root / "lib").is_dir():
        collect_tree(root / "lib", "lib", files)
    return files, version_hint, triple_hint, keep_tmp


def binary_version(binary):
    try:
        result = subprocess.run(
            [str(binary), "--version"], capture_output=True,
            text=True, timeout=30)
    except OSError as error:
        fail(f"cannot run {binary} --version: {error}")
    match = re.search(r"\b([0-9]+\.[0-9]+\.[0-9]+"
                      r"(?:-[0-9A-Za-z.-]+)?)\b",
                      result.stdout + result.stderr)
    if result.returncode != 0 or match is None:
        fail(f"{binary} --version did not name a version; "
             f"pass --version explicitly")
    return match.group(1)


def read_manifest(toolchain_dir):
    """Manifest dict {relpath: sha256}, or None if the folder
    is not an installer-owned toolchain."""
    manifest = toolchain_dir / MANIFEST
    if not manifest.is_file() or manifest.is_symlink():
        return None
    files = {}
    for line in manifest.read_text().splitlines():
        match = re.fullmatch(r'\s*"([^"]+) ([0-9a-f]{64})",?',
                             line)
        if match:
            files[match.group(1)] = match.group(2)
    return files or None


def write_manifest(toolchain_dir, name, version, triple,
                   hashes):
    lines = [
        "# claw toolchain manifest -- written by "
        "install_claw.py; do not edit.",
        f'toolchain = "{name}"',
        f'version = "{version}"',
        f'triple = "{triple}"',
        "files = [",
    ]
    lines += [f'  "{rel} {hashes[rel]}",'
              for rel in sorted(hashes)]
    lines.append("]")
    (toolchain_dir / MANIFEST).write_text("\n".join(lines)
                                          + "\n")


def shim_text():
    return f"""#!/bin/sh
{SHIM_MARKER}; do not edit.
# Execs the selected toolchain's real compiler: CLAW_TOOLCHAIN,
# else default-toolchain in config.toml, else the only
# installed toolchain. Several with no selection is an error,
# never a guess (compiler and stdlib must not drift).
if [ -n "$CLAW_HOME" ]; then
  home=$CLAW_HOME
else
  home=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
fi
toolchain=$CLAW_TOOLCHAIN
if [ -z "$toolchain" ] && [ -f "$home/config.toml" ]; then
  toolchain=$(sed -n 's/^[[:space:]]*default-toolchain[[:space:]]*=[[:space:]]*"\\([^"]*\\)".*/\\1/p' "$home/config.toml" | head -n 1)
fi
if [ -z "$toolchain" ]; then
  count=0
  for dir in "$home"/toolchains/*/; do
    [ -x "${{dir}}bin/claw" ] || continue
    toolchain=$(basename -- "$dir")
    count=$((count + 1))
  done
  if [ "$count" -ne 1 ]; then
    echo "claw: no default toolchain selected ($count installed in $home/toolchains); run install_claw.py set-default" >&2
    exit 1
  fi
fi
case "$toolchain" in
  */*|*\\\\*|.|..|"")
    echo "claw: invalid toolchain name '$toolchain'" >&2
    exit 1
    ;;
esac
exec "$home/toolchains/$toolchain/bin/claw" "$@"
"""


def is_windows_triple(triple):
    return "windows" in triple


def shim_text_windows():
    # The claw.cmd form of the POSIX shim above: same
    # selection rule (CLAW_TOOLCHAIN, else
    # default-toolchain in config.toml, else the only
    # installed toolchain), same refusal to guess. Written
    # with CRLF by write_shim; batch labels are avoided so
    # the flow is plain sequential cmd.
    return f"""@echo off
rem {SHIM_MARKER}; do not edit.
rem Execs the selected toolchain's real compiler:
rem CLAW_TOOLCHAIN, else default-toolchain in config.toml,
rem else the only installed toolchain. Several with no
rem selection is an error, never a guess (compiler and
rem stdlib must not drift).
setlocal EnableDelayedExpansion
if defined CLAW_HOME (set "home=%CLAW_HOME%") else (set "home=%~dp0..")
set "toolchain="
if defined CLAW_TOOLCHAIN set "toolchain=%CLAW_TOOLCHAIN%"
if not defined toolchain if exist "%home%\\config.toml" for /f "usebackq tokens=2 delims== " %%a in (`findstr /r /c:"^[ ]*default-toolchain[ ]*=" "%home%\\config.toml"`) do set "toolchain=%%~a"
if not defined toolchain (
  set /a count=0
  for /d %%d in ("%home%\\toolchains\\*") do if exist "%%d\\bin\\claw.exe" (
    set /a count+=1
    set "toolchain=%%~nxd"
  )
  if not "!count!"=="1" (
    echo claw: no default toolchain selected ^(!count! installed in %home%\\toolchains^); run install_claw.py set-default 1>&2
    exit /b 1
  )
)
if not "%toolchain%"=="%toolchain:\\=%" (
  echo claw: invalid toolchain name '%toolchain%' 1>&2
  exit /b 1
)
if not "%toolchain%"=="%toolchain:/=%" (
  echo claw: invalid toolchain name '%toolchain%' 1>&2
  exit /b 1
)
if "%toolchain%"=="." (
  echo claw: invalid toolchain name '%toolchain%' 1>&2
  exit /b 1
)
if "%toolchain%"==".." (
  echo claw: invalid toolchain name '%toolchain%' 1>&2
  exit /b 1
)
"%home%\\toolchains\\%toolchain%\\bin\\claw.exe" %*
exit /b %errorlevel%
"""


def shim_path(home, windows):
    return home / "bin" / ("claw.cmd" if windows else "claw")


def check_shim(home, windows=None):
    # windows=None checks whichever shim form is present
    # (uninstall/set-default do not name a triple).
    forms = (windows,) if windows is not None else (False, True)
    for form in forms:
        shim = shim_path(home, form)
        if shim.exists() or shim.is_symlink():
            if shim.is_symlink() or not shim.is_file():
                fail(f"{shim} exists and is not the installer "
                     f"shim; refusing to overwrite it (move it "
                     f"aside, or pick another CLAW_HOME)")
            if SHIM_MARKER not in shim.read_text(
                    errors="replace"):
                fail(f"{shim} exists and is not the installer "
                     f"shim; refusing to overwrite it (move it "
                     f"aside, or pick another CLAW_HOME)")


def write_shim(home, windows=None):
    if windows is None:
        # Keep the form already installed; a fresh home
        # follows the host OS.
        if shim_path(home, True).is_file():
            windows = True
        elif shim_path(home, False).is_file():
            windows = False
        else:
            windows = sys.platform == "win32"
    check_shim(home, windows)
    shim = shim_path(home, windows)
    shim.parent.mkdir(parents=True, exist_ok=True)
    if windows:
        shim.write_bytes(
            shim_text_windows().replace("\n", "\r\n")
            .encode())
    else:
        shim.write_text(shim_text())
        shim.chmod(0o755)


def read_default(home):
    config = home / "config.toml"
    if not config.is_file():
        return None
    for line in config.read_text().splitlines():
        match = re.match(
            r'\s*default-toolchain\s*=\s*"([^"]*)"', line)
        if match:
            return match.group(1)
    return None


def write_default(home, name):
    """Set (name) or clear (None) default-toolchain, keeping
    every other config line verbatim. A config left with no
    content is removed rather than kept as decoration."""
    config = home / "config.toml"
    kept = []
    if config.is_file():
        for line in config.read_text().splitlines():
            if re.match(r"\s*default-toolchain\s*=", line):
                continue
            kept.append(line)
    while kept and not kept[-1].strip():
        kept.pop()
    if name is not None:
        kept.append(f'default-toolchain = "{name}"')
    if not any(line.strip() for line in kept):
        if config.exists():
            config.unlink()
        return
    home.mkdir(parents=True, exist_ok=True)
    config.write_text("\n".join(kept) + "\n")


def installed_toolchains(home):
    root = home / "toolchains"
    if not root.is_dir():
        return []
    return sorted(
        entry.name for entry in root.iterdir()
        if entry.is_dir() and not entry.is_symlink()
        and read_manifest(entry) is not None)


def version_key(name):
    match = re.match(r"([0-9]+)\.([0-9]+)\.([0-9]+)"
                     r"(?:-([0-9A-Za-z.-]+))?", name)
    if not match:
        return (0, 0, 0, 0, name)
    prerelease = match.group(4)
    # A release outranks its pre-releases.
    return (int(match.group(1)), int(match.group(2)),
            int(match.group(3)), 0 if prerelease else 1,
            prerelease or "")


def command_install(args):
    home = claw_home(args.claw_home)
    files, version_hint, triple_hint, tmp = collect_source(args)
    try:
        version = args.version or version_hint or \
            binary_version(files["bin/claw"])
        triple = args.triple or triple_hint or host_triple()
        windows = is_windows_triple(triple)
        if windows and "bin/claw" in files:
            files["bin/claw.exe"] = files.pop("bin/claw")
        if not VERSION_RE.fullmatch(version):
            fail(f"version must look like 0.4.0 or "
                 f"0.3.0-alpha.3, got {version!r}")
        if not TRIPLE_RE.fullmatch(triple):
            fail(f"triple must look like "
                 f"x86_64-unknown-linux-gnu, got {triple!r}")
        name = f"{version}-{triple}"
        target = home / "toolchains" / name
        hashes = {rel: sha256_file(path)
                  for rel, path in files.items()}
        check_shim(home, windows)
        if target.exists() or target.is_symlink():
            existing = read_manifest(target) \
                if target.is_dir() and not target.is_symlink() \
                else None
            if existing is None:
                fail(f"{target} already exists but is not an "
                     f"installer-owned toolchain (no "
                     f"{MANIFEST}); refusing to overwrite it")
            if existing != hashes:
                differing = sorted(
                    rel for rel in set(existing) | set(hashes)
                    if existing.get(rel) != hashes.get(rel))
                fail(f"toolchain {name} is already installed "
                     f"with different content "
                     f"({differing[0]}"
                     + (f" and {len(differing) - 1} more"
                        if len(differing) > 1 else "")
                     + f"); refusing to overwrite it. "
                       f"Uninstall it first, or install this "
                       f"build under its real version")
            # Identical reinstall: verify the files on disk
            # still match the manifest, then no-op.
            for rel, digest in sorted(existing.items()):
                path = target / rel
                if not path.is_file() or path.is_symlink() \
                        or sha256_file(path) != digest:
                    fail(f"installed toolchain {name} is "
                         f"damaged ({rel} does not match its "
                         f"manifest); uninstall it and "
                         f"install again")
            print(f"claw {name} already installed in {home} "
                  f"(identical content, nothing changed)")
        else:
            # Stage beside the target and rename into place:
            # a failed install leaves no half toolchain.
            toolchains = home / "toolchains"
            toolchains.mkdir(parents=True, exist_ok=True)
            stage = toolchains / f".install-{name}-{os.getpid()}"
            if stage.exists():
                shutil.rmtree(stage)
            try:
                for rel, path in sorted(files.items()):
                    dest = stage / rel
                    dest.parent.mkdir(parents=True,
                                      exist_ok=True)
                    shutil.copyfile(path, dest)
                    dest.chmod(0o755 if rel in
                               ("bin/claw", "bin/claw.exe")
                               else 0o644)
                write_manifest(stage, name, version, triple,
                               hashes)
                stage.rename(target)
            except BaseException:
                shutil.rmtree(stage, ignore_errors=True)
                raise
            print(f"installed claw {name} into {target}")
        write_shim(home, windows)
        if not args.no_default:
            write_default(home, name)
            print(f"default toolchain: {name}")
        elif read_default(home) is None:
            print("no default toolchain set "
                  "(--no-default); the shim uses the only "
                  "installed toolchain, or CLAW_TOOLCHAIN")
        if windows:
            print(f'add to PATH: set "PATH={home}\\bin;%PATH%"')
        else:
            print(f"add to PATH: export "
                  f'PATH="{home}/bin:$PATH"')
        return 0
    finally:
        if tmp:
            shutil.rmtree(tmp, ignore_errors=True)


def resolve_toolchain_arg(args, home):
    if args.toolchain:
        name = args.toolchain
    elif args.version:
        name = f"{args.version}-{args.triple or host_triple()}"
    else:
        installed = installed_toolchains(home)
        if len(installed) != 1:
            fail(f"pass --toolchain NAME (installed: "
                 f"{', '.join(installed) or 'none'})")
        name = installed[0]
    if "/" in name or "\\" in name or name in (".", ".."):
        fail(f"invalid toolchain name {name!r}")
    return name


def command_uninstall(args):
    home = claw_home(args.claw_home)
    name = resolve_toolchain_arg(args, home)
    target = home / "toolchains" / name
    if not target.is_dir() or target.is_symlink() \
            or read_manifest(target) is None:
        fail(f"{target} is not an installer-owned toolchain "
             f"(no {MANIFEST}); refusing to delete it")
    shutil.rmtree(target)
    print(f"removed toolchain {name}")
    remaining = installed_toolchains(home)
    if read_default(home) == name:
        if remaining:
            chosen = max(remaining, key=version_key)
            write_default(home, chosen)
            print(f"default toolchain: {chosen} "
                  f"(was {name})")
        else:
            write_default(home, None)
            print("default toolchain cleared "
                  "(none installed)")
    if not remaining:
        for windows in (False, True):
            shim = shim_path(home, windows)
            if shim.is_file() and not shim.is_symlink() and \
                    SHIM_MARKER in shim.read_text(
                        errors="replace"):
                shim.unlink()
                print(f"removed shim {shim}; remove "
                      f"{home}/bin from PATH")
    # Prune only folders the installer made and that are now
    # empty; foreign files keep their folders.
    for folder in (home / "bin", home / "toolchains", home):
        try:
            folder.rmdir()
        except OSError:
            pass
    return 0


def command_set_default(args):
    home = claw_home(args.claw_home)
    name = resolve_toolchain_arg(args, home)
    target = home / "toolchains" / name
    if read_manifest(target) is None:
        fail(f"toolchain {name} is not installed in {home} "
             f"(installed: "
             f"{', '.join(installed_toolchains(home)) or 'none'})")
    write_shim(home)
    write_default(home, name)
    print(f"default toolchain: {name}")
    return 0


def command_list(args):
    home = claw_home(args.claw_home)
    default = read_default(home)
    installed = installed_toolchains(home)
    if not installed:
        print(f"no toolchains installed in {home}")
        return 0
    for name in installed:
        mark = " (default)" if name == default else ""
        print(f"{name}{mark}")
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    install = sub.add_parser("install")
    source = install.add_mutually_exclusive_group(required=True)
    source.add_argument("--claw-binary")
    source.add_argument("--from-dir")
    source.add_argument("--tarball")
    install.add_argument("--stdlib-dir")
    install.add_argument("--lib-dir")
    install.add_argument("--version")
    install.add_argument("--triple")
    install.add_argument("--no-default", action="store_true")
    install.set_defaults(func=command_install)
    for command, func in (("uninstall", command_uninstall),
                          ("set-default", command_set_default)):
        sub_parser = sub.add_parser(command)
        sub_parser.add_argument("--toolchain")
        sub_parser.add_argument("--version")
        sub_parser.add_argument("--triple")
        sub_parser.set_defaults(func=func)
    listing = sub.add_parser("list")
    listing.set_defaults(func=command_list)
    for sub_parser in sub.choices.values():
        sub_parser.add_argument("--claw-home")
    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
