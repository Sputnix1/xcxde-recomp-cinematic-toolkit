"""Checks a range of commits before it is pushed to the public fork: each commit's author and committer must be the
toolkit's public identity, and no private word may be in a commit message, a line the range adds, or a file name.

    python cinematic/tools/check_publish.py <range>        (for example 9f267d9..toolkit)

The private words (names, e-mail addresses) are in cinematic/private-words.txt, one per line, which git ignores
(cinematic/.gitignore), so they are never written into the public files themselves. Matching ignores case. A problem
is reported by commit and place, without the word. Exit 1 when there is any problem or the word file is missing.
"""
import subprocess
import sys
from pathlib import Path

PUBLIC = 'Sputnix1 <84085108+Sputnix1@users.noreply.github.com>'
WORDS = Path('cinematic') / 'private-words.txt'


def git(*args):
    return subprocess.run(['git', *args], check=True, capture_output=True, text=True, encoding='utf-8',
                          errors='replace').stdout


def found(text, words):
    low = text.lower()
    return any(w in low for w in words)


def main(argv):
    if len(argv) != 2:
        print(__doc__.strip())
        return 2
    top = Path(git('rev-parse', '--show-toplevel').strip())
    path = top / WORDS
    if not path.is_file():
        print(f'check_publish: {WORDS.as_posix()} is missing: one private word per line')
        return 1
    words = [w.strip().lower() for w in path.read_text(encoding='utf-8').splitlines() if w.strip()]
    problems = []
    for sha in git('rev-list', '--reverse', argv[1]).split():
        short = sha[:7]
        author, committer, message = git('show', '-s', '--format=%an <%ae>%x00%cn <%ce>%x00%B', sha).split('\x00', 2)
        if author != PUBLIC:
            problems.append(f'{short}: author is not {PUBLIC}')
        if committer != PUBLIC:
            problems.append(f'{short}: committer is not {PUBLIC}')
        if found(message, words):
            problems.append(f'{short}: a private word in the message')
        # The file names the commit touches (old and new names of a rename too), then each line it adds
        for name in git('show', '--format=', '--name-only', '--no-renames', sha).splitlines():
            if found(name, words):
                problems.append(f'{short}: a private word in a file name ({len(name)} characters)')
        current = None
        for line in git('show', '--format=', '--no-renames', '-U0', '--no-color', sha).splitlines():
            if line.startswith('+++ '):
                current = line[6:] if line.startswith('+++ b/') else line[4:]
            elif line.startswith('+') and found(line[1:], words):
                problems.append(f'{short}: a private word in an added line of {current}')
    for p in problems:
        print(p)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
