"""Every change the toolkit makes to XCX Recomp's own files is listed in cinematic/HOOKS.md, marked in the code, and still
there after a merge from upstream.

HOOKS.md names the upstream commit the toolkit sits on (a line `Upstream: <sha>`) and has one table row per change:
`| file | kind | call | why |`. kind is `hook` (a call into the toolkit: the line, or the comment above its block, says
`cinematic:`) or `pr` (a change meant for an upstream pull request, left unmarked). call is a piece of the changed code in
backticks that must stay in the file; `-` for a file whose change has no single line to name (a document).
A second table, `| file | marks |`, has how many `cinematic:` marks each hook file carries: a merge that drops one
block (and its mark) fails, even where the row's own call is still there.

Run from anywhere: python cinematic/tests/hooks_listed_test.py -v
"""
import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HOOKS = ROOT / 'cinematic' / 'HOOKS.md'
CODE = ('.c', '.h', '.cpp', '.py', '.inc')


def git(*args):
    return subprocess.run(['git', '-C', str(ROOT), *args], capture_output=True, text=True)


def read_hooks():
    text = HOOKS.read_text(encoding='utf-8')
    m = re.search(r'^Upstream: ([0-9a-f]{7,40})\s*$', text, re.M)
    rows = []
    for line in text.splitlines():
        cells = [c.strip() for c in line.strip().strip('|').split('|')]
        if len(cells) == 4 and cells[1] in ('hook', 'pr'):
            call = cells[2][1:-1] if cells[2].startswith('`') and cells[2].endswith('`') else None
            rows.append((cells[0].strip('`'), cells[1], call))
    return (m.group(1) if m else None), rows


def read_marks():
    """{file: marks} from the `| file | marks |` table."""
    marks = {}
    for line in HOOKS.read_text(encoding='utf-8').splitlines():
        cells = [c.strip() for c in line.strip().strip('|').split('|')]
        if len(cells) == 2 and cells[1].isdigit():
            marks[cells[0].strip('`')] = int(cells[1])
    return marks


class HooksListed(unittest.TestCase):
    def setUp(self):
        self.assertTrue(HOOKS.is_file(), 'cinematic/HOOKS.md is missing')
        self.base, self.rows = read_hooks()
        self.assertTrue(self.base, 'HOOKS.md has no "Upstream: <sha>" line')
        self.assertTrue(self.rows, 'HOOKS.md lists no change')

    def test_every_changed_upstream_file_is_listed(self):
        if git('cat-file', '-e', self.base + '^{commit}').returncode:
            self.skipTest(f'upstream commit {self.base} is not in this clone')
        changed = set(git('diff', '--name-only', self.base).stdout.split())
        changed |= set(git('ls-files', '--others', '--exclude-standard').stdout.split())
        changed = {p for p in changed if not p.startswith('cinematic/')}
        listed = {f for f, _, _ in self.rows}
        self.assertEqual(sorted(changed - listed), [], 'changed upstream files missing from HOOKS.md')
        self.assertEqual(sorted(listed - changed), [], 'files in HOOKS.md that no longer differ from upstream')

    def test_every_hook_file_is_marked(self):
        for f, kind, _ in self.rows:
            if kind == 'hook' and f.endswith(CODE):
                with self.subTest(file=f):
                    self.assertIn('cinematic:', (ROOT / f).read_text(encoding='utf-8'), f'{f} has no cinematic: mark')

    def test_mark_counts(self):
        marks = read_marks()
        files = sorted({f for f, kind, _ in self.rows if kind == 'hook' and f.endswith(CODE)})
        self.assertEqual(sorted(marks), files, 'the marks table must list each hook code file once')
        for f in files:
            with self.subTest(file=f):
                n = (ROOT / f).read_text(encoding='utf-8').count('cinematic:')
                self.assertEqual(n, marks[f], f'{f} has {n} cinematic: marks, HOOKS.md says {marks[f]}: a block was '
                                              'lost or added without updating the table')

    def test_hooks_still_there(self):
        for f, _, call in self.rows:
            if call:
                with self.subTest(file=f, call=call):
                    self.assertIn(call, (ROOT / f).read_text(encoding='utf-8'), f'{f} lost `{call}`')


if __name__ == '__main__':
    unittest.main()
