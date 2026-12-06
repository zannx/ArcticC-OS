"""Build local GPT/FAT32 fixtures for the ArcticC UEFI installer and project disk."""

import argparse
import hashlib
from pathlib import Path
from struct import pack_into, unpack_from
from uuid import UUID, uuid4
from zlib import crc32


SECTOR = 512
DISK_SECTORS = 64 * 1024 * 1024 // SECTOR
LAST_LBA = DISK_SECTORS - 1
PARTITION_START = 2048
GPT_ENTRY_COUNT = 128
GPT_ENTRY_BYTES = 128
GPT_ENTRY_SECTORS = GPT_ENTRY_COUNT * GPT_ENTRY_BYTES // SECTOR
BACKUP_START = LAST_LBA - GPT_ENTRY_SECTORS
FAT_RESERVED = 32
FAT_COPIES = 2
FAT_END = 0x0FFFFFFF
EFI_SYSTEM_PARTITION = UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b")
BASIC_DATA_PARTITION = UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7")
PROJECT_DISK_SECTORS = 256 * 1024 * 1024 // SECTOR
PROJECT_ESP_END = 98304
PROJECT_START = 131072
PROJECT_SECTORS = 262144
PROJECT_NAME = "ArcticC Project"
PROJECT_LABEL = b"ARCTICCPRJ "
PROJECT_SERIAL = "ARCTICC-PROJECT-QEMU"
PROJECT_MARKER_LBA = 2
PROJECT_MARKER = b"ARCTICC PRJ V1"
PAYLOAD_MAGIC = b"ARCTICC UEFI VIRTUAL INSTALL V1"
AB_PAYLOAD_MAGIC = b"ARCTICC UEFI AB INSTALL V1"
AB_RELEASE_MAGIC = b"ARCTICC AB UP V1"
AB_RELEASE_MIN_BYTES = 4096
AB_RELEASE_MAX_BYTES = 8 * 1024 * 1024
MULTIBOOT2_MAGIC = 0xE85250D6
MULTIBOOT2_SEARCH_BYTES = 32768


def gpt_header(current_lba, backup_lba, entries_lba, disk_id, entries_crc, last_usable):
    header = bytearray(SECTOR)
    pack_into("<8sIIIIQQQQ16sQIII", header, 0, b"EFI PART", 0x10000, 92, 0, 0,
              current_lba, backup_lba, 2 + GPT_ENTRY_SECTORS, last_usable,
              disk_id.bytes_le, entries_lba, GPT_ENTRY_COUNT, GPT_ENTRY_BYTES, entries_crc)
    pack_into("<I", header, 16, crc32(header[:92]))
    return header


def gpt(label, partition_end=BACKUP_START, *, disk_sectors=DISK_SECTORS, project=None):
    disk_id = uuid4()
    last_lba = disk_sectors - 1
    backup_start = last_lba - GPT_ENTRY_SECTORS
    protective_mbr = bytearray(SECTOR)
    pack_into("<B3sB3sII", protective_mbr, 446, 0, b"\x00\x02\x00", 0xEE,
              b"\xff\xff\xff", 1, last_lba)
    protective_mbr[-2:] = b"\x55\xaa"

    entries = bytearray(GPT_ENTRY_SECTORS * SECTOR)
    pack_into("<16s16sQQQ72s", entries, 0, EFI_SYSTEM_PARTITION.bytes_le, uuid4().bytes_le,
              PARTITION_START, partition_end - 1, 0, label.encode("utf-16le"))
    if project is not None:
        pack_into("<16s16sQQQ72s", entries, GPT_ENTRY_BYTES, BASIC_DATA_PARTITION.bytes_le, project.bytes_le,
                  PROJECT_START, PROJECT_START + PROJECT_SECTORS - 1, 0, PROJECT_NAME.encode("utf-16le"))
    checksum = crc32(entries)
    primary = gpt_header(1, last_lba, 2, disk_id, checksum, backup_start - 1)
    secondary = gpt_header(last_lba, 1, backup_start, disk_id, checksum, backup_start - 1)
    return protective_mbr + primary + entries, entries + secondary, disk_id


def fat_boot_records(label, volume_id, partition_sectors, fat_sectors, free_clusters, next_free, *,
                     partition_start=PARTITION_START):
    bpb = bytearray(SECTOR)
    bpb[:11] = b"\xeb\x58\x90MSDOS5.0"
    pack_into("<HBHBHHBHHHII", bpb, 11, SECTOR, 1, FAT_RESERVED, FAT_COPIES, 0, 0,
              0xF8, 0, 63, 255, partition_start, partition_sectors)
    pack_into("<IHHIHH", bpb, 36, fat_sectors, 0, 0, 2, 1, 6)
    bpb[64:67] = b"\x80\x00\x29"
    pack_into("<I", bpb, 67, volume_id)
    bpb[71:82] = label
    bpb[82:90] = b"FAT32   "
    bpb[-2:] = b"\x55\xaa"

    fsinfo = bytearray(SECTOR)
    pack_into("<I", fsinfo, 0, 0x41615252)
    pack_into("<III", fsinfo, 484, 0x61417272, free_clusters, next_free)
    pack_into("<I", fsinfo, 508, 0xAA550000)
    return bpb + fsinfo


def fat_entry(name, attributes, cluster, length=0):
    entry = bytearray(32)
    entry[:11] = name
    entry[11] = attributes
    pack_into("<H", entry, 20, cluster >> 16)
    pack_into("<HI", entry, 26, cluster & 0xFFFF, length)
    return entry


def file_entries(name, cluster, length, long_name=None):
    entry = fat_entry(name, 0x20, cluster, length)
    if long_name is None:
        return entry

    # The only long name used here, limine.conf, fits in a single VFAT entry.
    encoded = (long_name + "\0").encode("utf-16le").ljust(26, b"\xff")
    checksum = 0
    for byte in name:
        checksum = ((checksum >> 1) + ((checksum & 1) << 7) + byte) & 0xFF
    long_entry = bytearray(32)
    long_entry[0] = 0x41
    long_entry[11] = 0x0F
    long_entry[13] = checksum
    long_entry[1:11], long_entry[14:26], long_entry[28:32] = encoded[:10], encoded[10:22], encoded[22:26]
    return long_entry + entry


def subdirectory(cluster, parent):
    return fat_entry(b".          ", 0x10, cluster) + fat_entry(b"..         ", 0x10, parent)


def project_marker(disk_id, partition_id, serial):
    serial_bytes = serial.encode("ascii")
    if not 1 <= len(serial_bytes) <= 20 or not all(32 <= byte <= 126 for byte in serial_bytes):
        raise ValueError("Invalid ATA serial for the project disk.")
    marker = bytearray(SECTOR)
    pack_into("<16s16s16s20s", marker, 0, PROJECT_MARKER, disk_id.bytes_le, partition_id.bytes_le,
              serial_bytes.ljust(20, b" "))
    pack_into("<I", marker, 68, crc32(marker[:68]))
    return marker


def write_project_partition(stream, disk_id, partition_id):
    fat_sectors = (PROJECT_SECTORS - FAT_RESERVED + 131) // 130
    data_start = PROJECT_START + FAT_RESERVED + FAT_COPIES * fat_sectors
    data_clusters = PROJECT_START + PROJECT_SECTORS - data_start
    boot = fat_boot_records(PROJECT_LABEL, int.from_bytes(partition_id.bytes_le[:4], "little"), PROJECT_SECTORS,
                            fat_sectors, data_clusters - 1, 3, partition_start=PROJECT_START)
    for relative in (0, 6):
        stream.seek((PROJECT_START + relative) * SECTOR)
        stream.write(boot)
    stream.seek((PROJECT_START + PROJECT_MARKER_LBA) * SECTOR)
    stream.write(project_marker(disk_id, partition_id, PROJECT_SERIAL))

    fat_head = bytearray(SECTOR)
    pack_into("<III", fat_head, 0, 0x0FFFFFF8, FAT_END, FAT_END)
    for index in range(FAT_COPIES):
        stream.seek((PROJECT_START + FAT_RESERVED + index * fat_sectors) * SECTOR)
        stream.write(fat_head)
    stream.seek(data_start * SECTOR)
    stream.write(fat_entry(PROJECT_LABEL, 0x08, 0))


def disk_image(output, label, volume_id, efi_app, root_files=(), boot_files=(), efi_directories=(), *,
               partition_end=BACKUP_START, project_disk=False):
    disk_sectors = PROJECT_DISK_SECTORS if project_disk else DISK_SECTORS
    backup_start = disk_sectors - 1 - GPT_ENTRY_SECTORS
    project_id = uuid4() if project_disk else None
    if project_disk:
        if partition_end > PROJECT_START or PROJECT_START + PROJECT_SECTORS > backup_start:
            raise ValueError("Invalid project disk geometry.")
    partition_sectors = partition_end - PARTITION_START
    fat_sectors = (partition_sectors - FAT_RESERVED + 2 + 129) // 130
    data_start = PARTITION_START + FAT_RESERVED + FAT_COPIES * fat_sectors
    data_clusters = partition_end - data_start
    if not (partition_end <= backup_start and 65525 <= data_clusters < FAT_END and
            fat_sectors * SECTOR // 4 >= data_clusters + 2):
        raise ValueError("Invalid FAT32 geometry.")
    fat = bytearray(fat_sectors * SECTOR)
    pack_into("<II", fat, 0, 0x0FFFFFF8, FAT_END)
    next_cluster = 2
    data_blocks = {}

    def allocate(data):
        nonlocal next_cluster
        first = next_cluster
        next_cluster += (len(data) + SECTOR - 1) // SECTOR
        if next_cluster <= first or next_cluster > data_clusters + 2:
            raise ValueError("Payload exceeds the FAT32 image.")
        for cluster in range(first, next_cluster - 1):
            pack_into("<I", fat, cluster * 4, cluster + 1)
        pack_into("<I", fat, (next_cluster - 1) * 4, FAT_END)
        data_blocks[first] = data
        return first

    root, efi, boot = [allocate(bytes(SECTOR)) for _ in range(3)]
    directory = bytearray(fat_entry(label, 0x08, 0) + fat_entry(b"EFI        ", 0x10, efi))
    efi_directory = subdirectory(efi, 0) + fat_entry(b"BOOT       ", 0x10, boot)
    boot_directory = subdirectory(boot, efi)
    for entries, files in ((directory, root_files), (boot_directory, (
            (b"BOOTX64 EFI", efi_app, None), *boot_files))):
        for name, data, long_name in files:
            entries.extend(file_entries(name, allocate(data), len(data), long_name))

    subdirectories = []
    for short_name, files in efi_directories:
        child = allocate(bytes(SECTOR))
        child_directory = subdirectory(child, efi)
        for name, data, long_name in files:
            child_directory.extend(file_entries(name, allocate(data), len(data), long_name))
        efi_directory.extend(fat_entry(short_name, 0x10, child))
        subdirectories.append((child, child_directory))

    for cluster, entries in ((root, directory), (efi, efi_directory), (boot, boot_directory), *subdirectories):
        if len(entries) + 32 > SECTOR:
            raise ValueError("FAT32 directory exceeds its reserved cluster.")
        data_blocks[cluster] = entries

    primary, backup, disk_id = gpt(label.decode("ascii").rstrip(), partition_end,
                                   disk_sectors=disk_sectors, project=project_id)
    fat_label = fat_boot_records(label, volume_id, partition_sectors, fat_sectors,
                                 data_clusters - (next_cluster - 2), next_cluster)
    with output.open("xb") as stream:
        stream.truncate(disk_sectors * SECTOR)
        stream.write(primary)
        for relative in (0, 6):
            stream.seek((PARTITION_START + relative) * SECTOR)
            stream.write(fat_label)
        for index in range(FAT_COPIES):
            stream.seek((PARTITION_START + FAT_RESERVED + index * fat_sectors) * SECTOR)
            stream.write(fat)
        for cluster, contents in data_blocks.items():
            stream.seek((data_start + cluster - 2) * SECTOR)
            stream.write(contents)
        if project_id is not None:
            write_project_partition(stream, disk_id, project_id)
        stream.seek(backup_start * SECTOR)
        stream.write(backup)

    return (data_start + next_cluster - 2) * SECTOR


def build_project_disk(kernel, loader, output):
    if b"\xd6\x50\x52\xe8" not in kernel[:32768] or not loader.startswith(b"MZ"):
        raise ValueError("Expected an ArcticC Multiboot2 image and a UEFI bootloader.")
    config = (b"timeout: 0\nserial: yes\nverbose: yes\n\n"
              b"/ArcticC OS - Project disk\n"
              b"    protocol: multiboot2\n"
              b"    path: boot():/EFI/BOOT/ARCTICC.BIN\n"
              b"    resolution: 1024x768x32\n")
    output.mkdir()
    path = output / "arcticc-project.raw"
    disk_image(path, b"ARCTICC OS ", 0x41524354, loader, boot_files=(
        (b"LIMINE~1CON", config, "limine.conf"), (b"ARCTICC BIN", kernel, None)),
        partition_end=PROJECT_ESP_END, project_disk=True)
    return path


def build_trial_payload(kernel, active):
    size = len(kernel)
    if not AB_RELEASE_MIN_BYTES <= size <= AB_RELEASE_MAX_BYTES or kernel == active:
        raise ValueError("The A/B trial requires a distinct kernel between 4 KiB and 8 MiB.")
    header_limit = min(MULTIBOOT2_SEARCH_BYTES, size)
    for offset in range(0, header_limit - 15, 8):
        magic, architecture, length, checksum = unpack_from("<IIII", kernel, offset)
        if (magic == MULTIBOOT2_MAGIC and architecture == 0 and length >= 24 and not length % 8 and
                offset + length <= header_limit and (magic + architecture + length + checksum) % (1 << 32) == 0 and
                unpack_from("<HHI", kernel, offset + length - 8) == (0, 0, 8)):
            break
    else:
        raise ValueError("The A/B trial has no valid x86 Multiboot2 header.")

    descriptor = bytearray(SECTOR)
    pack_into("<16sIII32s", descriptor, 0, AB_RELEASE_MAGIC, size, size ^ 0xFFFFFFFF, crc32(kernel),
              hashlib.sha256(kernel).digest())
    pack_into("<I", descriptor, 60, crc32(descriptor[:60]))
    return descriptor + kernel + bytes(-size % SECTOR)


def build(kernel, loader, installer, output, export_payload=False, installer_menu=False, *, ab=None, ab_trial=None):
    if not kernel or b"\xd6\x50\x52\xe8" not in kernel[:32768]:
        raise ValueError("Expected an ArcticC Multiboot2 image.")
    if not loader.startswith(b"MZ") or not installer.startswith(b"MZ"):
        raise ValueError("Expected an EFI bootloader and installer.")
    if ab_trial is not None and (ab is None or not installer_menu):
        raise ValueError("The A/B trial requires the interactive A/B installer.")
    trial = build_trial_payload(ab_trial, kernel) if ab_trial is not None else None
    config = (b"timeout: 0\nserial: yes\nverbose: yes\n\n"
              b"/ArcticC OS - Installed virtual disk\n"
              b"    protocol: multiboot2\n"
              b"    path: boot():/EFI/BOOT/ARCTICC.BIN\n"
              b"    resolution: 1024x768x32\n")
    payload_magic = PAYLOAD_MAGIC
    system_loader = loader
    partition_end = BACKUP_START
    root_files = ()
    efi_directories = ()
    boot_files = ((b"LIMINE~1CON", config, "limine.conf"), (b"ARCTICC BIN", kernel, None))
    if ab is not None:
        manager, watchdog_a, watchdog_b = ab
        if not installer_menu or not all(application.startswith(b"MZ") for application in ab):
            raise ValueError("The installed watchdog requires the interactive installer and three EFI applications.")
        config_a = (config.replace(b"Installed virtual disk", b"Stable slot A")
                    .replace(b"ARCTICC.BIN", b"SLOTA.BIN") + b"    cmdline: arcticc.ab=A\n")
        config_b = (config.replace(b"Installed virtual disk", b"Trial slot B")
                    .replace(b"ARCTICC.BIN", b"SLOTB.BIN") + b"    cmdline: arcticc.ab=B\n")
        state = bytearray(SECTOR)
        pack_into("<16sII", state, 0, b"ARCTICC AB V1", 0, 0xFFFFFFFF)
        pack_into("<I", state, 24, crc32(state[:24]))
        payload_magic = AB_PAYLOAD_MAGIC
        system_loader = manager
        partition_end = PROJECT_ESP_END
        root_files = ((b"ABSTATE BIN", state, None),)
        efi_directories = (
            (b"ACTIVE     ", ((b"LIMINE  EFI", loader, None), (b"LIMINE~1CON", config_a, "limine.conf"))),
            (b"TRIAL      ", ((b"LIMINE  EFI", loader, None), (b"LIMINE~1CON", config_b, "limine.conf"))),
        )
        boot_files = ((b"SLOTA   EFI", watchdog_a, None), (b"SLOTA   BIN", kernel, None),
                      (b"SLOTB   EFI", watchdog_b, None))

    output.mkdir()
    target = output / "expected-sata.raw"
    live = output / "installer-usb.raw"
    prefix_size = disk_image(target, b"ARCTICC OS ", 0x41524354, system_loader,
                             root_files=root_files, boot_files=boot_files,
                             efi_directories=efi_directories, partition_end=partition_end)
    with target.open("rb") as stream:
        prefix = stream.read(prefix_size)
        stream.seek(BACKUP_START * SECTOR)
        payload = prefix + stream.read()
    footer = bytearray(SECTOR)
    pack_into("<32sQI", footer, 0, payload_magic, len(payload), crc32(payload))
    install = payload + footer
    usb_files = ((b"INSTALL IMG", install, None),)
    installer_name = "INSTALL"
    menu_title = "Pregled diska (samo branje)"
    if trial is not None:
        usb_files = ((b"ABINST  IMG", install, None), (b"ABTRIAL IMG", trial, None))
        installer_name = "WATCHAB"
        menu_title = "Preizkus A/B (najprej pregled)"
    if installer_menu:
        menu = ("timeout: 3\nremember_last_entry: no\ndefault_entry: 1\n\n"
                f"/ArcticC - {menu_title}\n"
                f"    protocol: efi\n    path: boot(1):/EFI/BOOT/{installer_name}.EFI\n").encode("ascii")
        short_name = installer_name.encode("ascii").ljust(8, b" ") + b"EFI"
        disk_image(live, b"ARCTICC USB", 0x41524355, loader, root_files=usb_files, boot_files=(
            (b"LIMINE~1CON", menu, "limine.conf"), (short_name, installer, None)))
    else:
        disk_image(live, b"ARCTICC USB", 0x41524355, installer, root_files=usb_files)
    outputs = [live, target]
    if export_payload:
        exports = (("ABINST.IMG", install), ("ABTRIAL.IMG", trial)) if trial is not None else (
            ("expected-install.img", install),)
        for name, contents in exports:
            reference = output / name
            with reference.open("xb") as stream:
                stream.write(contents)
            outputs.append(reference)

    for path in outputs:
        with path.open("rb") as stream:
            print(f"{hashlib.file_digest(stream, 'sha256').hexdigest()}  {path}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--loader", type=Path, required=True)
    media = parser.add_mutually_exclusive_group(required=True)
    media.add_argument("--installer", type=Path)
    media.add_argument("--project-disk", action="store_true", help="Build an internal UEFI/SATA disk with a 128 MiB project partition.")
    parser.add_argument("--installer-menu", action="store_true", help="Chainload the interactive installer through Limine.")
    parser.add_argument("--export-payload", action="store_true", help="Export exact copies of the installer payload files.")
    parser.add_argument("--ab-manager", type=Path, help="Install this A/B supervisor on the internal disk.")
    parser.add_argument("--ab-watchdog-a", type=Path, help="EFI wrapper for the confirmed version.")
    parser.add_argument("--ab-watchdog-b", type=Path, help="EFI wrapper for the candidate version.")
    parser.add_argument("--ab-trial", type=Path, help="Stage this trial kernel at install time through WATCHAB.EFI.")
    parser.add_argument("--output", type=Path, required=True, help="New directory for the image files.")
    args = parser.parse_args()
    ab = (args.ab_manager, args.ab_watchdog_a, args.ab_watchdog_b)
    if (any(ab) or args.ab_trial is not None) and (not all(ab) or not args.installer or not args.installer_menu):
        parser.error("The installed watchdog requires --ab-manager, --ab-watchdog-a, --ab-watchdog-b, "
                     "--installer and --installer-menu.")
    try:
        if args.project_disk:
            if args.export_payload or args.installer_menu:
                parser.error("--export-payload and --installer-menu require --installer.")
            path = build_project_disk(args.kernel.read_bytes(), args.loader.read_bytes(), args.output)
            with path.open("rb") as stream:
                print(f"{hashlib.file_digest(stream, 'sha256').hexdigest()}  {path}")
        else:
            build(args.kernel.read_bytes(), args.loader.read_bytes(), args.installer.read_bytes(),
                  args.output, args.export_payload, args.installer_menu,
                  ab=tuple(path.read_bytes() for path in ab) if all(ab) else None,
                  ab_trial=args.ab_trial.read_bytes() if args.ab_trial is not None else None)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
