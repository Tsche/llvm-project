#!/usr/bin/env python3
"""Make image-provisioned TypeScript packages locally resolvable, offline."""

import argparse
import json
from pathlib import Path
import shutil


def prepare(source: Path, destination: Path) -> None:
    lock = json.loads((source / "package-lock.json").read_text())
    expected = json.loads(Path(__file__).with_name("package-lock.json").read_text())
    if lock != expected:
        raise RuntimeError("Image tooling is stale; update the devcontainer image, not Clang.")
    packages = [
        (Path(name).relative_to("node_modules"), entry)
        for name, entry in lock["packages"].items()
        if name
    ]
    # Check everything before copying. Preserve an existing workspace install;
    # mixing two versions of a package can produce misleading type errors.
    for name, entry in packages:
        installed = destination / name
        locations = [source / "node_modules" / name]
        if installed.exists() or installed.is_symlink():
            locations.append(installed)
        for package in locations:
            manifest = json.loads((package / "package.json").read_text())
            if manifest["version"] != entry["version"]:
                raise RuntimeError(f"Version mismatch at {package}; expected {entry['version']}")
    binaries = destination / ".bin"
    for command in ("tsc", "tsserver"):
        link = binaries / command
        if link.exists() or link.is_symlink():
            if link.resolve() != (destination / "typescript" / "bin" / command).resolve():
                raise RuntimeError(f"Preserving conflicting executable at {link}")
    for name, _ in packages:
        target = destination / name
        if not target.exists():
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copytree(source / "node_modules" / name, target, symlinks=True)
    binaries.mkdir(parents=True, exist_ok=True)
    for command in ("tsc", "tsserver"):
        link = binaries / command
        if not link.exists() and not link.is_symlink():
            link.symlink_to(f"../typescript/bin/{command}")
    print(f"TypeScript tooling ready in {destination}; no packages downloaded.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=Path("/opt/constexpr-typescript"))
    parser.add_argument(
        "--destination", type=Path,
        default=Path(__file__).resolve().parents[2] / "vscode" / "node_modules",
    )
    args = parser.parse_args()
    prepare(args.source.resolve(), args.destination.resolve())
