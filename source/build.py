"""Rebuild S5 Unlocker 3.1.1 camera files on macOS with Python 3 and Xcode command line tools."""
import subprocess
import sys
from pathlib import Path

PLUGINS = [('aria',8192,'ARIA'), ('bayer16',4096,'AREA14'), ('falseclr',64,'FALSECLR'),
           ('gyroflow',2,'GYROFLOW'), ('synchro',17,'SYNCHRO')]

if __name__ == '__main__':
    root = Path(__file__).resolve().parent
    def run(*args):
        subprocess.run([sys.executable,'-B',*args], cwd=root, check=True)
    run('v3/core/build_s5u_v11.py')
    out = root/'.build/v3/v11'
    for source, flags, name in PLUGINS:
        run('v3/plugins/pack_s5p.py', 'v3/plugins/'+source+'.c', '--name', source,
            '--flags', str(flags), '--out', str(out/(name+'.S5P')))
    print('Camera binaries in', out)
