"""Extract only the firmware files required by the release tests."""

import argparse
from io import BytesIO
from pathlib import Path
import shutil
import tarfile


def deb_payload(path):
    with path.open("rb") as archive:
        if archive.read(8) != b"!<arch>\n":
            raise ValueError("An ar-format Debian package is required.")
        limit = path.stat().st_size
        while archive.tell() < limit:
            header = archive.read(60)
            if len(header) != 60 or header[-2:] != b"`\n":
                raise ValueError("Malformed Debian archive member.")
            size = int(header[48:58])
            if size < 0 or archive.tell() + size > limit:
                raise ValueError("Debian archive member exceeds the package size.")
            if header[:16].rstrip(b" /") == b"data.tar.xz":
                return BytesIO(archive.read(size))
            archive.seek(size + (size & 1), 1)
    raise ValueError("The Debian archive does not contain data.tar.xz.")


def copy_member(archive, member, destination):
    entry = archive.getmember(member)
    if not entry.isfile():
        raise ValueError(f"Expected a regular firmware file for {member}.")
    destination.parent.mkdir(exist_ok=True, parents=True)
    with archive.extractfile(entry) as source, destination.open("xb") as output:
        shutil.copyfileobj(source, output)
    print(f"Extracted {destination.name} ({entry.size} bytes).", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="directory containing verified limine.tar.gz and ovmf.deb")
    root = parser.parse_args().root
    with tarfile.open(root / "limine.tar.gz", "r:gz") as limine:
        copy_member(limine, "limine-binary/BOOTX64.EFI", root / "limine-binary/BOOTX64.EFI")
    with deb_payload(root / "ovmf.deb") as package, tarfile.open(fileobj=package, mode="r:xz") as ovmf:
        for name in ("OVMF_CODE.fd", "OVMF_VARS.fd"):
            member = f"usr/share/OVMF/{name}"
            copy_member(ovmf, f"./{member}", root / member)


if __name__ == "__main__":
    main()
