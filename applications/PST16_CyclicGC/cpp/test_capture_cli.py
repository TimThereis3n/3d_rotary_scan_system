"""Offline checks only; every invocation exits before hardware initialization."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

EXECUTABLE = Path(sys.argv.pop(1)).resolve()


class CaptureCliTests(unittest.TestCase):
    def invoke(self, *args, expected=0):
        result = subprocess.run([str(EXECUTABLE), *map(str, args)],
                                capture_output=True, encoding='utf-8', timeout=15)
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        self.assertNotIn('[Init]', result.stdout)
        return result

    def test_help(self):
        self.assertIn('Line3 rising edge', self.invoke('--help').stdout)

    def test_plan_names_and_no_writes(self):
        with tempfile.TemporaryDirectory(prefix='pst16-cli-', dir=EXECUTABLE.parent.parent) as temp:
            output = Path(temp) / 'capture with spaces \u4e2d\u6587'
            result = self.invoke('--dry-run', '--no-wait', '--output', output,
                                 '--groups', 3, '--start-index', 2)
            self.assertFalse(output.exists())
            for index in (2, 3, 4):
                self.assertIn(str(output / f'group{index}'), result.stdout)
            frames = [line.split(' ', 2)[2] for line in result.stdout.splitlines()
                      if line.startswith('[Pattern] ')]
            self.assertEqual(frames, ['Black.bmp', 'White.bmp'] +
                             [f'GC{i}.bmp' for i in range(1, 5)] +
                             [f'GC{i}_inv.bmp' for i in range(1, 5)] +
                             [f'PS{i}.bmp' for i in range(1, 5)])

    def test_existing_group_accepted_in_dry_run(self):
        with tempfile.TemporaryDirectory(prefix='pst16-protect-', dir=EXECUTABLE.parent.parent) as temp:
            root = Path(temp)
            group = root / 'group1'
            group.mkdir()
            for name in ('18.bmp', 'Black.bmp', 'capture.ready'):
                (group / name).write_text(name)
            result = self.invoke('--dry-run', '--output', root, '--groups', 2)
            self.assertIn(str(group), result.stdout)
            for name in ('18.bmp', 'Black.bmp', 'capture.ready'):
                self.assertEqual((group / name).read_text(), name)
            self.assertFalse((root / 'group0').exists())

    def test_half_period_16_frame_plan(self):
        result = self.invoke('--dry-run', '--gray-bits', 5)
        self.assertIn('[Plan] frames=16', result.stdout)
        frames = [line.split(' ', 2)[2] for line in result.stdout.splitlines()
                  if line.startswith('[Pattern] ')]
        self.assertEqual(frames, ['Black.bmp', 'White.bmp'] +
                         [f'GC{i}.bmp' for i in range(1, 6)] +
                         [f'GC{i}_inv.bmp' for i in range(1, 6)] +
                         [f'PS{i}.bmp' for i in range(1, 5)])
        legacy = self.invoke('--dry-run', '--gray-bits', 5, '--frame-order', 'append')
        self.assertIn('[Pattern] 15 GC5.bmp', legacy.stdout)
        self.assertIn('[Pattern] 16 GC5_inv.bmp', legacy.stdout)

    def test_extra_pattern_path_checked(self):
        with tempfile.TemporaryDirectory(prefix='pst16-extra-', dir=EXECUTABLE.parent.parent) as temp:
            root = Path(temp)
            (root / 'group0/GC5.bmp').mkdir(parents=True)
            self.invoke('--dry-run', '--output', root)
            self.invoke('--dry-run', '--gray-bits', 5, '--output', root, expected=2)

    def test_reject_path_conflicts(self):
        with tempfile.TemporaryDirectory(prefix='pst16-conflict-', dir=EXECUTABLE.parent.parent) as temp:
            root = Path(temp)
            group = root / 'group0'
            group.write_text('preserve me')
            result = self.invoke('--dry-run', '--output', root, expected=2)
            self.assertIn('Group path is not a regular directory', result.stderr)
            self.assertEqual(group.read_text(), 'preserve me')
            self.invoke('--dry-run', '--output', root, '--start-index', 1)
            (root / 'group1/Black.bmp').mkdir(parents=True)
            result = self.invoke('--dry-run', '--output', root, '--start-index', 1, expected=2)
            self.assertIn('Cannot overwrite a non-regular capture file', result.stderr)

    def test_cancel_before_hardware(self):
        with tempfile.TemporaryDirectory(prefix='pst16-cancel-', dir=EXECUTABLE.parent.parent) as temp:
            root = Path(temp)
            (root / 'cancel').touch()
            self.invoke('--output', root / 'new', '--cancel-file', root / 'cancel', expected=130)
            self.assertFalse((root / 'new').exists())

    def test_invalid_arguments(self):
        for args in [('--groups', '0'), ('--start-index', '-1'), ('--groups', '2x'),
                     ('--groups', '2', '--start-index', '2147483646'),
                     ('--led-ma', '304'), ('--exposure-us', 'nan'), ('--width', '0'),
                     ('--gain', '-1'), ('--trigger-source', 'software'), ('--output',),
                     ('--gray-bits', '3'), ('--gray-bits', '6'), ('--gray-bits', '5x'),
                     ('--frame-order', 'invalid'),
                     ('--output', '--dry-run'), ('--cancel-file', '--dry-run'),
                     ('--unknown', '1')]:
            with self.subTest(args=args):
                self.invoke(*args, expected=2)


if __name__ == '__main__':
    unittest.main()
