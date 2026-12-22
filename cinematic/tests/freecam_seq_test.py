"""cinematic/runtime/fc_*.c (all but fc_capture.c and fc_depth.c) through cinematic/tests/freecam_seq_check.c: the freecam sequencer model (curves, shots,
files, undo, player), without the game.

    python cinematic/tests/freecam_seq_test.py        (needs clang: XCX_CLANG=<path> or clang on PATH; it skips without one,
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
        # The platform layer the sequence files go through (runtime/platform), compiled apart: its headers warn on some
        # clang versions, so without -Werror (as tests/file_patch_test.py); linux.c's one SDL call gets a stand-in.
        plat = 'win32' if os.name == 'nt' else 'linux'
        libs = ['-lwinmm', '-lbcrypt'] if os.name == 'nt' else ['-lpthread', '-lm', '-ldl']
        stub_inc = []
        if os.name != 'nt':
            sdl = work / 'sdl'
            (sdl / 'SDL3').mkdir(parents=True, exist_ok=True)
            (sdl / 'SDL3' / 'SDL_clipboard.h').write_text('#include <stdbool.h>\nbool SDL_SetClipboardText(const char *text);\n')
            (sdl / 'sdl_stub.c').write_text(
                '#include <stdbool.h>\nbool SDL_SetClipboardText(const char *text) { (void)text; return 0; }\n'
                'void rt_mods_shutdown(void) {}\n')
            stub_inc = [f'-I{sdl}']
        for opt in opts:
            objs = []
            for src in [ROOT / 'runtime' / 'platform' / f'{plat}.c', ROOT / 'runtime' / 'platform' / 'common.c',
                        *([work / 'sdl' / 'sdl_stub.c'] if stub_inc else [])]:
                obj = work / (src.stem + '.o')
                subprocess.run([cc, *opt, '-std=gnu11', '-c', '-I', str(ROOT / 'runtime'), '-I',
                                str(ROOT / 'runtime' / 'platform'), *stub_inc, str(src), '-o', str(obj)], check=True)
                objs.append(str(obj))
            sources = [str(CIN / 'tests' / 'freecam_seq_check.c'), str(CIN / 'tests' / 'freecam_stub.c')]
            # fc_capture.c is the game side of smooth capture (threads, the replay, the present), and fc_depth.c the
            # replay's depth readback: not the model
            sources += sorted(str(p) for p in (CIN / 'runtime').glob('fc_*.c')
                              if p.name not in ('fc_capture.c', 'fc_depth.c'))
            subprocess.run([cc, *opt, '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'), '-I', str(CIN / 'runtime'), *sources,
                            *objs, '-o', str(exe), *libs], check=True)
            r = subprocess.run([str(exe)], capture_output=True, text=True, env={**os.environ, 'FC_TEST_DIR': str(work)})
            print(' '.join(opt), r.stdout.strip().splitlines()[-1] if r.stdout.strip() else '')
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == '__main__':
    unittest.main()
