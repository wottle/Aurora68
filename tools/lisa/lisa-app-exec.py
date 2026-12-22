#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisa-app-exec.py - reads an app's Workshop exec files for tools/lisa/lisa-app.sh, so its config need not repeat
# them (21 December 2026):
#
#   lisa-app-exec.py comp  SRC/PREFIX-COMP.TEXT PREFIX   the units in the order they are compiled
#   lisa-app-exec.py link  SRC/PREFIX-LINK.TEXT PREFIX   the units in link order
#   lisa-app-exec.py libs  SRC/PREFIX-LINK.TEXT PREFIX   the libraries the link names after them, in that order
#
# COMP holds lines "P{ascal Compile}PREFIX/UNIT.TEXT"; LINK holds "L{inker}PREFIX/MAIN.OBJ", then one object or
# library a line, ended by a comment line (the blank answer). The lines may end in CR (Lisa) or LF.
import re
import sys


def lines_of(path):
    return open(path, 'rb').read().decode('latin1').replace('\r', '\n').split('\n')


def compiled(lines, prefix):
    unit = re.compile(r'^P(\{ascal[^}]*\})?\s*%s/(\w+)\.TEXT\s*$' % re.escape(prefix), re.I)
    return [m.group(2) for m in (unit.match(l.strip()) for l in lines) if m]


def linked(lines, prefix):
    """(units, libraries) from the linker's input list."""
    start = next((i for i, l in enumerate(lines) if re.match(r'^L(\{inker\})?', l.strip())), None)
    if start is None:
        return [], []
    items = [re.sub(r'^L(\{inker\})?', '', lines[start].strip())]
    for line in lines[start + 1:]:
        line = line.strip()
        if not line or line.startswith('{'):
            break
        items.append(line)
    units, libs = [], []
    for item in items:
        m = re.match(r'^%s/(\w+)\.OBJ$' % re.escape(prefix), item, re.I)
        if m:
            units.append(m.group(1))
        elif item:
            libs.append(re.sub(r'\.OBJ$', '', item, flags=re.I).upper())
    return units, libs


def main(argv):
    if len(argv) != 4 or argv[1] not in ('comp', 'link', 'libs'):
        sys.stderr.write('usage: lisa-app-exec.py comp|link|libs FILE PREFIX\n')
        return 2
    lines = lines_of(argv[2])
    if argv[1] == 'comp':
        print(' '.join(compiled(lines, argv[3])))
    else:
        units, libs = linked(lines, argv[3])
        print(' '.join(units if argv[1] == 'link' else libs))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
