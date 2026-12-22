"""Archive the exact OS and pinned toolchain source for binary distribution."""

import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo


ROOT = Path(__file__).resolve().parents[1]
TOOLCHAIN = "toolchain/ArcticC"
PREFIX = "ArcticC-OS/"


def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args], text=True).strip()


def archive(repo, revision, prefix, output):
    subprocess.run(
        ["git", "-C", str(repo), "archive", "--format=zip",
         f"--prefix={prefix}", f"--output={output}", revision],
        check=True,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="Destination ZIP archive")
    args = parser.parse_args()

    os_revision = git(ROOT, "rev-parse", "HEAD")
    pin = git(ROOT, "ls-tree", os_revision, TOOLCHAIN).split()
    if len(pin) != 4 or pin[:2] != ["160000", "commit"] or pin[3] != TOOLCHAIN:
        raise RuntimeError("The OS revision does not specify a pinned ArcticC toolchain.")
    toolchain_revision = pin[2]
    toolchain = ROOT / TOOLCHAIN
    if git(toolchain, "rev-parse", "HEAD") != toolchain_revision:
        raise RuntimeError("Check out the pinned ArcticC toolchain before creating the source archive.")
    if git(ROOT, "status", "--porcelain") or git(toolchain, "status", "--porcelain"):
        raise RuntimeError("Create the source archive from clean committed source trees.")

    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        source = Path(temp) / "source.zip"
        compiler_source = Path(temp) / "toolchain.zip"
        archive(ROOT, os_revision, PREFIX, source)
        archive(toolchain, toolchain_revision, f"{PREFIX}{TOOLCHAIN}/", compiler_source)

        with ZipFile(source, "a", compression=ZIP_DEFLATED) as combined:
            names = set(combined.namelist())
            with ZipFile(compiler_source) as compiler:
                for entry in compiler.infolist():
                    if entry.filename in names:
                        if entry.is_dir():
                            continue
                        raise RuntimeError(f"Duplicate source archive entry: {entry.filename}")
                    with compiler.open(entry) as content, combined.open(entry, "w") as target:
                        shutil.copyfileobj(content, target)
                    names.add(entry.filename)
            metadata = ZipInfo(f"{PREFIX}SOURCE-REVISIONS.txt")
            combined.writestr(metadata, (
                f"ArcticC OS: {os_revision}\n"
                f"ArcticC toolchain: {toolchain_revision}\n"
                "To reproduce a Git-based build, check out the OS revision and its pinned submodule.\n"
            ))
        source.replace(output)


if __name__ == "__main__":
    main()
