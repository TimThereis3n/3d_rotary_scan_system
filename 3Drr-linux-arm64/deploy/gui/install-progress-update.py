#!/usr/bin/env python3
"""Install a verified GUI-only update into an existing, idle Jetson bundle."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import shutil
import sys
import tempfile
import time


def checksum(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def within(root, relative):
    name = PurePosixPath(relative)
    if name.is_absolute() or not name.parts or '..' in name.parts or '\\' in relative:
        raise ValueError('Unsafe update path')
    result = root.joinpath(*name.parts)
    if result.is_symlink() or not result.resolve().is_relative_to(root.resolve()):
        raise ValueError('Update path escapes bundle or is a symlink')
    return result


def plan(package, target, standalone):
    manifest = json.loads((package / 'manifest.json').read_text(encoding='utf-8'))
    if manifest['format'] != 1 or not isinstance(manifest['files'], dict):
        raise ValueError('Unsupported update manifest')
    for required in ('run-gui.sh', 'qt.conf', 'lib/libQt6Core.so.6'):
        if not (target / required).is_file():
            raise ValueError('Existing Jetson GUI runtime is required')
    files = []
    for relative, expected in manifest['files'].items():
        # The package cannot update backends, configuration or identity stores.
        if '/' in relative:
            if not relative.startswith('mobile_service/') or not relative.endswith(('.py', '.txt', '.md')):
                raise ValueError('Unexpected service update file')
        elif relative != 'reconstruction_gui' and not relative.endswith('_test'):
            raise ValueError('Unexpected GUI update file')
        source = within(package / 'payload', relative)
        destination = within(target, relative)
        if not source.is_file() or checksum(source) != expected:
            raise ValueError('Update checksum mismatch: ' + relative)
        files.append((source, destination, Path('gui') / relative))
    if not any(destination == target / 'reconstruction_gui' for _, destination, _ in files):
        raise ValueError('GUI executable missing from update')
    if standalone is not None:
        if not (standalone / 'scan_service.py').is_file():
            raise ValueError('Standalone service path is not an existing installation')
        service_py = [
            (source, PurePosixPath(rel).name)
            for source, _, backup_rel in files
            for rel in (backup_rel.relative_to('gui').as_posix(),)
            if PurePosixPath(rel).parent == PurePosixPath('mobile_service') and rel.endswith('.py')
        ]
        if not any(name == 'scan_service.py' for _, name in service_py):
            raise ValueError('Service source is missing from manifest')
        for source, name in service_py:
            files.append((source, within(standalone, name), Path('standalone') / name))
    return files


def require_idle(target, standalone):
    blocked = {'reconstruction_gui', 'online_scan', 'rotary_scan', 'static_scan',
               'capture_once', 'ICP_reconstruction'}
    for process in Path('/proc').iterdir():
        if not process.name.isdigit() or int(process.name) == os.getpid():
            continue
        try:
            command = (process / 'comm').read_text().strip()
            args = (process / 'cmdline').read_bytes().split(b'\0')
        except FileNotFoundError:
            continue
        except PermissionError:
            raise RuntimeError('Cannot verify all processes; close scanning/service tasks and retry')
        if command in {name[:15] for name in blocked}:
            raise RuntimeError('Close GUI and scanning tasks before updating')
        for argument in args:
            text = os.fsdecode(argument)
            if text.endswith('scan_service.py'):
                script = Path(text)
                if not script.is_absolute():
                    script = (process / 'cwd').resolve(strict=True) / script
                script = script.resolve()
                if script.is_relative_to(target) or (standalone and script.is_relative_to(standalone)):
                    raise RuntimeError('Stop the publishing service before updating')


def replace_file(source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    descriptor, temporary = tempfile.mkstemp(prefix='.progress-update-', dir=destination.parent)
    os.close(descriptor)
    try:
        shutil.copy2(source, temporary)
        os.replace(temporary, destination)
    finally:
        Path(temporary).unlink(missing_ok=True)


def install(files, target):
    backup = target.parent / ('gui.backup-host-progress-' + time.strftime('%Y%m%d-%H%M%S'))
    backup.mkdir(mode=0o700)
    previous = []
    # Finish all backups before replacing any destination file.
    for source, destination, relative in files:
        saved = backup / relative if destination.exists() else None
        if saved:
            saved.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(destination, saved)
        previous.append((destination, saved))
    try:
        for source, destination, _ in files:
            replace_file(source, destination)
            if checksum(source) != checksum(destination):
                raise RuntimeError('Installed file checksum mismatch')
    except BaseException:
        for destination, saved in reversed(previous):
            if saved:
                replace_file(saved, destination)
            else:
                destination.unlink(missing_ok=True)
        raise
    return backup


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', type=Path, default=Path.home() / '3drr-arm64-validation/gui')
    parser.add_argument('--standalone-service', type=Path, help='Optional existing standalone service CODE directory, never its private store')
    parser.add_argument('--check', action='store_true', help='Verify package and idle state without changing files')
    args = parser.parse_args()
    if platform.machine() != 'aarch64' or os.geteuid() == 0:
        raise RuntimeError('Run as the regular GUI owner on the ARM64 Jetson; do not use sudo')
    package = Path(__file__).resolve().parent
    target = args.target.resolve(strict=True)
    standalone = args.standalone_service.resolve(strict=True) if args.standalone_service else None
    files = plan(package, target, standalone)
    require_idle(target, standalone)
    print('Verified', len(files), 'update files; CUDA, calibration and private identity are outside the update.')
    if args.check:
        return
    backup = install(files, target)
    print('Update installed. Backup:', backup)
    print('Open your existing GUI shortcut and enable local publishing when ready.')


if __name__ == '__main__':
    try:
        main()
    except Exception as error:
        print('Update stopped:', error, file=sys.stderr)
        sys.exit(1)
