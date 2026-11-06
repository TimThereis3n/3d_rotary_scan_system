"""Dry-run only: validate T16 pattern sets without opening camera or platform."""
from pathlib import Path
import subprocess
import sys
import tempfile

exe=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix='t16-motion-',dir=exe.parent.parent) as temp:
    root=Path(temp)/'not_created'
    for name,count in [('legacy18',18),('t16-gc4',14),('t16-gc5',16)]:
        result=subprocess.run([str(exe),'--dry-run','--pattern-set',name,'--output',str(root)],capture_output=True,encoding='utf-8',timeout=15)
        assert result.returncode==0,result.stdout+result.stderr
        assert f'frames/group={count}' in result.stdout
        poses=[line for line in result.stdout.splitlines() if line.startswith('[Schedule] group ')]
        assert len(poses)==24 and 'position=7' in poses[-1]
        expected=[90,105,75,75,90,105,105,90,75,75,90,105,105,90,75,75,90,105,105,90,75,75,90,105]
        assert [int(p.split('tilt=')[1].split()[0]) for p in poses]==expected
        if count!=18:
            frames=[p.split(' ',2)[2] for p in result.stdout.splitlines() if p.startswith('[Pattern] ')]
            assert len(frames)==count and frames[-4:]==[f'PS{i}.bmp' for i in range(1,5)]
            if count==16:assert frames[6]=='GC5.bmp' and frames[11]=='GC5_inv.bmp'
        assert not root.exists() and '[Init]' not in result.stdout
    for args in [['--pattern-set','bad'],['--pattern-set','t16-gc4','--frames','16'],['--frames','14'],['--pattern-set','t16-gc5','--mode','free']]:
        result=subprocess.run([str(exe),'--dry-run',*args],capture_output=True,timeout=15)
        assert result.returncode!=0
print('24-pose itinerary, 14/16/18 frames, mismatches rejected, no hardware or writes: PASS')
