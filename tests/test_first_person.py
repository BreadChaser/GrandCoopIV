"""Run with python3 -B tests/test_first_person.py. Uses inert temporary files."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

TOOL = Path(__file__).resolve().parents[1] / "tools" / "first_person.py"


class SetupTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.plugins = self.root / "plugins"
        self.plugins.mkdir()
        self.exe = self.root / "GTAIV.exe"
        self.version(59)
        for path in (self.root / "dinput8.dll", self.plugins / "GrandCoopIV.asi",
                     self.plugins / "FirstPersonCutscene.asi"):
            path.write_bytes(b"placeholder")
        self.ini = self.plugins / "FirstPersonCutscene.ini"
        self.original = (b"[General]\r\nToggleKey = F7 ; default\r\nStartEnabled=1\r\n"
                         b"DebugMode=1\r\n[Controller]\r\nCameraCycle=1\r\n; \xff\r\n")
        self.ini.write_bytes(self.original)

    def version(self, revision):
        self.exe.write_bytes(b"MZxxxx" + "VS_VERSION_INFO\0".encode("utf-16le") +
                             struct.pack("<HIIII", 0, 0xFEEF04BD, 65536, 65538, revision))

    def check_tool(self, expected, *args):
        result = subprocess.run([sys.executable, TOOL, self.root, *args], capture_output=True)
        self.assertEqual(result.returncode, expected, result.stderr)
        self.assertNotIn(b"Traceback", result.stderr)

    def test_check_apply_and_repeat(self):
        self.check_tool(1)
        self.assertEqual(self.ini.read_bytes(), self.original)
        self.check_tool(0, "--apply")
        expected = self.original.replace(b"F7", b"F3").replace(b"Enabled=1", b"Enabled=0").replace(
            b"Mode=1", b"Mode=0")
        self.assertEqual(self.ini.read_bytes(), expected)
        self.check_tool(0)
        self.check_tool(0, "--apply")
        self.assertEqual(self.ini.read_bytes(), expected)

    def test_unsupported_and_unknown_builds(self):
        self.version(43)
        self.check_tool(1, "--apply")
        self.exe.write_bytes(b"MZ")
        self.check_tool(1, "--apply")
        self.assertEqual(self.ini.read_bytes(), self.original)

    def test_missing_or_duplicate_plugin(self):
        plugin = self.plugins / "FirstPersonCutscene.asi"
        (self.root / plugin.name).write_bytes(b"duplicate")
        self.check_tool(1, "--apply")
        (self.root / plugin.name).unlink()
        plugin.unlink()
        self.check_tool(1, "--apply")
        self.assertEqual(self.ini.read_bytes(), self.original)

    def test_invalid_settings(self):
        for data in (self.original.replace(b"DebugMode", b"Missing"),
                     self.original.replace(b"[General]", b"[General]\ntogglekey=F6")):
            self.ini.write_bytes(data)
            self.check_tool(1, "--apply")
            self.assertEqual(self.ini.read_bytes(), data)


if __name__ == "__main__":
    unittest.main()
