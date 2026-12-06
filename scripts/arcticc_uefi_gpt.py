"""Compute the expected disk regions for an ArcticC UEFI installation."""

from struct import pack_into
from zlib import crc32


SECTOR_BYTES = 512
TEMPLATE_BYTES = 64 * 1024 * 1024
ENTRY_TABLE_SECTORS = 32
BACKUP_SECTORS = ENTRY_TABLE_SECTORS + 1
HEADER_BYTES = 92


def relocate_gpt(prefix, backup, target_bytes):
    """Return the template prefix and backup GPT adapted to the target capacity."""
    if not TEMPLATE_BYTES <= target_bytes < 1 << 64 or target_bytes % SECTOR_BYTES:
        raise ValueError("Target capacity must be at least 64 MiB and sector-aligned.")
    if (len(prefix) < (2 + ENTRY_TABLE_SECTORS) * SECTOR_BYTES or len(prefix) % SECTOR_BYTES
            or len(prefix) > TEMPLATE_BYTES - BACKUP_SECTORS * SECTOR_BYTES
            or len(backup) != BACKUP_SECTORS * SECTOR_BYTES
            or prefix[450] != 0xEE or prefix[510:512] != b"\x55\xaa"
            or prefix[SECTOR_BYTES:SECTOR_BYTES + 8] != b"EFI PART"
            or backup[-SECTOR_BYTES:-SECTOR_BYTES + 8] != b"EFI PART"):
        raise ValueError("Expected the ArcticC template protective MBR, primary GPT and backup GPT.")

    last_lba = target_bytes // SECTOR_BYTES - 1
    backup_table_lba = last_lba - ENTRY_TABLE_SECTORS
    result_prefix = bytearray(prefix)
    result_backup = bytearray(backup)
    pack_into("<I", result_prefix, 458, min(last_lba, 0xFFFFFFFF))

    for data, offset, current_lba, other_lba, entries_lba in (
            (result_prefix, SECTOR_BYTES, 1, last_lba, 2),
            (result_backup, ENTRY_TABLE_SECTORS * SECTOR_BYTES, last_lba, 1, backup_table_lba)):
        pack_into("<I", data, offset + 16, 0)
        pack_into("<QQ", data, offset + 24, current_lba, other_lba)
        pack_into("<Q", data, offset + 48, backup_table_lba - 1)
        pack_into("<Q", data, offset + 72, entries_lba)
        pack_into("<I", data, offset + 16, crc32(data[offset:offset + HEADER_BYTES]))
    return bytes(result_prefix), bytes(result_backup)
