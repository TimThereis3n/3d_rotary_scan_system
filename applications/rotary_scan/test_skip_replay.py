"""Exercise explicit skip markers through the real replay producer, without devices."""
from pathlib import Path
import subprocess
import sys
import tempfile

exe = Path(sys.argv[1]).resolve()
names = ['Black.bmp', 'White.bmp'] + [f'GC{i}.bmp' for i in range(1, 6)] + [
    f'GC{i}_inv.bmp' for i in range(1, 6)] + [f'PS{i}.bmp' for i in range(1, 5)]
with tempfile.TemporaryDirectory(prefix='skip-replay-', dir=exe.parent.parent) as temp:
    root = Path(temp)
    source = root / 'source'
    available = {1, 14, 16, 24}
    for group in range(1, 25):
        folder = source / f'group_{group:03}'
        folder.mkdir(parents=True)
        if group in available:
            for name in names:
                (folder / name).write_bytes(f'producer fixture group={group} name={name}'.encode())
        else:
            (folder / 'capture.skipped').write_text(
                'structured_light_capture_skipped_v1\nCapture failed after 3 attempts\n')
    output = root / 'replay'
    output.mkdir()
    args = [str(exe), '--replay-producer', '--replay-input', str(source), '--input', str(output),
            '--groups', '24', '--pattern-set', 't16-gc5', '--replay-delay-ms', '0']
    result = subprocess.run(args, capture_output=True, encoding='utf-8', timeout=20)
    assert result.returncode == 0, result.stdout + result.stderr
    for group in range(1, 25):
        folder = output / f'group_{group:03}'
        assert folder.is_dir()
        if group in available:
            assert (folder / 'capture.ready').is_file()
            assert not (folder / 'capture.skipped').exists()
            assert (folder / 'PS4.bmp').read_bytes() == (source / folder.name / 'PS4.bmp').read_bytes()
        else:
            assert (folder / 'capture.skipped').is_file()
            assert not (folder / 'capture.ready').exists()
            assert not list(folder.glob('*.bmp'))
    assert 'skipped group_015' in result.stdout
    print('24-group replay: explicit skips retained; original IDs and frame contents preserved; no hardware: PASS')
