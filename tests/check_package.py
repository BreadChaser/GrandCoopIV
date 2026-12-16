"""Check the release archive against the intended files, including both server payloads."""
from pathlib import Path
import sys
from zipfile import ZipFile

expected = {
    "tools/first_person.py": Path("tools/first_person.py"),
    "docs/first-person.md": Path("docs/first-person.md"),
    "client/GrandCoopIV.asi": Path("dist/client/GrandCoopIV.asi"),
    "server-template/GrandCoopIV.Server.ini": Path("server-template/GrandCoopIV.Server.ini"),
}
for platform, suffix in (("linux", ""), ("windows", ".exe")):
    root = f"server/{platform}"
    binary = f"{root}/GrandCoopIV.Server{suffix}"
    expected[binary] = Path("dist", binary)
    expected[f"{root}/client/GrandCoopIV.asi"] = Path("dist/client/GrandCoopIV.asi")
    expected[f"{root}/client/GrandCoopIV.Client.dll"] = Path("dist/client/GrandCoopIV.Client.dll")
    expected[f"{root}/GrandCoopIV.Server.ini"] = Path("server-template/GrandCoopIV.Server.ini")
for role in ("client", "server"):
    for extension in ("sh", "bat", "ps1"):
        name = f"tools/setup-{role}.{extension}"
        expected[name] = Path(name)

with ZipFile(sys.argv[1]) as archive:
    files = [item.filename for item in archive.infolist() if not item.is_dir()]
    if sorted(files) != sorted(expected):
        sys.exit(f"Unexpected package contents or duplicate files: {set(files) ^ expected.keys()}")
    for name, source in expected.items():
        if not source.stat().st_size or archive.read(name) != source.read_bytes():
            sys.exit(f"Empty or mismatched release file: {name}")
print(f"Verified all {len(files)} release files")
