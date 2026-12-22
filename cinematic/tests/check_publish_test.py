"""cinematic/tools/check_publish.py on scratch repositories: every commit of a range must be by the public identity, and
no private word (cinematic/private-words.txt) may be in a commit message, an added line or a file name.

    python cinematic/tests/check_publish_test.py
"""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / 'cinematic' / 'tools' / 'check_publish.py'
PUBLIC = 'Sputnix1 <84085108+Sputnix1@users.noreply.github.com>'


class CheckPublish(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self.tmp.name)
        self.git('init', '-q', '-b', 'main')
        self.commit('base.txt', 'base\n', 'Base commit.', author='Someone Else <else@example.org>')
        self.base = self.git('rev-parse', 'HEAD').strip()
        (self.repo / 'cinematic').mkdir()
        (self.repo / 'cinematic' / 'private-words.txt').write_text('Secretname\nhidden@example.net\n', encoding='utf-8')

    def tearDown(self):
        self.tmp.cleanup()

    def git(self, *args, env=None):
        return subprocess.run(['git', *args], cwd=self.repo, check=True, capture_output=True, text=True,
                              env={**os.environ, **(env or {})}).stdout

    def commit(self, name, text, message, author=PUBLIC, committer=None):
        path = self.repo / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')
        self.git('add', '--', name)
        def split(who):
            n, e = who.rsplit(' <', 1)
            return n, e.rstrip('>')
        an, ae = split(author)
        cn, ce = split(committer or author)
        self.git('commit', '-q', '-m', message, env={'GIT_AUTHOR_NAME': an, 'GIT_AUTHOR_EMAIL': ae,
                                                     'GIT_COMMITTER_NAME': cn, 'GIT_COMMITTER_EMAIL': ce})

    def check(self):
        r = subprocess.run([sys.executable, str(SCRIPT), f'{self.base}..HEAD'], cwd=self.repo, capture_output=True,
                           text=True)
        return r.returncode, r.stdout + r.stderr

    def test_clean(self):
        self.commit('a.c', 'int a;\n', 'Add a.')
        self.assertEqual(self.check(), (0, ''))

    def test_other_author(self):
        self.commit('a.c', 'int a;\n', 'Add a.', author='Me <hidden@example.net>', committer=PUBLIC)
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn('author', out)

    def test_other_committer(self):
        self.commit('a.c', 'int a;\n', 'Add a.', committer='Me <someone@example.com>')
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn('committer', out)

    def test_word_in_message(self):
        self.commit('a.c', 'int a;\n', 'Thanks to secretname for this.')   # matched without regard to case
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn('message', out)
        self.assertNotIn('ecretname', out)   # the report never repeats the private word

    def test_word_in_added_line(self):
        self.commit('a.c', '// mail hidden@example.net\n', 'Add a.')
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn('a.c', out)
        self.assertNotIn('hidden@', out)

    def test_word_on_a_line_starting_with_plus_plus(self):   # in the diff it reads "+++ ...", like a file header
        self.commit('a.txt', '++ hidden@example.net\n', 'Add a.')
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn('a.txt', out)

    def test_word_in_binary_file(self):   # a picture's metadata, say
        path = self.repo / 'p.png'
        path.write_bytes(b'\x89PNG\r\n\x1a\n\x00\x00author Secretname\x00\xff')
        self.git('add', 'p.png')
        n, e = PUBLIC.rsplit(' <', 1)
        e = e.rstrip('>')
        self.git('commit', '-q', '-m', 'Add a picture.', env={'GIT_AUTHOR_NAME': n, 'GIT_AUTHOR_EMAIL': e,
                                                             'GIT_COMMITTER_NAME': n, 'GIT_COMMITTER_EMAIL': e})
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn('p.png', out)

    def test_word_in_file_name(self):
        self.commit('notes/Secretname.md', 'x\n', 'Add notes.')
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn('file name', out)

    def test_words_file_missing(self):
        (self.repo / 'cinematic' / 'private-words.txt').unlink()
        self.commit('a.c', 'int a;\n', 'Add a.')
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn('private-words.txt is missing', out)


if __name__ == '__main__':
    unittest.main()
