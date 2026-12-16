#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisarules.py - edit rules (tools/lisa/lisaedit.py) from a changed copy of a file of Apple's source release:
# what turns a change made on a Lisa Workshop, or in an editor, into rules that hold only the new lines.
#
# Backstory (15 December 2026). The owner's Office System 3.2 (a Desktop Manager that installs Lisa Store's
# programs with no diskette) was written against the release's APDM/DESK in LisaEm and kept as the whole
# changed file, which, being mostly Apple's, may not be passed on. Aurora68's build takes changes as rules,
# so this writes the rules from the two files: each difference becomes an "at" (lines replaced or taken out)
# or an "after"/"before" (lines added beside one of Apple's), with the hash of Apple's lines it is placed by.
# The result is checked by applying it to the original and comparing with the changed file.
#
#   lisarules.py ORIGINAL CHANGED LISANAME [--title TEXT]
#       ORIGINAL is the release's file (.unix.txt), CHANGED the owner's copy (.unix.txt, the same form), LISANAME
#       the file's Lisa name (APDM/DESK.TEXT). The rules go to standard output.
import difflib
import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lisaedit  # noqa: E402


def rules(old, new):
    """[(how, line, count, hash, new lines)] turning the lines old into the lines new."""
    a = [line.rstrip() for line in old]
    b = [line.rstrip() for line in new]
    out = []
    for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes():
        if tag == 'equal':
            continue
        added = b[j1:j2]
        if tag in ('replace', 'delete'):
            out.append(('at', i1 + 1, i2 - i1, lisaedit.digest(a[i1:i2]), added))
        elif i1 > 0:
            out.append(('after', i1, 1, lisaedit.digest(a[i1 - 1:i1]), added))
        else:
            out.append(('before', 1, 1, lisaedit.digest(a[0:1]), added))
    return out


def apply(old, found):
    """The lines old with the rules applied (from the bottom up, as lisaedit does)."""
    lines = [line.rstrip() for line in old]
    for how, line, count, _, added in sorted(found, key=lambda rule: rule[1], reverse=True):
        if how == 'at':
            lines[line - 1:line - 1 + count] = added
        elif how == 'after':
            lines[line:line] = added
        else:
            lines[line - 1:line - 1] = added
    return lines


def main(argv):
    if len(argv) not in (4, 6) or (len(argv) == 6 and argv[4] != '--title'):
        sys.stderr.write('usage: lisarules.py ORIGINAL CHANGED LISANAME [--title TEXT]\n')
        return 2
    old = lisaedit.release_lines(argv[1])
    new = lisaedit.release_lines(argv[2])
    found = rules(old, new)
    if apply(old, found) != [line.rstrip() for line in new]:
        sys.stderr.write('lisarules: the rules do not give the changed file back\n')
        return 1
    own = {lisaedit.squeezed(line) for line in old if len(lisaedit.squeezed(line)) > lisaedit.OWN_LINE_FLOOR}
    for how, line, count, _, added in found:
        for text in added:
            if lisaedit.squeezed(text) in own:
                sys.stderr.write('lisarules: a new line is one of the file\'s own (the build refuses that): %s\n'
                                 % text.strip())
                return 1
    print('# SPDX-License-Identifier: MPL-2.0')
    print('#')
    print('# %s' % (argv[5] if len(argv) == 6 else 'rules made by tools/lisa/lisarules.py'))
    print('# Made by tools/lisa/lisarules.py from the changed file: not to be edited by hand.')
    print()
    print('file %s' % argv[3].upper())
    for how, line, count, digest, added in found:
        print()
        print('%s %d %d %s' % (how, line, count, digest))
        for text in added:
            print('| ' + text if text else '|')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
