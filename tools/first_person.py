"""Check a local First Person Overhaul IV setup without loading any game code."""
import argparse
from pathlib import Path
import re
import struct
import tempfile


def game_version(exe):
    # VS_VERSION_INFO key, DWORD padding, then VS_FIXEDFILEINFO signature,
    # structure version and file version. Reject missing or ambiguous records.
    marker = "VS_VERSION_INFO\0".encode("utf-16le") + b"\0\0" + struct.pack("<II", 0xFEEF04BD, 0x10000)
    data = exe.read_bytes()
    if not data.startswith(b"MZ") or data.count(marker) != 1:
        raise ValueError("Cannot identify a unique GTAIV.exe file version")
    offset = data.index(marker) + len(marker)
    if offset + 8 > len(data):
        raise ValueError("Truncated GTAIV.exe file version")
    minor, major, revision, build = struct.unpack_from("<4H", data, offset)
    return f"{major}.{minor}.{build}.{revision}"


def configure(root, apply):
    version = game_version(root / "GTAIV.exe")
    if version != "1.2.0.59":
        raise ValueError(f"Unsupported GTAIV.exe {version}. Only CE 1.2.0.59 is targeted")
    plugins = root / "plugins"
    if (root / "FirstPersonCutscene.asi").exists():
        raise ValueError("Remove the root FirstPersonCutscene.asi before using plugins")
    ini = plugins / "FirstPersonCutscene.ini"
    for path in (root / "dinput8.dll", plugins / "GrandCoopIV.asi",
                 plugins / "FirstPersonCutscene.asi", ini):
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Missing or empty file {path}")
    if ini.is_symlink():
        raise ValueError("Refusing a linked INI")

    # Edit only the three values in the supplied INI. Preserve comments,
    # unknown settings, byte encoding and line endings.
    lines = ini.read_bytes().splitlines(keepends=True)
    desired = {b"togglekey": b"F3", b"startenabled": b"0", b"debugmode": b"0"}
    seen = set()
    general = False
    changed = False
    for i, line in enumerate(lines):
        if line.lstrip().startswith(b"["):
            general = line.strip().lower() == b"[general]"
        if not general:
            continue
        key = line.partition(b"=")[0].strip().lower()
        if key not in desired:
            continue
        match = re.fullmatch(rb"([^=]+=\s*)([^\s;]+)(\s*(?:;[^\r\n]*)?\s*)", line)
        if not match or key in seen:
            raise ValueError("Ambiguous [General] settings")
        seen.add(key)
        if match[2].upper() != desired[key]:
            print(f"Set {key.decode()} to {desired[key].decode()}")
            lines[i] = match[1] + desired[key] + match[3]
            changed = True
    if seen != desired.keys():
        raise ValueError("Expected the complete [General] settings from the upstream INI")
    if changed:
        if not apply:
            raise ValueError("Settings differ. Close GTA IV and rerun with --apply to change them")
        with tempfile.TemporaryDirectory(dir=plugins) as folder:
            staging = Path(folder) / ini.name
            staging.write_bytes(b"".join(lines))
            staging.replace(ini)
    print(f"CE {version} files and settings found. F3 toggles first person, F7 opens co-op.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game_dir", type=Path, help="Directory containing GTAIV.exe")
    parser.add_argument("--apply", action="store_true", help="Set F3, third-person start and debug off")
    args = parser.parse_args()
    try:
        configure(args.game_dir, args.apply)
    except (ValueError, OSError) as error:
        parser.exit(1, f"{error}\n")
