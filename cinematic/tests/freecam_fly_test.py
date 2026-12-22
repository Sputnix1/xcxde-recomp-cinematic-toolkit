"""cinematic/runtime/freecam_fly.h through cinematic/tests/freecam_fly_check.c: the freecam's pose maths, flight, keyboard gate and frame
step rule, without the game.

    python cinematic/tests/freecam_fly_test.py        (needs clang: XCX_CLANG=<path> or clang on PATH; it skips without one,
                                             unless XCX_REQUIRE_CLANG=1 makes that a failure)
"""
import os
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CIN = ROOT / 'cinematic'


def clang():
    found = shutil.which(os.environ.get('XCX_CLANG', '')) or os.environ.get('XCX_CLANG') or shutil.which('clang') or \
        ('C:/msys64/ucrt64/bin/clang.exe' if os.name == 'nt' else None)
    return found if found and Path(found).is_file() else None


class FreecamFly(unittest.TestCase):
    def test_check(self):
        cc = clang()
        if not cc:
            if os.environ.get('XCX_REQUIRE_CLANG'):
                self.fail('no clang (XCX_CLANG)')
            self.skipTest('no clang')
        work = ROOT / 'build' / 'test' / 'freecam_fly'
        work.mkdir(parents=True, exist_ok=True)
        exe = work / ('freecam_fly_check.exe' if os.name == 'nt' else 'freecam_fly_check')
        for opt in ('-O0', '-O2'):
            subprocess.run([cc, opt, '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'), '-I', str(CIN / 'runtime'),
                            str(CIN / 'tests' / 'freecam_fly_check.c'), '-o', str(exe), '-lm'], check=True)
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            print(opt, r.stdout.strip().splitlines()[-1] if r.stdout.strip() else '')
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == '__main__':
    unittest.main()
