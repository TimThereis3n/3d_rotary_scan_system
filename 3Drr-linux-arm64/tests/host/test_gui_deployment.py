"""Exercise deployment layout and failure handling without SSH or ARM hardware."""
import os
import shlex
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ARM64_ROOT = Path(__file__).resolve().parents[2]
GUI_BINARIES = (
    "reconstruction_gui", "mobile_connection_test", "host_progress_test", "point_cloud_formats_test", "cloud_cleanup_test", "manual_alignment_test", "point_cloud_preview_test", "mesh_processing_test", "task_paths_test",
    "camera_parameters_test", "hardware_protocol_test", "hardware_controls_test",
    "dlp_read_timing_test",
)
BACKENDS = {
    "reconstruction/ICP_reconstruction": "reconstruction_cpp",
    "static_scan/static_scan": "static_scan",
    "t16_capture/capture_once": "PST16_CyclicGC/cpp",
    "rotary_scan/rotary_scan": "rotary_scan",
    "rotary_scan/online_scan": "rotary_scan",
}


@unittest.skipUnless(os.name == "posix" and shutil.which("rsync"), "requires Linux and rsync")
class GuiDeploymentTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="3drr-deployment-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.work = self.root / "work"
        self.target_home = self.root / "target home"
        self.app = self.target_home / "3drr-arm64-validation/gui"
        self.tools = self.root / "tools"
        self.tools.mkdir()
        (self.target_home / "Desktop").mkdir(parents=True)
        self.env = dict(os.environ, THREEDRR_WORK_ROOT=str(self.work),
                        THREEDRR_JETSON_TARGET="mock-jetson",
                        MOCK_TARGET_HOME=str(self.target_home),
                        MOCK_CONTACTS=str(self.root / "contacts"),
                        MOCK_EXECUTIONS=str(self.root / "executions"),
                        MOCK_RSYNC=shutil.which("rsync"))
        self.env["XDG_DATA_HOME"] = str(self.target_home / ".local/share")
        self.env["XDG_CONFIG_HOME"] = str(self.target_home / ".config")
        self.env["PATH"] = str(self.tools) + os.pathsep + os.environ["PATH"]
        # Only the transport and target's architecture/loader are simulated.
        # rsync itself performs the real copies into an isolated local directory.
        helper = self.tools / "mock_tool.py"
        helper.write_text("""#!/usr/bin/env python3
import os, sys
from pathlib import Path
name = Path(sys.argv[0]).name
args = sys.argv[1:]
if name == 'ssh':
    with open(os.environ['MOCK_CONTACTS'], 'a') as log:
        log.write('ssh\\n')
    assert args[:3] == ['-o', 'BatchMode=yes', 'mock-jetson'], args
    args = args[3:]
    os.environ['HOME'] = os.environ['MOCK_TARGET_HOME']
    os.execvp('bash', ['bash', '-c', args[0]] if len(args) == 1 else args)
elif name == 'rsync':
    assert args[-1].startswith('mock-jetson:'), args
    args[-1] = args[-1].split(':', 1)[1]
    os.execv(os.environ['MOCK_RSYNC'], ['rsync'] + args)
elif name == 'aarch64-linux-gnu-readelf':
    print('Machine: ' + os.environ.get('MOCK_MACHINE', 'AArch64'))
elif name == 'uname':
    print('aarch64')
elif name == 'ldd':
    if Path(args[0]).name == os.environ.get('MOCK_MISSING_LIBRARY'):
        print('libmissing.so => not found')
    else:
        print('libtest.so => /mock/libtest.so')
else:
    raise SystemExit('Unexpected command: ' + name)
""", encoding="utf-8")
        helper.chmod(0o755)
        for name in ("ssh", "rsync", "aarch64-linux-gnu-readelf", "uname", "ldd"):
            (self.tools / name).symlink_to(helper)
        for binary in GUI_BINARIES:
            self.executable(self.work / "build/reconstruction_gui" / binary)
        for relative in BACKENDS:
            self.executable(self.work / "build" / relative)
        for relative in ("lib/libQt6Core.so.6", "plugins/platforms/libqxcb.so",
                         "plugins/platforms/libqoffscreen.so", "lib/libQt6Network.so.6"):
            self.file(self.work / "stage/qt65-arm64" / relative)
        for relative in ("scan_service.py", "geometry.py", "ai_assistant.py", "knowledge_base.py", "qr_vendor/qrcode/__init__.py"):
            self.file(self.work / "build/reconstruction_gui/mobile_service" / relative)
        self.file(self.work / "stage/cypress/lib/libcyusbserial.so.1.0.0")

    def file(self, path, text="fixture\n"):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def executable(self, path):
        self.file(path, '#!/bin/sh\nprintf "%s\\n" "${0##*/}" >> "$MOCK_EXECUTIONS"\n')
        path.chmod(0o755)

    def run_script(self, name, *arguments):
        return subprocess.run(["bash", str(ARM64_ROOT / "scripts" / name), *arguments],
                              env=self.env, text=True, capture_output=True, timeout=30)

    def deploy(self):
        result = self.run_script("deploy-gui.sh")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_deploy_layout_and_verify(self):
        self.deploy()
        artwork = ARM64_ROOT.parent / "applications/reconstruction_gui/GUI.png"
        installed_icon = self.target_home / ".local/share/icons/hicolor/512x512/apps/org.3drr.Scanner.png"
        self.assertEqual(installed_icon.read_bytes(), artwork.read_bytes())
        launcher = self.target_home / ".local/share/applications/org.3drr.Scanner.desktop"
        desktop_launcher = self.target_home / "Desktop/org.3drr.Scanner.desktop"
        self.assertEqual(launcher.read_bytes(), desktop_launcher.read_bytes())
        entries = dict(line.split("=", 1) for line in launcher.read_text().splitlines() if "=" in line)
        self.assertEqual(entries["Icon"], "org.3drr.Scanner")
        self.assertEqual(shlex.split(entries["Exec"]), [str(self.app / "run-gui.sh")])
        self.assertTrue(os.access(desktop_launcher, os.X_OK))
        self.assertTrue((self.app / "applications/reconstruction_gui").is_dir())
        for relative, application in BACKENDS.items():
            deployed = self.app / "applications" / application / "build" / Path(relative).name
            self.assertTrue(os.access(deployed, os.X_OK), str(deployed))
        # The online launcher's four-parent root lookup must resolve to the bundle.
        online = self.app / "applications/rotary_scan/build/online_scan"
        self.assertEqual(online.parents[3], self.app)
        result = self.run_script("verify-gui.sh")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        executed = (self.root / "executions").read_text().splitlines()
        self.assertEqual(executed, list(GUI_BINARIES[1:]))

    def test_missing_backend_fails_before_ssh(self):
        (self.work / "build/rotary_scan/online_scan").unlink()
        self.assertNotEqual(self.run_script("deploy-gui.sh").returncode, 0)
        self.assertFalse((self.root / "contacts").exists())

    def test_gui_only_preserves_native_backends_and_runtime(self):
        self.deploy()
        preserved = {}
        for relative, application in BACKENDS.items():
            path = self.app / "applications" / application / "build" / Path(relative).name
            self.file(path, "native CUDA or capture backend\n")
            preserved[path] = path.read_bytes()
            (self.work / "build" / relative).unlink()
        runtime = self.app / "lib/libQt6Core.so.6"
        self.file(runtime, "repaired private runtime\n")
        preserved[runtime] = runtime.read_bytes()
        self.file(self.work / "build/reconstruction_gui/reconstruction_gui", "new GUI\n")
        result = self.run_script("deploy-gui.sh", "--gui-only")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.app / "reconstruction_gui").read_text(), "new GUI\n")
        for path, contents in preserved.items():
            self.assertEqual(path.read_bytes(), contents, str(path))

    def test_wrong_architecture_fails_before_ssh(self):
        self.env["MOCK_MACHINE"] = "Advanced Micro Devices X86-64"
        self.assertNotEqual(self.run_script("deploy-gui.sh").returncode, 0)
        self.assertFalse((self.root / "contacts").exists())

    def test_missing_gui_test_fails_before_ssh(self):
        (self.work / "build/reconstruction_gui/hardware_controls_test").unlink()
        self.assertNotEqual(self.run_script("deploy-gui.sh").returncode, 0)
        self.assertFalse((self.root / "contacts").exists())

    def test_missing_cloud_cleanup_test_fails_before_ssh(self):
        (self.work / "build/reconstruction_gui/cloud_cleanup_test").unlink()
        self.assertNotEqual(self.run_script("deploy-gui.sh").returncode, 0)
        self.assertFalse((self.root / "contacts").exists())

    def test_verify_rejects_missing_backend_library(self):
        self.deploy()
        self.env["MOCK_MISSING_LIBRARY"] = "online_scan"
        result = self.run_script("verify-gui.sh")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Unresolved runtime dependency", result.stderr)
        self.assertFalse((self.root / "executions").exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
