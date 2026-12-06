"""Apply one allowlisted UI copy change and bump the patch version."""

import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import stat
import tempfile
from xml.parsers import expat


@dataclass(frozen=True)
class Field:
    path: str
    element: str
    selector: dict[str, str]
    attribute: str


FIELDS = {
    "browser-placeholder": Field("ui/apps/brskalnik/brskalnik.arcticui", "TextBox",
                                 {"Name": "input", "Label": "Naslov"}, "Placeholder"),
    "wifi-placeholder": Field("ui/apps/wifi/wifi.arcticui", "TextBox",
                              {"Label": "Geslo", "Password": "true"}, "Placeholder"),
    "settings-tools": Field("ui/nadzorna-plosca.arcticui", "TextBlock",
                            {"Height": "20", "FontSize": "16", "Foreground": "#B2E2D4"}, "Text"),
}
SAFE_TEXT = re.compile(r"[A-Za-z0-9ČŠŽčšž][A-Za-z0-9ČŠŽčšž .,!?():/-]{0,47}")
VERSION_LINE = re.compile(rb"(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})(\r?\n)?")
START_TAG = re.compile(rb'''<[A-Za-z0-9_.:-]+(?:[^<>"']|"[^"]*"|'[^']*')*>''')
ATTRIBUTE = re.compile(rb'''\s+([A-Za-z0-9_.:-]+)\s*=\s*(?P<quote>["'])(?P<value>.*?)(?P=quote)''', re.DOTALL)
MAX_SOURCE_BYTES = 128 * 1024


class EditError(ValueError):
    pass


def validate_text(text):
    if not SAFE_TEXT.fullmatch(text) or text.endswith(" "):
        raise EditError("UI text must have 1–48 permitted characters and start with a letter or digit.")


def checkout_file(checkout, relative):
    path = checkout
    parts = Path(relative).parts
    for index, part in enumerate(parts):
        path /= part
        info = path.lstat()
        mode = stat.S_ISREG if index + 1 == len(parts) else stat.S_ISDIR
        if not mode(info.st_mode) or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise EditError(f"Expected a regular checkout path for {relative}.")
    return path


def read_bounded(path, limit):
    with path.open("rb") as stream:
        data = stream.read(limit + 1)
    if len(data) > limit:
        raise EditError(f"{path.name} exceeds the source size limit.")
    return data


def selected_value(data, field):
    locations = []
    parser = expat.ParserCreate(encoding="UTF-8")

    def forbid_doctype(*_):
        raise EditError("The UI XML must omit the document type declaration.")

    def start_element(name, values):
        if name == field.element and all(values.get(key) == value for key, value in field.selector.items()):
            locations.append((parser.CurrentByteIndex, values.get(field.attribute)))

    parser.StartDoctypeDeclHandler = forbid_doctype
    parser.StartElementHandler = start_element
    parser.Parse(data, True)
    if len(locations) != 1:
        raise EditError("The selected UI control must occur exactly once.")

    offset, parsed_value = locations[0]
    tag = START_TAG.match(data, offset)
    if tag is None:
        raise EditError("The selected UI control has an unsupported start tag.")
    attribute = field.attribute.encode("ascii")
    matches = [item for item in ATTRIBUTE.finditer(data, offset, tag.end()) if item.group(1) == attribute]
    if len(matches) != 1 or parsed_value is None:
        raise EditError("The selected UI attribute must occur exactly once.")
    start, end = matches[0].span("value")
    return start, end, parsed_value


def update_ui(data, field, before, after):
    start, end, value = selected_value(data, field)
    if value != before or data[start:end] != before.encode("utf-8"):
        raise EditError("The selected UI attribute no longer matches the expected text.")
    new_data = data[:start] + after.encode("utf-8") + data[end:]
    if selected_value(new_data, field)[2] != after:
        raise EditError("The updated UI attribute did not match the candidate.")
    return new_data


def next_version(data):
    match = VERSION_LINE.fullmatch(data)
    if match is None:
        raise EditError("VERSION must contain one canonical numeric version.")
    major, minor, patch = (int(part) for part in match.group(1, 2, 3))
    if major > 65535 or minor > 65535 or patch >= 65535:
        raise EditError("VERSION is out of range for a patch increment.")
    version = f"{major}.{minor}.{patch + 1}"
    return version, version.encode("ascii") + (match.group(4) or b"")


def stage(path, data, temporary_paths):
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".arcticc-ui-", delete=False) as stream:
        staged = Path(stream.name)
        temporary_paths.append(staged)
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())
    staged.chmod(stat.S_IMODE(path.stat().st_mode))
    return staged


def apply_candidate(checkout, field_name, before, after):
    validate_text(before)
    validate_text(after)
    if before == after:
        raise EditError("The candidate must change the UI text.")

    field = FIELDS[field_name]
    ui = checkout_file(checkout, field.path)
    version_path = checkout_file(checkout, "VERSION")
    initial_ui = read_bounded(ui, MAX_SOURCE_BYTES)
    initial_version = read_bounded(version_path, 64)
    new_ui = update_ui(initial_ui, field, before, after)
    version, new_version = next_version(initial_version)

    temporary_paths = []
    try:
        staged_ui = stage(ui, new_ui, temporary_paths)
        staged_version = stage(version_path, new_version, temporary_paths)
        rollback_ui = stage(ui, initial_ui, temporary_paths)
        if read_bounded(ui, MAX_SOURCE_BYTES) != initial_ui or read_bounded(version_path, 64) != initial_version:
            raise EditError("The checkout changed while staging the candidate.")
        os.replace(staged_ui, ui)
        try:
            os.replace(staged_version, version_path)
        except OSError:
            if read_bounded(ui, MAX_SOURCE_BYTES) == new_ui:
                os.replace(rollback_ui, ui)
            raise
    finally:
        for path in temporary_paths:
            path.unlink(missing_ok=True)

    return {"file": field.path, "field": field_name, "version": version}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--field", required=True, choices=FIELDS)
    parser.add_argument("--before", required=True)
    parser.add_argument("--after", required=True)
    args = parser.parse_args()
    checkout = Path(__file__).resolve().parents[1]
    if not (checkout / ".git").exists():
        parser.exit(1, "Expected the maintenance script inside a Git checkout.\n")
    try:
        result = apply_candidate(checkout, args.field, args.before, args.after)
    except (EditError, OSError, expat.ExpatError) as error:
        parser.exit(1, f"UI candidate refused: {error}\n")
    print(json.dumps(result, sort_keys=True))


if __name__ == "__main__":
    main()
