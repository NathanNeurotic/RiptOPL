"""Language files are read by line number: entry N of lang_<Name>.lng is label N of lng/tmpl/_base.yml.
The updater replaces the ELF and leaves the LNG folder alone, so a .lng from an older build keeps being
read by newer ones. A label added in the middle (or removed) shifts every later line of those files:
Launchstation issue 394, where the Start menu showed "All Games List" as the All Games hint and the file
manager's "Copy" as "Cut". New labels go at the END of _base.yml; none is removed or moved.

Checked against every stable release tag that the checkout has (v1.0.0 onwards)."""
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
LABEL = re.compile(r'^(?:- |\s+)label:\s*(\S+)\s*$', re.M)


def git(*args):
    return subprocess.run(['git', '-C', str(root), *args], capture_output=True, text=True)


now = LABEL.findall((root / 'lng/tmpl/_base.yml').read_text(encoding='utf-8'))
assert len(now) == len(set(now)), 'duplicate label in _base.yml'

tags = [t for t in git('tag', '--list', 'v[0-9]*').stdout.split() if re.fullmatch(r'v\d+\.\d+\.\d+', t)]
if not tags:
    print('SKIP: no stable release tag in this checkout (shallow clone); label order not compared')
    sys.exit(0)
failures = []
for tag in tags:
    old = LABEL.findall(git('show', tag + ':lng/tmpl/_base.yml').stdout)
    if not old:
        failures.append('%s: could not read its _base.yml' % tag)
    elif now[:len(old)] != old:
        at = next((i for i, (a, b) in enumerate(zip(old, now)) if a != b), min(len(old), len(now)))
        failures.append('%s: label %d was %s and is now %s. Add new labels at the end of _base.yml only.' %
                        (tag, at, old[at] if at < len(old) else '(none)', now[at] if at < len(now) else '(removed)'))
if failures:
    print('\n'.join('FAIL: ' + f for f in failures))
    sys.exit(1)
print('PASS: %d labels; the label order of %s is kept' % (len(now), ', '.join(sorted(tags))))
