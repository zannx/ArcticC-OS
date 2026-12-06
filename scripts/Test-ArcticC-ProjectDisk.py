"""Verify project files on an isolated internal SATA disk before and after a restart."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import runpy
from secrets import token_hex
import shutil
from struct import unpack_from
import subprocess
import time
from uuid import UUID
from zlib import crc32


HERE = Path(__file__).resolve().parent
QEMU = runpy.run_path(str(HERE / "Test-ArcticC-UefiInstall.py"))
MEDIA = runpy.run_path(str(HERE / "Build-ArcticC-UefiVirtualMedia.py"))
SECTOR = MEDIA["SECTOR"]
DISK_BYTES = MEDIA["PROJECT_DISK_SECTORS"] * SECTOR
PROJECT_START = MEDIA["PROJECT_START"] * SECTOR
PROJECT_END = PROJECT_START + MEDIA["PROJECT_SECTORS"] * SECTOR
RAM = 128 * 1024 * 1024
PROJECT_MARKER = PROJECT_START + MEDIA["PROJECT_MARKER_LBA"] * SECTOR


class ProjectGuest(QEMU["Guest"]):
    def terminal(self, command, timeout=15):
        if not re.fullmatch(r"[a-z0-9 .\/]+", command):
            raise ValueError(f"Unsupported terminal input for the project test: {command!r}.")
        keys = {" ": "spc", "\n": "ret", ".": "dot", "y": "z", "z": "y", "/": "7"}
        offset = len(self.read_serial())
        for character in command + "\n":
            key = keys.get(character, character)
            if character == "/":
                self.key("shift", True)
            self.input([self.key_event(key, True), self.key_event(key, False)])
            if character == "/":
                self.key("shift", False)
        trace = self.wait_serial(b"GUI terminal command complete\n", offset, timeout=timeout)
        lines = re.sub(rb"\x1e[MPRKQU]", b"", trace).decode("utf-8", errors="replace").splitlines()
        if f"GUI terminal command: {command}" not in lines:
            raise RuntimeError(f"Unexpected terminal command trace: {lines!r}.")
        return [line for line in lines if not line.startswith("GUI terminal command")]

    @staticmethod
    def key_event(code, down):
        return {"type": "key", "data": {"key": {"type": "qcode", "data": code}, "down": down}}

    def key(self, code, down):
        self.input([self.key_event(code, down)])


def open_terminal(guest, trace):
    display = QEMU["GUI_RESOLUTION"].search(trace)
    if not display:
        raise RuntimeError("The guest did not report the desktop resolution.")
    width, height = (int(value) for value in display.groups())
    guest.click_from_center(width, height, 218, height - 22)


def verify_project_layout(path):
    if path.stat().st_size != DISK_BYTES:
        raise ValueError("The project disk must be the 256 MiB raw fixture.")
    with path.open("rb") as stream:
        stream.seek(SECTOR)
        header = stream.read(SECTOR)
        rows = stream.read(MEDIA["GPT_ENTRY_SECTORS"] * SECTOR)
        entry = rows[128:256]
        stream.seek(PROJECT_START)
        boot = stream.read(SECTOR)
        reserved = unpack_from("<H", boot, 14)[0]
        fat_bytes = unpack_from("<I", boot, 36)[0] * SECTOR
        if boot[16] != 2 or not 0 < 2 * fat_bytes < PROJECT_END - PROJECT_START - reserved * SECTOR:
            raise ValueError("The project disk does not have two bounded FAT32 copies.")
        stream.seek(PROJECT_START + reserved * SECTOR)
        if stream.read(fat_bytes) != stream.read(fat_bytes):
            raise ValueError("The two project FAT32 copies differ.")
        stream.seek(PROJECT_MARKER)
        marker = stream.read(SECTOR)

    project_id = UUID(bytes_le=entry[16:32])
    disk_id = UUID(bytes_le=header[56:72])
    name = entry[56:128].decode("utf-16le").rstrip("\0")
    first, last = unpack_from("<QQ", entry, 32)
    if (header[:8] != b"EFI PART" or unpack_from("<I", header, 88)[0] != crc32(rows) or
            entry[:16] != MEDIA["BASIC_DATA_PARTITION"].bytes_le or
            not project_id.int or not disk_id.int or name != MEDIA["PROJECT_NAME"] or
            (first * SECTOR, (last + 1) * SECTOR) != (PROJECT_START, PROJECT_END) or
            boot[71:82] != MEDIA["PROJECT_LABEL"] or
            marker != MEDIA["project_marker"](disk_id, project_id, MEDIA["PROJECT_SERIAL"])):
        raise ValueError("The project disk does not have the expected GPT partition and serial-bound FAT32 marker.")


def hash_range(path, start, end):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        stream.seek(start)
        while start < end:
            size = min(end - start, 1024 * 1024)
            block = stream.read(size)
            if len(block) != size:
                raise RuntimeError("Unexpected end of the project disk while verifying its regions.")
            digest.update(block)
            start += size
    return digest.hexdigest()


def disk_hashes(path):
    return [hash_range(path, start, end) for start, end in
            ((0, PROJECT_START), (PROJECT_START, PROJECT_END), (PROJECT_END, DISK_BYTES))]


def arguments(options, case, disk):
    vars_file = case / "ovmf-test-vars.fd"
    shutil.copyfile(options.ovmf_vars, vars_file)
    args = [str(options.qemu), "-machine", "q35,accel=tcg,smm=off,pflash0=ovmf-code,pflash1=ovmf-vars",
            "-global", "ICH9-LPC.disable_s3=1", "-cpu", "qemu64,phys-bits=36,pdpe1gb=on,vmx=off,svm=off,rdrand=on",
            "-m", "128M", "-smp", "1", "-no-user-config", "-nodefaults", "-nic", "none", "-display", "none",
            "-monitor", "none", "-qmp", "stdio", "-serial", f"file:{(case / 'serial.log').as_posix()}",
            "-device", "VGA,xres=1024,yres=768,edid=on,vgamem_mb=8",
            "-blockdev", QEMU["file_node"](options.ovmf_code, "ovmf-code", True),
            "-blockdev", QEMU["file_node"](vars_file, "ovmf-vars", False),
            "-blockdev", QEMU["file_node"](disk, "target-media", False),
            "-device", "ide-hd,id=installed-sata,bus=ide.0,drive=target-media,bootindex=1,write-cache=off,"
                       f"model=QEMU HARDDISK,serial={MEDIA['PROJECT_SERIAL']}"]
    if (options.qemu.parent / "share").is_dir():
        args.extend(["-L", str(options.qemu.parent / "share")])
    return args


def assert_attachment(guest, disk):
    blocks = guest.execute("query-block")
    QEMU["assert_blocks"](blocks, {"target-media": False})
    target = next(block for block in blocks if block.get("inserted", {}).get("node-name") == "target-media")
    inserted = target["inserted"]
    image = inserted["image"]
    if (target["qdev"] != "installed-sata" or inserted["drv"] != "raw" or
            Path(image["filename"]).resolve() != disk or image["virtual-size"] != DISK_BYTES or
            inserted.get("backing_file_depth", 0)):
        raise RuntimeError("QEMU did not attach the expected internal project fixture.")
    return blocks


def require_project_text(guest, path, text):
    lines = guest.terminal(f"project read {path}")
    if not any(line.strip() == text or line.strip().endswith(f": {text}") for line in lines):
        raise RuntimeError(f"Wrong project file content for {path!r}: {lines!r}.")


def require_project_write(guest, command):
    lines = guest.terminal(command)
    if "Project file operation complete." not in lines:
        raise RuntimeError(f"Project command failed: {command!r}: {lines!r}.")


def run(options):
    verify_project_layout(options.disk)
    case = options.output.resolve()
    case.mkdir(exist_ok=False)
    disk = case / "arcticc-project.raw"
    shutil.copyfile(options.disk, disk)
    # Flush the newly copied image before timing any guest SATA writes.
    with disk.open("r+b") as stream:
        os.fsync(stream.fileno())
    before = disk_hashes(disk)
    args = arguments(options, case, disk)
    QEMU["json_log"](case / "qemu-arguments.json", args)
    token = token_hex(4)
    files = {"src/main.txt": f"source{token}", ".git/config": f"gitmetadata{token}"}
    with (case / "qemu-stderr.log").open("w", encoding="utf-8") as stderr:
        process = subprocess.Popen(args, cwd=case, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=stderr, text=True, encoding="utf-8",
                                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        guest = ProjectGuest(process, case / "serial.log")
        try:
            if "QMP" not in guest.receive(time.monotonic() + 10):
                raise RuntimeError("Expected the QMP greeting.")
            guest.execute("qmp_capabilities")
            QEMU["json_log"](case / "attached-blocks.json", assert_attachment(guest, disk))
            memory = guest.execute("query-memory-size-summary")
            if memory["base-memory"] != RAM or memory.get("plugged-memory", 0):
                raise RuntimeError("QEMU has unexpected RAM configuration.")
            trace = guest.wait_serial(b"GUI ready\n", 0, timeout=options.timeout)
            open_terminal(guest, trace)
            for directory in ("src", ".git"):
                require_project_write(guest, f"project mkdir {directory}")
            for path, data in files.items():
                require_project_write(guest, f"project write {path} {data}")
                require_project_text(guest, path, data)

            offset = len(guest.read_serial())
            guest.execute("system_reset")
            trace = guest.wait_serial(b"GUI ready\n", offset, timeout=options.timeout)
            QEMU["json_log"](case / "attached-blocks-after-reset.json", assert_attachment(guest, disk))
            open_terminal(guest, trace)
            for path, data in files.items():
                require_project_text(guest, path, data)
            require_project_write(guest, f"project write src/main.txt revised{token}")
            require_project_text(guest, "src/main.txt", f"revised{token}")
        except Exception:
            if process.poll() is None:
                try:
                    guest.execute("screendump", {"filename": (case / "last-screen.ppm").as_posix()})
                except (RuntimeError, OSError):
                    pass
            raise
        finally:
            QEMU["json_log"](case / "qmp-events.json", guest.events.copy())
            if process.poll() is None:
                try:
                    guest.execute("quit")
                except (RuntimeError, OSError):
                    pass
                try:
                    process.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)

    verify_project_layout(disk)
    after = disk_hashes(disk)
    if before[0] != after[0] or before[2] != after[2] or before[1] == after[1]:
        raise RuntimeError("Project writes did not stay confined to the dedicated partition.")
    if not any(event["event"] == "RESET" for event in guest.events):
        raise RuntimeError("QEMU did not record the restart.")
    proof = (f"PASS project storage in one isolated QEMU process (PID {process.pid}, 128 MiB).\n"
             "ArcticC wrote and read src/main.txt and .git/config on the virtual SATA disk.\n"
             "Both files survived a restart. ArcticC then rewrote and read the source file.\n"
             "SHA-256 of every byte outside the 128 MiB FAT32 project partition was unchanged.\n"
             f"Project partition SHA-256 after writes {after[1]}.\n")
    (case / "proof.txt").write_text(proof, encoding="utf-8")
    print(proof, end="")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("qemu", "disk", "ovmf-code", "ovmf-vars"):
        parser.add_argument(f"--{option}", type=QEMU["regular_file"], required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=65)
    options = parser.parse_args()
    if options.timeout < 1:
        parser.error("The boot timeout must be at least one second.")
    run(options)


if __name__ == "__main__":
    main()
