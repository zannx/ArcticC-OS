"""Test ArcticC release staging or rollback in one isolated UEFI guest."""

import argparse
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import re
import runpy
from secrets import token_bytes
import shutil
from struct import pack_into, unpack_from
import subprocess
import time
from zlib import crc32


HERE = Path(__file__).resolve().parent
MEDIA = runpy.run_path(str(HERE / "Build-ArcticC-UefiVirtualMedia.py"))
QEMU = runpy.run_path(str(HERE / "Test-ArcticC-UefiInstall.py"))
RELEASE = runpy.run_path(str(HERE / "arcticc_uefi_release_fixture.py"))
SECTOR = 512
RAM = 128 * 1024 * 1024
STATE = b"ARCTICC AB V1".ljust(16, b"\0")
HEALTH_MAGIC = b"ARCTICC AB OK V1"
HEALTH_OFFSET = 64 * SECTOR
UPDATE_OFFSET = 98304 * SECTOR
UPDATE_MAGIC = b"ARCTICC AB UP V1"
BOOT_DIRECTORY = (b"EFI        ", b"BOOT       ")
STAGED = b"ARCTICC AB STAGED\n"
ATTEMPT = b"ARCTICC AB ATTEMPT B\n"
B_IMAGE = b"ARCTICC AB B IMAGE VERIFIED\n"
WATCHDOG = b"ARCTICC AB B WATCHDOG ARMED\n"
HARDWARE_WATCHDOG = b"ARCTICC AB HARDWARE WATCHDOG ARMED\n"
KERNEL_HANG = b"ARCTICC AB KERNEL HANG\n"
KERNEL_HEALTH = b"ARCTICC AB KERNEL HEALTH COMMITTED\n"
KERNEL_HEALTH_FAILED = b"ARCTICC AB KERNEL HEALTH FAILED\n"
PROMOTE_B = b"ARCTICC AB PROMOTE B\n"
KEEP_B = b"ARCTICC AB KEEP B\n"
RECOVERY_OBSERVATION_SECONDS = 21
ROLLBACK = b"ARCTICC AB ROLLBACK A\n"
BOOT_A = b"ARCTICC AB BOOT A\n"
GUI_READY = b"GUI ready\n"
RECOVERED = re.compile(ROLLBACK + b".*?" + BOOT_A + b".*?" + GUI_READY, re.DOTALL)
CONSOLE_CONTROL = re.compile(rb"\x1b\[[0-?]*[ -/]*[@-~]")


def state_record(phase):
    record = bytearray(SECTOR)
    pack_into("<16sII", record, 0, STATE, phase, phase ^ 0xFFFFFFFF)
    pack_into("<I", record, 24, crc32(record[:24]))
    return bytes(record)


def health_record(phase, nonce):
    record = bytearray(SECTOR)
    pack_into("<16sII16s", record, 0, HEALTH_MAGIC, phase, phase ^ 0xFFFFFFFF, nonce)
    pack_into("<I", record, 40, crc32(record[:40]))
    return bytes(record)


def make_disk(path, manager, loader, active, candidate, failure, hardware_watchdog=False, health_nonce=None):
    for application in (manager, loader, failure):
        if not application.startswith(b"MZ"):
            raise ValueError("An EFI application is required for the manager, loader and failure fixture.")
    for kernel in (active, candidate) if candidate is not None else (active,):
        if b"\xd6\x50\x52\xe8" not in kernel[:32768]:
            raise ValueError("Both system images must have a Multiboot2 header.")
    if active == candidate:
        raise ValueError("The stable and candidate system images must differ.")
    config = (b"timeout: 0\nserial: yes\nverbose: yes\n\n"
              b"/ArcticC OS - Stable slot A\n"
              b"    protocol: multiboot2\n"
              b"    path: boot():/EFI/BOOT/SLOTA.BIN\n"
              b"    resolution: 1024x768x32\n")
    efi_directories = ()
    if hardware_watchdog:
        trial_config = config.replace(b"Stable slot A", b"Trial slot B").replace(b"SLOTA.BIN", b"SLOTB.BIN")
        efi_directories = ((b"TRIAL      ", ((b"LIMINE  EFI", loader, None),
                                             (b"LIMINE~1CON", trial_config, "limine.conf"))),)
    root_files = ((b"ABSTATE BIN", state_record(0), None), (b"INBOX   EFI", failure, None))
    partition_options = {}
    if candidate is not None:
        root_files += ((b"INBOX   BIN", candidate, None),)
    else:
        partition_options["partition_end"] = UPDATE_OFFSET // SECTOR
    MEDIA["disk_image"](path, b"ARCTICC AB ", 0x41524341, manager, root_files=root_files, boot_files=(
        (b"LIMINE~1CON", config, "limine.conf"), (b"SLOTA   EFI", loader, None),
        (b"SLOTA   BIN", active, None)), efi_directories=efi_directories, **partition_options)
    if health_nonce is not None:
        with path.open("r+b") as stream:
            stream.seek(HEALTH_OFFSET)
            if stream.read(SECTOR) != bytes(SECTOR):
                raise RuntimeError("The health mailbox overlaps disk content.")
            stream.seek(HEALTH_OFFSET)
            stream.write(health_record(0, health_nonce))


class FatReader:
    def __init__(self, path):
        self.image = path.read_bytes()
        partition = unpack_from("<Q", self.image, 2 * SECTOR + 32)[0] * SECTOR
        bpb = self.image[partition:partition + SECTOR]
        if unpack_from("<H", bpb, 11)[0] != SECTOR or not bpb[13]:
            raise ValueError("Expected the fixture's FAT32 boot volume.")
        self.cluster_size = bpb[13] * SECTOR
        self.fat = partition + unpack_from("<H", bpb, 14)[0] * SECTOR
        self.data = self.fat + bpb[16] * unpack_from("<I", bpb, 36)[0] * SECTOR
        self.root = unpack_from("<I", bpb, 44)[0]

    def chain(self, cluster):
        visited = set()
        while cluster < 0x0FFFFFF8:
            offset = self.data + (cluster - 2) * self.cluster_size
            if cluster < 2 or cluster in visited or offset + self.cluster_size > len(self.image):
                raise ValueError("Invalid FAT cluster chain in the virtual disk.")
            visited.add(cluster)
            yield self.image[offset:offset + self.cluster_size]
            cluster = unpack_from("<I", self.image, self.fat + 4 * cluster)[0] & 0x0FFFFFFF

    def entry(self, directory, name):
        for data in self.chain(directory):
            for index in range(0, len(data), 32):
                item = data[index:index + 32]
                if not item[0]:
                    raise FileNotFoundError(name)
                if item[:11] == name:
                    cluster = (unpack_from("<H", item, 20)[0] << 16) | unpack_from("<H", item, 26)[0]
                    return cluster, unpack_from("<I", item, 28)[0]
        raise FileNotFoundError(name)

    def read(self, *names):
        cluster = self.root
        for name in names:
            cluster, length = self.entry(cluster, name)
        result = b"".join(self.chain(cluster))[:length]
        if len(result) != length:
            raise ValueError("Incomplete file in virtual disk.")
        return result


def verify_disk(path, active, candidate, failure, phase):
    volume = FatReader(path)
    if volume.read(b"ABSTATE BIN") != state_record(phase):
        raise RuntimeError(f"Virtual disk does not contain durable A/B phase {phase}.")
    if volume.read(*BOOT_DIRECTORY, b"SLOTA   BIN") != active:
        raise RuntimeError("The stable system image changed.")
    for name, expected in ((b"SLOTB   EFI", failure), (b"SLOTB   BIN", candidate)):
        try:
            actual = volume.read(*BOOT_DIRECTORY, name)
        except FileNotFoundError:
            actual = None
        if actual != (expected if phase else None):
            raise RuntimeError(f"Unexpected persisted contents for {name!r}.")


def verify_health(path, phase, nonce):
    with path.open("rb") as stream:
        stream.seek(HEALTH_OFFSET)
        if stream.read(SECTOR) != health_record(phase, nonce):
            raise RuntimeError(f"Virtual disk does not contain durable health phase {phase}.")


def verify_staged_release(path, candidate):
    descriptor = bytearray(SECTOR)
    digest = hashlib.sha256(candidate).digest()
    pack_into("<16sIII32s", descriptor, 0, UPDATE_MAGIC, len(candidate), len(candidate) ^ 0xFFFFFFFF,
              crc32(candidate), digest)
    pack_into("<I", descriptor, 60, crc32(descriptor[:60]))
    with path.open("rb") as stream:
        stream.seek(UPDATE_OFFSET)
        if stream.read(SECTOR) != descriptor or stream.read(len(candidate)) != candidate:
            raise RuntimeError("Virtual disk does not contain the exact verified release and descriptor.")
        padding = -len(candidate) % SECTOR
        if stream.read(padding) != bytes(padding):
            raise RuntimeError("Staged release's last sector has invalid padding.")
    return digest[:16]


def qemu_arguments(options, case, disk, forwards=()):
    vars_file = case / "ovmf-test-vars.fd"
    shutil.copyfile(options.ovmf_vars, vars_file)
    cpu = "qemu64,phys-bits=36,pdpe1gb=on,vmx=off,svm=off"
    if forwards:
        cpu += ",rdrand=on"
    args = [str(options.qemu), "-machine", "q35,accel=tcg,smm=off,pflash0=ovmf-code,pflash1=ovmf-vars",
            "-global", "ICH9-LPC.disable_s3=1", "-cpu", cpu,
            "-m", "128M", "-smp", "1", "-no-user-config", "-nodefaults", "-nic", "none", "-display", "none",
            "-monitor", "none", "-qmp", "stdio", "-serial", f"file:{(case / 'serial.log').as_posix()}",
            "-device", "VGA,xres=1024,yres=768,edid=on,vgamem_mb=8",
            "-blockdev", QEMU["file_node"](options.ovmf_code, "ovmf-code", True),
            "-blockdev", QEMU["file_node"](vars_file, "ovmf-vars", False),
            "-blockdev", QEMU["file_node"](disk, "target-media", False),
            "-device", "ide-hd,id=installed-sata,bus=ide.0,drive=target-media,bootindex=1,write-cache=off,"
                       "model=QEMU HARDDISK,serial=ARCTICC-UEFI-TEST"]
    if (options.qemu.parent / "share").is_dir():
        args.extend(["-L", str(options.qemu.parent / "share")])
    if options.hardware_watchdog:
        args.extend(["-device", "i6300esb", "-action", "watchdog=reset"])
    if forwards:
        netdev = "user,id=release-net,restrict=on,ipv6=off"
        for index, (address, port) in enumerate(forwards):
            channel = f"release-{index}"
            args.extend(["-chardev", f"socket,id={channel},host=127.0.0.1,port={port},nodelay=on"])
            netdev += f",guestfwd=tcp:{address}:443-chardev:{channel}"
        args.extend(["-netdev", netdev, "-device", "e1000,netdev=release-net"])
        args.extend(["-object", f"filter-dump,id=release-packets,netdev=release-net,file={(case / 'release.pcap').as_posix()}"])
    return args


def assert_order(trace, *markers):
    trace = CONSOLE_CONTROL.sub(b"", trace)
    offset = 0
    for marker in markers:
        index = trace.find(marker, offset)
        if index < 0:
            raise RuntimeError(f"Missing or out-of-order serial marker {marker!r}.")
        offset = index + len(marker)


def open_terminal(guest, trace):
    display = QEMU["GUI_RESOLUTION"].search(trace)
    if not display:
        raise RuntimeError("Missing desktop resolution after startup.")
    width, height = (int(value) for value in display.groups())
    guest.click_from_center(width, height, 218, height - 22)


def terminal_checks(guest, trace, version):
    open_terminal(guest, trace)
    status = guest.terminal("update status")
    if f"Running ArcticC OS version: {version}" not in status:
        raise RuntimeError(f"Wrong active OS after recovery: {status!r}.")
    result = guest.terminal("proc run pozdrav")
    if not any(re.fullmatch(r"Process \d+ exited with status 0\.", line) for line in result):
        raise RuntimeError(f"Could not run a process in the recovered OS: {result!r}.")


def verify_recovered(guest, options, candidate):
    trace = guest.wait_serial(RECOVERED, 0, timeout=options.timeout)
    if options.hardware_watchdog:
        assert_order(trace, STAGED, ATTEMPT, HARDWARE_WATCHDOG,
                     b"/EFI/BOOT/SLOTB.BIN", b"ArcticC OS: pripravljeno\n", KERNEL_HANG,
                     ROLLBACK, BOOT_A, GUI_READY)
        events = [event for event in guest.events if event["event"] in ("WATCHDOG", "RESET")]
        if (len(events) != 2 or events[0]["event"] != "WATCHDOG" or
                events[0]["data"].get("action") != "reset" or events[1]["event"] != "RESET" or
                events[1]["data"].get("reason") != "guest-reset"):
            raise RuntimeError(f"Expected a hardware watchdog reset without host intervention: {events!r}.")
        return trace[trace.index(ROLLBACK):]

    candidate_crc = f"ARCTICC AB B IMAGE CRC32 {crc32(candidate):08x}\n".encode("ascii")
    assert_order(trace, STAGED, ATTEMPT, B_IMAGE, candidate_crc, WATCHDOG, ROLLBACK, BOOT_A, GUI_READY)
    if not any(event["event"] == "RESET" and event["data"].get("guest") for event in guest.events):
        raise RuntimeError("QEMU did not observe a guest-initiated reset.")
    return trace[trace.index(ROLLBACK):]


def reset_events(guest):
    return sum(event["event"] in ("WATCHDOG", "RESET") for event in guest.events)


def assert_scratch_disk(guest, disk):
    blocks = guest.execute("query-block")
    QEMU["assert_blocks"](blocks, {"target-media": False})
    target = next(block for block in blocks if block.get("inserted", {}).get("node-name") == "target-media")
    node = target["inserted"]
    image = node["image"]
    if (target["qdev"] != "installed-sata" or node["drv"] != "raw" or
            Path(image["filename"]).resolve() != disk or image["virtual-size"] != 64 * 1024 * 1024 or
            node.get("backing_file_depth", 0)):
        raise RuntimeError(f"QEMU did not attach the expected scratch disk: {target!r}.")
    return blocks


def observe_watchdog_disarmed(guest):
    events_before = reset_events(guest)
    deadline = time.monotonic() + RECOVERY_OBSERVATION_SECONDS
    while time.monotonic() < deadline:
        if reset_events(guest) != events_before:
            raise RuntimeError("An unexpected reset occurred while observing the watchdog.")
        if guest.process.poll() is not None:
            raise RuntimeError("QEMU exited while observing the stable slot.")
        time.sleep(0.25)


def check_healthy_trial(guest, options, case, disk, template, nonce):
    assert_scratch_disk(guest, disk)
    guest.execute("stop")
    if guest.execute("query-status")["running"]:
        raise RuntimeError("The guest must be paused before replacing the scratch-disk contents.")
    result = guest.execute("human-monitor-command", {"command-line": 'qemu-io -d installed-sata "flush"'})
    if result.strip():
        raise RuntimeError(f"Could not flush the virtual SATA disk: {result!r}.")
    failed_disk = case / "arcticc-failed-trial.raw"
    shutil.copyfile(disk, failed_disk)
    if disk.stat().st_size != template.stat().st_size:
        raise RuntimeError("The healthy template must be the same size as the scratch disk.")
    # Keep the same open raw-disk file, while replacing its contents with the VM paused.
    with template.open("rb") as source, disk.open("r+b") as destination:
        shutil.copyfileobj(source, destination)
        destination.flush()
        os.fsync(destination.fileno())
    if QEMU["sha256"](disk) != QEMU["sha256"](template):
        raise RuntimeError("The initialized virtual disk differs from the healthy template.")

    offset = len(guest.read_serial())
    guest.execute("system_reset")
    guest.execute("cont")
    outcome = re.compile(b"|".join((KERNEL_HEALTH, KERNEL_HEALTH_FAILED, ROLLBACK)))
    trace = guest.wait_serial(outcome, offset, timeout=options.timeout)
    if KERNEL_HEALTH not in trace:
        raise RuntimeError("The candidate did not commit a healthy-boot acknowledgement.")
    assert_order(trace, STAGED, ATTEMPT, HARDWARE_WATCHDOG, b"/EFI/BOOT/SLOTB.BIN", GUI_READY, KERNEL_HEALTH)
    verify_health(disk, 2, nonce)
    terminal_checks(guest, trace, options.healthy_version)
    print("The real kernel acknowledged the healthy trial on disk and completed a process.", flush=True)
    observe_watchdog_disarmed(guest)

    check_promotion(guest, options)
    return failed_disk


def check_promotion(guest, options):
    for marker in (PROMOTE_B, KEEP_B):
        offset = len(guest.read_serial())
        guest.execute("system_reset")
        trace = guest.wait_serial(GUI_READY, offset, timeout=options.timeout)
        assert_order(trace, marker, b"/EFI/BOOT/SLOTB.BIN", GUI_READY)
        if any(tag in trace for tag in (BOOT_A, ATTEMPT, HARDWARE_WATCHDOG, KERNEL_HANG)):
            raise RuntimeError("The accepted slot was not loaded directly.")
        terminal_checks(guest, trace, options.healthy_version)
    print("The accepted version remained the default across two further restarts.", flush=True)


@contextmanager
def boot_guest(options, case, disk, forwards=()):
    args = qemu_arguments(options, case, disk, forwards)
    QEMU["json_log"](case / "qemu-arguments.json", args)
    with (case / "qemu-stderr.log").open("w", encoding="utf-8") as stderr:
        process = subprocess.Popen(args, cwd=case, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=stderr, text=True, encoding="utf-8",
                                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        guest = QEMU["Guest"](process, case / "serial.log")
        try:
            if "QMP" not in guest.receive(time.monotonic() + 10):
                raise RuntimeError("Expected the QMP greeting.")
            guest.execute("qmp_capabilities")
            memory = guest.execute("query-memory-size-summary")
            if memory["base-memory"] != RAM or memory.get("plugged-memory", 0):
                raise RuntimeError(f"Unexpected guest memory configuration: {memory!r}.")
            QEMU["json_log"](case / "memory.json", memory)
            QEMU["json_log"](case / "attached-blocks.json", assert_scratch_disk(guest, disk))
            yield guest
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


def run_release(options, case, disk, manager, loader, active, candidate, failure):
    if b"\xd6\x50\x52\xe8" not in candidate[:32768] or active == candidate or len(candidate) > 8 * 1024 * 1024:
        raise ValueError("An independent Multiboot2 release image of at most 8 MiB is required.")
    factory_nonce = token_bytes(16)
    make_disk(disk, manager, loader, active, None, failure, True, factory_nonce)
    verify_disk(disk, active, candidate, failure, 0)
    verify_health(disk, 0, factory_nonce)
    try:
        FatReader(disk).read(b"INBOX   BIN")
    except FileNotFoundError:
        pass
    else:
        raise RuntimeError("The update image must be absent before the guest downloads it.")
    with disk.open("rb") as stream:
        stream.seek(UPDATE_OFFSET)
        blank_update = bytes(SECTOR * (1 + (len(candidate) + SECTOR - 1) // SECTOR))
        if stream.read(len(blank_update)) != blank_update:
            raise RuntimeError("The isolated release storage must begin empty.")

    requests = []
    if options.github_release:
        network = RELEASE["forward_github_release"](requests)
        network_log = case / "github-tls-relays.json"
    else:
        network = RELEASE["serve_release"](options.release_tls, options.healthy_version, candidate, requests)
        network_log = case / "release-https-requests.json"
    try:
        with network as forwards:
            with boot_guest(options, case, disk, forwards) as guest:
                pid = guest.process.pid
                trace = guest.wait_serial(GUI_READY, 0, timeout=options.timeout)
                assert_order(trace, BOOT_A, GUI_READY)
                terminal_checks(guest, trace, options.active_version)
                dhcp = guest.terminal("net dhcp")
                if "DHCP IPv4: 10.0.2.15" not in dhcp:
                    raise RuntimeError(f"Could not initialize the isolated release network: {dhcp!r}.")
                downloaded = guest.terminal("update download", timeout=options.timeout)
                success = "Update saved to slot B. Restart to try the new version."
                if "Download verified by SHA-256." not in downloaded or success not in downloaded:
                    raise RuntimeError(f"The guest did not stage the verified release: {downloaded!r}.")
                nonce = verify_staged_release(disk, candidate)
                verify_disk(disk, active, candidate, failure, 0)
                verify_health(disk, 0, factory_nonce)
                print("The guest downloaded and verified the HTTPS release and staged its exact bytes on disk.", flush=True)

                offset = len(guest.read_serial())
                guest.execute("system_reset")
                trace = guest.wait_serial(KERNEL_HEALTH, offset, timeout=options.timeout)
                assert_order(trace, b"ARCTICC AB RELEASE STAGED\n", ATTEMPT, HARDWARE_WATCHDOG,
                             b"/EFI/BOOT/SLOTB.BIN", GUI_READY, KERNEL_HEALTH)
                verify_disk(disk, active, candidate, failure, 2)
                verify_health(disk, 2, nonce)
                terminal_checks(guest, trace, options.healthy_version)
                observe_watchdog_disarmed(guest)
                check_promotion(guest, options)
                if any(event["event"] == "WATCHDOG" for event in guest.events):
                    raise RuntimeError("The healthy candidate unexpectedly triggered the hardware watchdog.")
    finally:
        QEMU["json_log"](network_log, requests)

    if options.github_release:
        routes = {route: host for _, host, route in RELEASE["GITHUB_ROUTES"]}
        logged_routes = {entry["channel"]: entry for entry in requests}
        if (len(requests) != len(routes) or logged_routes.keys() != routes.keys() or
                any(entry["host"] != routes[channel] or entry["port"] != 443 or
                    not entry.get("peer") or not entry["bytes_to_origin"] or not entry["bytes_from_origin"]
                    for channel, entry in logged_routes.items()) or
                logged_routes["binary-asset"]["bytes_from_origin"] < len(candidate)):
            raise RuntimeError(f"Expected four public GitHub TLS streams including the full release asset: {requests!r}.")
        source_proof = ("Restricted emulated networking used loopback TCP relays exclusively to github.com:443 and "
                        "release-assets.githubusercontent.com:443. The guest validated public HTTPS with the original CA "
                        "store and the relays forwarded encrypted bytes unchanged.\n")
    else:
        github, cdn = RELEASE["GITHUB"], RELEASE["CDN"]
        if ([(request["host"], request["status"]) for request in requests] != [(github, 200), (github, 302), (cdn, 200)] or
                requests[-1]["bytes"] != len(candidate)):
            raise RuntimeError(f"Unexpected release manifest, redirect or asset transfer: {requests!r}.")
        source_proof = "Restricted emulated networking reached only fresh loopback HTTPS fixture services.\n"
    verify_disk(disk, active, candidate, failure, 4)
    verify_health(disk, 2, nonce)
    verify_staged_release(disk, candidate)
    proof = (f"PASS release download, disk staging and confirmed boot in one isolated QEMU (PID {pid}, 128 MiB).\n"
             "Only a scratch virtual SATA disk and OVMF files were attached. No USB or physical devices.\n"
             f"{source_proof}"
             f"ArcticC {options.active_version} fetched the release manifest, followed the allowed CDN redirect and verified SHA-256.\n"
             f"The guest wrote {len(candidate)} bytes to its scratch disk, SHA-256 {hashlib.sha256(candidate).hexdigest()}.\n"
             f"The next restart tried ArcticC {options.healthy_version}, which passed boot health and ran process pozdrav.\n"
             "The confirmed version remained default across two further restarts and the previous slot was unchanged.\n")
    (case / "proof.txt").write_text(proof, encoding="utf-8")
    print(proof, end="")


def run(options):
    case = options.output.resolve()
    case.mkdir(exist_ok=False)
    disk = case / "arcticc-ab.raw"
    active = options.active.read_bytes()
    candidate = options.candidate.read_bytes()
    failure = options.failure.read_bytes()
    manager = options.manager.read_bytes()
    loader = options.loader.read_bytes()
    if options.release_tls or options.github_release:
        run_release(options, case, disk, manager, loader, active, candidate, failure)
        return
    failed_nonce = token_bytes(16) if options.healthy_candidate else None
    make_disk(disk, manager, loader, active, candidate, failure, options.hardware_watchdog, failed_nonce)
    verify_disk(disk, active, candidate, failure, 0)
    if options.healthy_candidate:
        healthy = options.healthy_candidate.read_bytes()
        if healthy == candidate:
            raise ValueError("The healthy candidate must differ from the hanging fixture.")
        healthy_nonce = token_bytes(16)
        healthy_template = case / "healthy-template.raw"
        make_disk(healthy_template, manager, loader, active, healthy, failure, True, healthy_nonce)
        verify_disk(healthy_template, active, healthy, failure, 0)
    with boot_guest(options, case, disk) as guest:
        pid = guest.process.pid
        print(f"One isolated QEMU, PID {pid}, 128 MiB. Waiting for unattended rollback.", flush=True)
        trace = verify_recovered(guest, options, candidate)
        terminal_checks(guest, trace, options.active_version)
        print("Stable ArcticC recovered and a process completed after the unattended reset.", flush=True)
        if options.hardware_watchdog:
            observe_watchdog_disarmed(guest)

        offset = len(guest.read_serial())
        guest.execute("system_reset")
        again = guest.wait_serial(GUI_READY, offset, timeout=options.timeout)
        assert_order(again, BOOT_A, GUI_READY)
        if any(marker in again for marker in (STAGED, ATTEMPT, WATCHDOG, HARDWARE_WATCHDOG, KERNEL_HANG)):
            raise RuntimeError("The rejected slot was retried after another restart.")
        if options.hardware_watchdog and sum(event["event"] == "WATCHDOG" for event in guest.events) != 1:
            raise RuntimeError("The hardware watchdog fired more than once.")
        if options.healthy_candidate:
            failed_disk = check_healthy_trial(guest, options, case, disk, healthy_template, healthy_nonce)
            if sum(event["event"] == "WATCHDOG" for event in guest.events) != 1:
                raise RuntimeError("The healthy candidate reset through the hardware watchdog.")

    if options.healthy_candidate:
        verify_disk(failed_disk, active, candidate, failure, 2)
        verify_health(failed_disk, 1, failed_nonce)
        verify_disk(disk, active, healthy, failure, 4)
        verify_health(disk, 2, healthy_nonce)
    else:
        verify_disk(disk, active, candidate, failure, 2)
    failure_proof = ("Slot B entered the real ArcticC kernel, reached the startup callback and deliberately hung.\n"
                     "QEMU reported an i6300esb hardware WATCHDOG event with action reset before any host reset.\n"
                     f"Slot A ran for another {RECOVERY_OBSERVATION_SECONDS} s without a watchdog reset.\n"
                     if options.hardware_watchdog else
                     "The EFI failure fixture armed the watchdog and stalled before ExitBootServices.\n"
                     "QEMU reported a guest reset before any host-requested reset.\n")
    proof = (f"PASS durable candidate and automatic rollback in one isolated QEMU (PID {pid}, 128 MiB).\n"
             "Only a scratch virtual SATA disk and OVMF files were attached. No USB, networking or physical devices.\n"
             f"Candidate B persisted byte-for-byte, SHA-256 {hashlib.sha256(candidate).hexdigest()}.\n"
             f"{failure_proof}The spent attempt survived on disk.\n"
             f"The unchanged slot A booted ArcticC {options.active_version}; process pozdrav exited with status 0.\n"
             "One further restart booted slot A without retrying B.\n")
    if options.healthy_candidate:
        proof += (f"Healthy slot B ran ArcticC {options.healthy_version} and wrote a durable health acknowledgement.\n"
                  f"Confirmed image SHA-256 {hashlib.sha256(healthy).hexdigest()}.\n"
                  f"The hardware watchdog stayed disarmed for {RECOVERY_OBSERVATION_SECONDS} s after confirmation.\n"
                  "Two further restarts booted confirmed B as default, and the on-disk A/B state was accepted.\n")
    (case / "proof.txt").write_text(proof, encoding="utf-8")
    print(proof, end="")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("qemu", "ovmf-code", "ovmf-vars", "manager", "loader", "active", "candidate", "failure"):
        parser.add_argument(f"--{name}", type=QEMU["regular_file"], required=True)
    parser.add_argument("--active-version", required=True)
    parser.add_argument("--hardware-watchdog", action="store_true", help="Test a post-handoff kernel hang with i6300esb")
    parser.add_argument("--healthy-candidate", type=QEMU["regular_file"], help="Also confirm this candidate in the same VM")
    parser.add_argument("--healthy-version", help="Version expected in the confirmed candidate")
    release = parser.add_mutually_exclusive_group()
    release.add_argument("--release-tls", type=Path, help="Stage --candidate using an HTTPS fixture with these TLS files")
    release.add_argument("--github-release", action="store_true", help="Download the public GitHub release and compare it with --candidate")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=75)
    options = parser.parse_args()
    if options.timeout < 1:
        parser.error("The timeout must be at least one second.")
    if options.healthy_candidate and not (options.hardware_watchdog and options.healthy_version):
        parser.error("Healthy candidate testing requires --hardware-watchdog and --healthy-version.")
    if options.release_tls or options.github_release:
        if options.healthy_candidate or not (options.hardware_watchdog and options.healthy_version):
            parser.error("Release testing requires --hardware-watchdog and --healthy-version, and uses --candidate.")
    if options.release_tls:
        options.release_tls = options.release_tls.resolve()
        if not all((options.release_tls / name).is_file() for name in ("server.pem", "server-key.pem")):
            parser.error("--release-tls must contain server.pem and server-key.pem from the fixture generator.")
    run(options)


if __name__ == "__main__":
    main()
