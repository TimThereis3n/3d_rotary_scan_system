"""Check platform dispatch without compilers, network or hardware."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(os.name == "posix" and shutil.which("bash"), "requires Linux bash")
class LinuxEntryTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="platform entry ")
        self.addCleanup(self.temporary.cleanup)
        self.repo = Path(self.temporary.name)
        entry = self.repo / "Linux-aarch64"
        entry.mkdir()
        self.entry = entry / "run.sh"
        shutil.copyfile(ROOT / "Linux-aarch64/run.sh", self.entry)
        legacy = self.repo / "3Drr-linux-arm64/scripts"
        legacy.mkdir(parents=True)
        self.legacy = legacy

    def run_entry(self, *arguments):
        return subprocess.run(["bash", str(self.entry), *arguments], text=True, capture_output=True)

    def test_help_and_unknown_command_do_not_execute(self):
        self.assertEqual(self.run_entry("--help").returncode, 0)
        self.assertEqual(self.run_entry("../unexpected").returncode, 2)
        self.assertEqual(self.run_entry("--check").returncode, 2)

    def test_check_does_not_run_script(self):
        marker = self.repo / "executed"
        script = self.legacy / "build-gui.sh"
        script.write_text('exit 37\n')
        result = self.run_entry("--check", "build-gui", str(marker))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(Path(result.stdout.strip()), script)
        self.assertFalse(marker.exists())

    def test_arguments_and_failure_code_are_preserved(self):
        script = self.legacy / "verify-gui.sh"
        script.write_text('printf "<%s>\\n" "$@"\nexit 23\n')
        result = self.run_entry("verify-gui", "target with space", "literal;value")
        self.assertEqual(result.returncode, 23)
        self.assertEqual(result.stdout, "<target with space>\n<literal;value>\n")

    def test_missing_implementation_stops(self):
        result = self.run_entry("build-scanners")
        self.assertEqual(result.returncode, 1)
        self.assertIn("Missing platform implementation", result.stderr)


if __name__ == "__main__":
    unittest.main()
