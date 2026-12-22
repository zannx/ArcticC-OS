"""Install ArcticC from virtual USB and boot from virtual SATA in one isolated QEMU."""

import argparse
import hashlib
import json
from pathlib import Path
import queue
import re
import shutil
from struct import pack_into, unpack_from
import subprocess
import threading
import time
from zlib import crc32
from uuid import RFC_4122, UUID


MIB = 1024 * 1024
DISK_BYTES = 64 * 1024 * 1024
SECTOR_BYTES = 512
QCOW_CLUSTER_BYTES = 65536
GPT_BACKUP_BYTES = 33 * SECTOR_BYTES
TARGET_MARKER = b"ARCTICC UEFI VIRTUAL INSTALL TARGET V1\n"
PAYLOAD_MAGIC = b"ARCTICC UEFI VIRTUAL INSTALL V1".ljust(32, b"\0")
INSTALL_RESULT = re.compile(rb"^ARCTICC UEFI INSTALL (?:PASS|FAIL: [^\n]*)(?=\n)", re.MULTILINE)
GUI_RESOLUTION = re.compile(rb"^GUI display: (\d+)x(\d+)$", re.MULTILINE)
INSTALL_MODEL = "ST1000LM024 HN-M101MBB"


class Guest:
    def __init__(self, process, serial_file):
        self.process = process
        self.serial_file = serial_file
        self.messages = queue.Queue()
        self.events = []
        self.request_id = 0
        threading.Thread(target=self.read_monitor, daemon=True).start()

    def read_monitor(self):
        try:
            for line in self.process.stdout:
                message = json.loads(line)
                if "event" in message:
                    self.events.append(message)
                self.messages.put(message)
        finally:
            self.messages.put(None)

    def receive(self, deadline):
        try:
            message = self.messages.get(timeout=max(0, deadline - time.monotonic()))
        except queue.Empty as error:
            raise RuntimeError("QMP did not respond.") from error
        if message is None:
            try:
                exit_code = self.process.wait(timeout=1)
                status = f"exit code {exit_code} (0x{exit_code & 0xFFFFFFFF:08x})"
            except subprocess.TimeoutExpired:
                status = "process still running"
            try:
                stderr = self.serial_file.with_name("qemu-stderr.log").read_text(encoding="utf-8", errors="replace")
            except OSError:
                stderr = ""
            raise RuntimeError(f"QEMU closed its QMP channel ({status}). {stderr.strip()[-2048:]}".rstrip())
        return message

    def execute(self, command, arguments=None):
        self.request_id += 1
        request = {"execute": command, "id": self.request_id}
        if arguments is not None:
            request["arguments"] = arguments
        self.process.stdin.write(json.dumps(request) + "\n")
        self.process.stdin.flush()
        deadline = time.monotonic() + 10
        while True:
            message = self.receive(deadline)
            if message.get("id") == self.request_id:
                if "error" in message:
                    raise RuntimeError(f"QMP {command}: {message['error']}")
                return message["return"]

    def read_serial(self):
        try:
            return self.serial_file.read_bytes()
        except FileNotFoundError:
            return b""

    def wait_serial(self, marker, offset, timeout):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            serial = self.read_serial()[offset:].replace(b"\r", b"")
            found = marker.search(serial) if isinstance(marker, re.Pattern) else marker in serial
            if found:
                return serial
            if self.process.poll() is not None:
                raise RuntimeError(f"QEMU exited while waiting for {marker!r}.")
            time.sleep(0.05)
        raise RuntimeError(f"Guest did not report {marker!r}; see {self.serial_file}.")

    def input(self, events):
        self.execute("input-send-event", {"events": events})
        time.sleep(0.06)

    def click_from_center(self, width, height, x, y):
        dx, dy = x - width // 2, y - height // 2
        while dx or dy:
            step_x, step_y = max(-80, min(dx, 80)), max(-80, min(dy, 80))
            events = [{"type": "rel", "data": {"axis": axis, "value": distance}}
                      for axis, distance in (("x", step_x), ("y", step_y)) if distance]
            self.input(events)
            dx, dy = dx - step_x, dy - step_y
        for down in (True, False):
            self.input([{"type": "btn", "data": {"button": "left", "down": down}}])

    def enter_command(self, command):
        keys = {" ": "spc", "\n": "ret", "y": "z", "z": "y", "/": "7"}
        def event(code, down):
            return {"type": "key", "data": {"key": {"type": "qcode", "data": code}, "down": down}}
        for character in command + "\n":
            code = keys.get(character, character)
            stroke = [event(code, True), event(code, False)]
            if character == "/":
                stroke = [event("shift", True), *stroke, event("shift", False)]
            self.input(stroke)

    def terminal(self, command, timeout=15):
        offset = len(self.read_serial())
        self.enter_command(command)
        trace = self.wait_serial(b"GUI terminal command complete\n", offset, timeout=timeout)
        trace = re.sub(rb"\x1e[MPRKQU]", b"", trace).decode("utf-8", errors="replace").splitlines()
        if f"GUI terminal command: {command}" not in trace:
            raise RuntimeError(f"Unexpected terminal command trace: {trace!r}")
        return trace

    def firmware_keys(self, *codes):
        for code in codes:
            self.execute("send-key", {"keys": [{"type": "qcode", "data": code}], "hold-time": 60})
            time.sleep(0.09)


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def json_log(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def file_node(path, name, read_only, driver="raw"):
    node = {"driver": driver, "node-name": name, "read-only": read_only,
            "file": {"driver": "file", "filename": path.as_posix()}}
    if driver == "qcow2":
        node["backing"] = None
    return json.dumps(node)


def qemu_arguments(options, case, target, serial):
    machine = "q35,accel=tcg,smm=off"
    firmware = ["-bios", str(options.ovmf_code)]
    if options.ovmf_vars:
        vars_file = case / "ovmf-test-vars.fd"
        shutil.copyfile(options.ovmf_vars, vars_file)
        machine += ",pflash0=ovmf-code,pflash1=ovmf-vars"
        firmware = ["-blockdev", file_node(options.ovmf_code, "ovmf-code", True),
                    "-blockdev", file_node(vars_file, "ovmf-vars", False)]

    cpu = "qemu64,phys-bits=36,pdpe1gb=on,vmx=off,svm=off"
    model = INSTALL_MODEL if options.interactive else "QEMU HARDDISK"
    if options.interactive:
        cpu += ",rdrand=on"
    args = [str(options.qemu), "-machine", machine, "-global", "ICH9-LPC.disable_s3=1",
            "-cpu", cpu, "-m", f"{options.ram_mib}M", "-smp", "1",
            "-no-user-config", "-nodefaults", "-nic", "none", "-display", "none", "-monitor", "none",
            "-qmp", "stdio", "-serial", f"file:{serial.as_posix()}",
            "-device", "VGA,xres=1024,yres=768,edid=on,vgamem_mb=8",
            *firmware,
            "-device", f"{options.usb_controller},id=usb-controller",
            "-blockdev", file_node(options.usb, "usb-media", True),
            "-device", "usb-storage,id=installer-usb,bus=usb-controller.0,drive=usb-media,removable=on,bootindex=1",
            "-blockdev", file_node(target, "target-media", False, "qcow2" if options.expected_payload else "raw"),
            "-device", "ide-hd,id=installed-sata,bus=ide.0,drive=target-media,bootindex=2,"
                       f"write-cache=off,model={model},serial=ARCTICC-UEFI-TEST"]
    if (options.qemu.parent / "share").is_dir():
        args.extend(["-L", str(options.qemu.parent / "share")])
    if options.firmware_debug:
        args.extend(["-debugcon", f"file:{(case / 'firmware-debug.log').as_posix()}",
                     "-global", "isa-debugcon.iobase=0x402"])
    return args


def assert_blocks(blocks, disks):
    firmware = {"ovmf-code": True, "ovmf-vars": False}
    connected = {block["inserted"]["node-name"]: block["inserted"]["ro"]
                 for block in blocks if "inserted" in block}
    expected = {**disks, **{name: ro for name, ro in firmware.items() if name in connected}}
    if connected != expected:
        raise RuntimeError(f"Unexpected QEMU block devices {connected!r}.")


def detach_usb(guest):
    guest.execute("device_del", {"id": "installer-usb"})
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        blocks = guest.execute("query-block")
        if not any(block.get("inserted", {}).get("node-name") == "usb-media" for block in blocks):
            guest.execute("blockdev-del", {"node-name": "usb-media"})
            return guest.execute("query-block")
        time.sleep(0.05)
    raise RuntimeError("The simulated USB device is still attached.")


def relocated_payload(path, target_bytes):
    from arcticc_uefi_gpt import relocate_gpt

    if not GPT_BACKUP_BYTES + SECTOR_BYTES < path.stat().st_size <= DISK_BYTES:
        raise ValueError("Invalid install payload length.")
    payload = path.read_bytes()
    contents, footer = payload[:-SECTOR_BYTES], payload[-SECTOR_BYTES:]
    magic, size, checksum = unpack_from("<32sQI", footer)
    if (magic != PAYLOAD_MAGIC or size != len(contents) or crc32(contents) != checksum or
            any(footer[44:]) or len(contents) % SECTOR_BYTES):
        raise ValueError("Invalid install payload CRC or footer.")
    return relocate_gpt(contents[:-GPT_BACKUP_BYTES], contents[-GPT_BACKUP_BYTES:], target_bytes)


def run_image_tool(options, *arguments):
    result = subprocess.run([str(options.qemu_img), *map(str, arguments)], capture_output=True,
                            text=True, encoding="utf-8", timeout=25,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if result.returncode:
        raise RuntimeError(f"qemu-img {arguments[0]} failed: {result.stderr.strip()}")
    return result.stdout


def image_info(options, target, shared=False):
    info = json.loads(run_image_tool(options, "info", "-f", "qcow2", "--output=json",
                                     *(["-U"] if shared else []), target))
    if (info["virtual-size"] != options.target_bytes or info["cluster-size"] != QCOW_CLUSTER_BYTES or
            info.get("backing-filename") or target.stat().st_size > 128 * MIB):
        raise RuntimeError(f"Unexpected scratch image: {info!r}")
    return info


def image_ranges(options, target, shared=False):
    ranges = json.loads(run_image_tool(options, "map", "-f", "qcow2", "--output=json",
                                       *(["-U"] if shared else []), target))
    cursor = 0
    for extent in ranges:
        if extent["start"] != cursor or extent["length"] <= 0 or extent["depth"] != 0:
            raise RuntimeError(f"Unexpected extent in scratch image: {extent!r}")
        cursor += extent["length"]
    if cursor != options.target_bytes:
        raise RuntimeError("The qcow2 map does not cover the expected disk capacity.")
    return ranges


def assert_qcow2_target(blocks, target, target_bytes):
    block = next(block for block in blocks if block.get("inserted", {}).get("node-name") == "target-media")
    entry = block["inserted"]
    image = entry["image"]
    if (block["qdev"] != "installed-sata" or entry["drv"] != "qcow2" or Path(image["filename"]).resolve() != target or
            image["virtual-size"] != target_bytes or entry.get("backing_file_depth", 0)):
        raise RuntimeError(f"QEMU did not open the expected scratch disk: {entry!r}")


def read_image_slice(options, target, destination, offset, size, shared=False):
    filename = target.as_posix().replace(",", ",,")
    view = f"driver=raw,offset={offset},size={size},file.driver=qcow2,file.file.driver=file,file.file.filename={filename}"
    run_image_tool(options, "dd", "--image-opts", *(["-U"] if shared else []),
                   f"count={size // SECTOR_BYTES}", f"if={view}", f"of={destination}")
    if destination.stat().st_size != size:
        raise RuntimeError("qemu-img returned an incomplete scratch-disk slice.")
    return destination.read_bytes()


def reject_unmarked_target(guest, options, case, target):
    trace = guest.wait_serial(INSTALL_RESULT, 0, timeout=options.boot_timeout)
    result = INSTALL_RESULT.search(trace)[0]
    if result != b"ARCTICC UEFI INSTALL FAIL: matching scratch disk unavailable.":
        raise RuntimeError(f"Installer did not reject the unmarked disk: {result!r}.")
    guest.execute("stop")
    ranges = image_ranges(options, target, shared=True)
    json_log(case / "unmarked-image-ranges.json", ranges)
    if any(entry["data"] or not entry["zero"] for entry in ranges):
        raise RuntimeError("The installer changed the unmarked target.")
    (case / "unmarked-installer-result.txt").write_bytes(result + b"\n")
    print("Installer rejected the unmarked SATA disk, and the full logical disk remained zero.", flush=True)

    marker = case / "target-marker.raw"
    marker.write_bytes(TARGET_MARKER.ljust(SECTOR_BYTES, b"\0"))
    command = f'qemu-io -d installed-sata "write -q -f -s {marker.name} 0 {SECTOR_BYTES}"'
    response = guest.execute("human-monitor-command", {"command-line": command})
    if response.strip():
        raise RuntimeError(f"Could not mark the virtual target: {response.strip()}")
    check = read_image_slice(options, target, case / "target-marker-readback.raw", 0, SECTOR_BYTES, shared=True)
    if check != marker.read_bytes():
        raise RuntimeError("The marked virtual target was not readable.")
    offset = len(guest.read_serial())
    guest.execute("system_reset")
    guest.execute("cont")
    return offset


def confirm_interactive(guest, options, case, target):
    def wait(marker, offset):
        return guest.wait_serial(b"ARCTICC UEFI " + marker + b"\n", offset, timeout=options.boot_timeout)

    def unchanged(stage):
        guest.execute("stop")
        try:
            ranges = image_ranges(options, target, shared=True)
            json_log(case / f"{stage}-image-ranges.json", ranges)
            if any(entry["data"] or not entry["zero"] for entry in ranges):
                raise RuntimeError(f"Disk changed during {stage}.")
        finally:
            guest.execute("cont")

    offset = 0
    for stage, keys in (("escape", ("esc",)), ("incorrect-token", (*"narobe", "ret")),
                        ("confirmed", (*"izbrisi", "spc", "1", "ret"))):
        review = re.sub(rb"\x1b\[[0-?]*[ -/]*[@-~]", b"", wait(b"REVIEW READY", offset))
        if INSTALL_MODEL.encode("ascii") not in review or b"ARCTICC-UEFI-TEST" not in review:
            raise RuntimeError("The review does not show the virtual target model and serial number.")
        unchanged(f"{stage}-review")
        offset = len(guest.read_serial())
        guest.firmware_keys("n")
        wait(b"SELECT READY", offset)
        offset = len(guest.read_serial())
        guest.firmware_keys("1", "ret")
        wait(b"CONFIRM READY", offset)
        unchanged(f"{stage}-confirm")
        offset = len(guest.read_serial())
        guest.firmware_keys(*keys)
        if stage == "confirmed":
            return offset
        wait(b"INSTALL CANCEL", offset)
        unchanged(f"{stage}-cancel")
        print(f"Interactive installer {stage} left the virtual disk unchanged.", flush=True)
        offset = len(guest.read_serial())
        guest.execute("system_reset")


def with_installed_guids(prefix, backup, front):
    primary = bytearray(prefix)
    secondary = bytearray(backup)
    table_bytes = GPT_BACKUP_BYTES - SECTOR_BYTES
    disk_guid = front[SECTOR_BYTES + 56:SECTOR_BYTES + 72]
    esp_guid = front[2 * SECTOR_BYTES + 16:2 * SECTOR_BYTES + 32]
    for guid in (disk_guid, esp_guid):
        identifier = UUID(bytes_le=guid)
        if identifier.version != 4 or identifier.variant != RFC_4122:
            raise RuntimeError("The installer did not generate valid GPT identifiers.")
    if (disk_guid == esp_guid or disk_guid == primary[SECTOR_BYTES + 56:SECTOR_BYTES + 72] or
            esp_guid == primary[2 * SECTOR_BYTES + 16:2 * SECTOR_BYTES + 32]):
        raise RuntimeError("The installer reused a GPT identifier.")

    for data, header, table in ((primary, SECTOR_BYTES, 2 * SECTOR_BYTES), (secondary, table_bytes, 0)):
        data[header + 56:header + 72] = disk_guid
        data[table + 16:table + 32] = esp_guid
        pack_into("<I", data, header + 88, crc32(data[table:table + table_bytes]))
        pack_into("<I", data, header + 16, 0)
        pack_into("<I", data, header + 16, crc32(data[header:header + 92]))
    return bytes(primary), bytes(secondary)


def verify_installed_ranges(options, case, target, expected):
    prefix, backup = expected
    written = (unpack_from("<Q", prefix, 2 * SECTOR_BYTES + 40)[0] + 1) * SECTOR_BYTES if options.interactive else len(prefix)
    prefix_end = ((written + QCOW_CLUSTER_BYTES - 1) // QCOW_CLUSTER_BYTES) * QCOW_CLUSTER_BYTES
    backup_start = options.target_bytes - len(backup)
    tail_start = (backup_start // QCOW_CLUSTER_BYTES) * QCOW_CLUSTER_BYTES
    ranges = image_ranges(options, target)
    json_log(case / "installed-image-ranges.json", ranges)
    for extent in ranges:
        start, end = extent["start"], extent["start"] + extent["length"]
        if (extent["data"] or not extent["zero"]) and end > prefix_end and start < tail_start:
            raise RuntimeError(f"Unexpected written data outside the installation ranges: {extent!r}")

    front = read_image_slice(options, target, case / "installed-prefix.raw", 0, prefix_end)
    tail = read_image_slice(options, target, case / "installed-tail.raw", tail_start, options.target_bytes - tail_start)
    if options.interactive:
        prefix, backup = with_installed_guids(prefix, backup, front)
    if front != prefix.ljust(prefix_end, b"\0") or tail != backup.rjust(options.target_bytes - tail_start, b"\0"):
        raise RuntimeError("The installed prefix or backup GPT differs from the expected relocated image.")

    result = {"disk_bytes": options.target_bytes, "host_file_bytes": target.stat().st_size,
              "prefix_bytes": len(prefix), "prefix_sha256": hashlib.sha256(front[:len(prefix)]).hexdigest(),
              "backup_offset_bytes": backup_start, "backup_bytes": len(backup),
              "backup_sha256": hashlib.sha256(tail[-len(backup):]).hexdigest()}
    json_log(case / "installed-image-verification.json", result)
    return result


def run_test(options):
    relocated = relocated_payload(options.expected_payload, options.target_bytes) if options.expected_payload else None
    case = options.output.resolve()
    case.mkdir(exist_ok=False)
    source_hash = sha256(options.usb)
    if relocated:
        target = case / "arcticc-installed.qcow2"
        run_image_tool(options, "create", "-f", "qcow2", "-o", f"cluster_size={QCOW_CLUSTER_BYTES},preallocation=off",
                       target, options.target_bytes)
        json_log(case / "blank-image-info.json", image_info(options, target))
    else:
        target = case / "arcticc-installed.raw"
        with target.open("xb") as disk:
            disk.write(TARGET_MARKER)
            disk.truncate(DISK_BYTES)
        blank_hash = sha256(target)
        expected_hash = sha256(options.expected_disk) if options.expected_disk else None
        if blank_hash == expected_hash:
            raise RuntimeError("The destination already contains the installed image.")

    serial = case / "serial.log"
    args = qemu_arguments(options, case, target, serial)
    json_log(case / "qemu-arguments.json", args)
    with (case / "qemu-stderr.log").open("w", encoding="utf-8") as stderr:
        process = subprocess.Popen(args, cwd=case, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=stderr, text=True, encoding="utf-8",
                                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        guest = Guest(process, serial)
        try:
            if "QMP" not in guest.receive(time.monotonic() + 10):
                raise RuntimeError("Expected the QMP greeting.")
            guest.execute("qmp_capabilities")
            memory = guest.execute("query-memory-size-summary")
            if memory["base-memory"] != options.ram_mib * MIB or memory.get("plugged-memory", 0):
                raise RuntimeError(f"QEMU has unexpected RAM configuration {memory!r}.")
            json_log(case / "memory.json", memory)
            before = guest.execute("query-block")
            assert_blocks(before, {"usb-media": True, "target-media": False})
            json_log(case / "blocks-before-install.json", before)
            print(f"One isolated QEMU, PID {process.pid}, {options.ram_mib} MiB. Waiting for the UEFI installer.", flush=True)
            offset = 0
            if relocated:
                assert_qcow2_target(before, target, options.target_bytes)
                if options.interactive:
                    offset = confirm_interactive(guest, options, case, target)
                else:
                    offset = reject_unmarked_target(guest, options, case, target)
            trace = guest.wait_serial(INSTALL_RESULT, offset, timeout=options.boot_timeout)
            result = INSTALL_RESULT.search(trace)[0]
            if result != b"ARCTICC UEFI INSTALL PASS":
                raise RuntimeError(f"Installer stopped: {result.decode('ascii', errors='replace')}.")
            expected_target = f"ARCTICC UEFI INSTALL TARGET QEMU HARDDISK ARCTICC-UEFI-TEST {options.target_bytes} B\n"
            if not options.interactive and expected_target.encode("ascii") not in trace:
                raise RuntimeError("The installer did not report the expected SATA disk capacity.")

            print("Installer verified the virtual SATA disk. Detaching the virtual USB.", flush=True)
            after = detach_usb(guest)
            assert_blocks(after, {"target-media": False})
            json_log(case / "blocks-before-restart.json", after)
            if not relocated:
                installed_hash = sha256(target)
                if installed_hash in {blank_hash, source_hash} or expected_hash and installed_hash != expected_hash:
                    raise RuntimeError("The virtual SATA disk does not contain the expected installed image.")
            else:
                assert_qcow2_target(after, target, options.target_bytes)

            offset = len(guest.read_serial())
            guest.execute("system_reset")
            trace = guest.wait_serial(b"GUI ready\n", offset, timeout=options.boot_timeout)
            if b"ARCTICC UEFI INSTALL START\n" in trace:
                raise RuntimeError("The installer ran again after the virtual USB was detached.")
            assert_blocks(guest.execute("query-block"), {"target-media": False})
            guest.execute("screendump", {"filename": (case / "installed-desktop.ppm").as_posix()})

            display = GUI_RESOLUTION.search(trace)
            if not display:
                raise RuntimeError("ArcticC did not report its GUI resolution.")
            width, height = (int(value) for value in display.groups())
            guest.click_from_center(width, height, options.terminal_x, height - options.terminal_bottom)
            info = guest.terminal("systeminfo")
            free = next((line for line in info if re.fullmatch(r"Free allocator bytes: [1-9]\d*", line)), None)
            if "OS Name: ArcticC OS" not in info or free is None:
                raise RuntimeError(f"Unexpected systeminfo output {info!r}.")
            sample = guest.terminal("proc run pozdrav")
            process_result = next((line for line in sample if re.fullmatch(r"Process \d+ exited with status 0\.", line)), None)
            if process_result is None:
                raise RuntimeError(f"The installed OS did not run its built-in process: {sample!r}.")
        except Exception:
            if process.poll() is None:
                try:
                    guest.execute("screendump", {"filename": (case / "last-screen.ppm").as_posix()})
                    registers = guest.execute("human-monitor-command", {"command-line": "info registers"})
                    (case / "registers.txt").write_text(registers, encoding="utf-8")
                except (RuntimeError, OSError):
                    pass
            raise
        finally:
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

    if sha256(options.usb) != source_hash or not relocated and sha256(target) != installed_hash:
        raise RuntimeError("A virtual image changed unexpectedly during the boot test.")
    if relocated:
        json_log(case / "installed-image-info.json", image_info(options, target))
        verification = verify_installed_ranges(options, case, target, relocated)
        eligibility_proof = ("Default review, Escape and incorrect confirmation left the virtual disk unchanged.\n"
                             if options.interactive else "Unmarked disk was rejected and remained zero at its entire logical capacity.\n")
        write_proof = (eligibility_proof +
                       f"Installed disk prefix SHA256 {verification['prefix_sha256']}.\n"
                       f"Backup GPT at byte {verification['backup_offset_bytes']} SHA256 {verification['backup_sha256']}.\n"
                       f"Host qcow2 file bytes {verification['host_file_bytes']}.\n")
    else:
        write_proof = f"Installed disk SHA256 {installed_hash}.\n"
    proof = (f"PASS ArcticC installed and booted via UEFI from a new {options.target_bytes}-byte virtual SATA disk.\n"
             f"{write_proof}"
             f"Same QEMU PID {process.pid} throughout. Q35, UEFI, TCG, {options.ram_mib} MiB, VMX/SVM disabled, no network.\n"
             "Only file-backed virtual storage was attached. Installation USB was read-only.\n"
             "Removed the USB device and backend before reboot. ArcticC reached the desktop using only SATA.\n"
             f"{free}\n{process_result}\n")
    (case / "proof.txt").write_text(proof, encoding="utf-8")
    print(proof, end="")


def regular_file(value):
    try:
        path = Path(value).resolve(strict=True)
    except OSError as error:
        raise argparse.ArgumentTypeError(str(error)) from error
    if not path.is_file() or path.as_posix().startswith(("//./", "//?/GLOBALROOT/")):
        raise argparse.ArgumentTypeError(f"Expected a regular file, got {value}.")
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", type=regular_file, required=True)
    parser.add_argument("--usb", type=regular_file, required=True, help="Raw image of the installation USB")
    parser.add_argument("--ovmf-code", type=regular_file, required=True)
    parser.add_argument("--ovmf-vars", type=regular_file, help="Optional template, copied to output before QEMU starts")
    expected = parser.add_mutually_exclusive_group()
    expected.add_argument("--expected-disk", type=regular_file, help="Optional known-good 64 MiB raw SATA image")
    expected.add_argument("--expected-payload", type=regular_file, help="Template payload to verify on a thin virtual disk")
    parser.add_argument("--target-bytes", type=int, default=DISK_BYTES, help="Logical size of the new virtual disk in bytes")
    parser.add_argument("--qemu-img", type=regular_file, help="Image helper for thin virtual disks, defaults to next to QEMU")
    parser.add_argument("--interactive", action="store_true", help="Test the confirmation prompts in physical installer mode")
    parser.add_argument("--output", type=Path, required=True, help="New scratch directory for the virtual SATA disk and test evidence")
    parser.add_argument("--usb-controller", choices=("qemu-xhci", "usb-ehci"), default="qemu-xhci")
    parser.add_argument("--ram-mib", type=int, choices=(32, 64, 128), default=32, help="QEMU guest RAM in MiB")
    parser.add_argument("--firmware-debug", action="store_true", help="Record the OVMF debug console on port 0x402")
    parser.add_argument("--boot-timeout", type=int, default=120, help="Seconds to wait for each boot phase")
    parser.add_argument("--terminal-x", type=int, default=218, help="Terminal taskbar icon X coordinate")
    parser.add_argument("--terminal-bottom", type=int, default=22, help="Terminal taskbar icon distance from bottom")
    options = parser.parse_args()
    if options.boot_timeout < 1:
        parser.error("The boot timeout must be at least one second.")
    if options.expected_disk and options.expected_disk.stat().st_size != DISK_BYTES:
        parser.error("The expected virtual SATA image must be exactly 64 MiB.")
    if options.interactive and not options.expected_payload:
        parser.error("Interactive installer testing requires --expected-payload and a thin qcow2 image.")
    if options.target_bytes < DISK_BYTES or options.target_bytes % SECTOR_BYTES or options.target_bytes >= 1 << 63:
        parser.error("The target size must be at least 64 MiB and a multiple of 512 bytes.")
    if options.expected_payload:
        if options.qemu_img is None:
            image_name = "qemu-img.exe" if options.qemu.suffix.lower() == ".exe" else "qemu-img"
            options.qemu_img = options.qemu.with_name(image_name)
        if not options.qemu_img.is_file():
            parser.error("qemu-img must be installed alongside QEMU or passed with --qemu-img.")
    elif options.target_bytes != DISK_BYTES:
        parser.error("A disk larger than 64 MiB requires --expected-payload and a thin qcow2 image.")
    run_test(options)


if __name__ == "__main__":
    main()
