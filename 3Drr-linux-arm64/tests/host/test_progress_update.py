"""Verify update boundaries, backups and rollback in an isolated directory."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('progress_update', Path(__file__).resolve().parents[2] / 'deploy/gui/install-progress-update.py')
update = importlib.util.module_from_spec(spec)
spec.loader.exec_module(update)


class ProgressUpdateTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.package = self.root / 'package'
        self.target = self.root / 'gui'
        for relative in ('run-gui.sh', 'qt.conf', 'lib/libQt6Core.so.6', 'reconstruction_gui', 'applications/reconstruction_cpp/build/ICP_reconstruction'):
            self.write(self.target / relative, b'protected-old')
        self.write(self.package / 'payload/reconstruction_gui', b'new-gui')
        self.write(self.package / 'payload/mobile_service/scan_service.py', b'new-service')
        self.write(self.package / 'payload/mobile_service/geometry.py', b'new-geometry')
        self.write(self.package / 'payload/mobile_service/ai_assistant.py', b'new-ai')
        self.manifest = {
            'format': 1,
            'files': {
                relative: update.checksum(self.package / 'payload' / relative)
                for relative in (
                    'reconstruction_gui',
                    'mobile_service/scan_service.py',
                    'mobile_service/geometry.py',
                    'mobile_service/ai_assistant.py',
                )
            },
        }
        self.save_manifest()

    def write(self, path, content):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)

    def save_manifest(self):
        (self.package / 'manifest.json').write_text(json.dumps(self.manifest), encoding='utf-8')

    def test_install_backs_up_and_preserves_backend(self):
        files = update.plan(self.package, self.target, None)
        backup = update.install(files, self.target)
        self.assertEqual((backup / 'gui/reconstruction_gui').read_bytes(), b'protected-old')
        self.assertEqual((self.target / 'reconstruction_gui').read_bytes(), b'new-gui')
        self.assertEqual((self.target / 'applications/reconstruction_cpp/build/ICP_reconstruction').read_bytes(), b'protected-old')
        self.assertEqual((self.target / 'qt.conf').read_bytes(), b'protected-old')

    def test_rejects_corruption_and_backend_or_traversal(self):
        (self.package / 'payload/reconstruction_gui').write_bytes(b'corrupt')
        with self.assertRaises(ValueError): update.plan(self.package, self.target, None)
        for relative in ('../escape_test', '/absolute_test', 'applications/reconstruction_cpp/build/ICP_reconstruction', 'config.json'):
            with self.subTest(relative=relative):
                self.manifest['files'] = {relative: '0' * 64}
                self.save_manifest()
                with self.assertRaises(ValueError): update.plan(self.package, self.target, None)

    def test_rollback_restores_changed_and_removes_new_file(self):
        files = update.plan(self.package, self.target, None)
        real_replace = update.replace_file
        def fail_second(source, destination):
            if source == self.package / 'payload/mobile_service/scan_service.py':
                raise OSError('synthetic disk failure')
            real_replace(source, destination)
        with patch.object(update, 'replace_file', side_effect=fail_second):
            with self.assertRaises(OSError): update.install(files, self.target)
        self.assertEqual((self.target / 'reconstruction_gui').read_bytes(), b'protected-old')
        self.assertFalse((self.target / 'mobile_service/scan_service.py').exists())

    def test_standalone_code_update_never_touches_identity(self):
        standalone = self.root / 'standalone/service'
        self.write(standalone / 'scan_service.py', b'old-service')
        self.write(standalone / 'geometry.py', b'old-geometry')
        identity = self.root / 'private-store/config.json'
        self.write(identity, b'private-identity-fixture')
        files = update.plan(self.package, self.target, standalone)
        update.install(files, self.target)
        self.assertEqual((standalone / 'scan_service.py').read_bytes(), b'new-service')
        self.assertEqual((standalone / 'geometry.py').read_bytes(), b'new-geometry')
        self.assertEqual((standalone / 'ai_assistant.py').read_bytes(), b'new-ai')
        self.assertEqual(identity.read_bytes(), b'private-identity-fixture')
