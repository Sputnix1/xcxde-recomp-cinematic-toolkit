"""runtime/fc_*.c (all but fc_capture.c and fc_depth.c) through tests/freecam_seq_check.c: the freecam sequencer model (curves, shots,
files, undo, player), without the game.

    python tests/freecam_seq_test.py        (needs clang: XCX_CLANG=<path> or clang on PATH; it skips without one,
                                             unless XCX_REQUIRE_CLANG=1 makes that a failure)
"""
import os
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def clang():
    found = shutil.which(os.environ.get('XCX_CLANG', '')) or os.environ.get('XCX_CLANG') or shutil.which('clang') or \
        ('C:/msys64/ucrt64/bin/clang.exe' if os.name == 'nt' else None)
    return found if found and Path(found).is_file() else None


class FreecamSeq(unittest.TestCase):
    def test_check(self):
        cc = clang()
        if not cc:
            if os.environ.get('XCX_REQUIRE_CLANG'):
                self.fail('no clang (XCX_CLANG)')
            self.skipTest('no clang')
        work = ROOT / 'build' / 'test' / 'freecam_seq'
        work.mkdir(parents=True, exist_ok=True)
        exe = work / ('freecam_seq_check.exe' if os.name == 'nt' else 'freecam_seq_check')
        # -O0, -O2, and a sanitizer build that catches memory errors the others only show as a crash some of the time
        # (POSIX clang only)
        opts = [['-O0'], ['-O2']] + ([] if os.name == 'nt' else [['-O1', '-g', '-fsanitize=address,undefined',
                                                                   '-fno-sanitize-recover=all']])
        for opt in opts:
            sources = [str(ROOT / 'tests' / 'freecam_seq_check.c'), str(ROOT / 'tests' / 'freecam_stub.c')]
            # fc_capture.c is the game side of smooth capture (threads, the replay, the present), and fc_depth.c the
            # replay's depth readback: not the model
            sources += sorted(str(p) for p in (ROOT / 'runtime').glob('fc_*.c')
                              if p.name not in ('fc_capture.c', 'fc_depth.c'))
            subprocess.run([cc, *opt, '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'), *sources,
                            '-o', str(exe), '-lm'], check=True)
            r = subprocess.run([str(exe)], capture_output=True, text=True, env={**os.environ, 'FC_TEST_DIR': str(work)})
            print(' '.join(opt), r.stdout.strip().splitlines()[-1] if r.stdout.strip() else '')
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == '__main__':
    unittest.main()
