#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisalib.py - plans the build of the Lisa's first system library, SYS1LIB, from the owner's copy of Apple's
# source release, for tools/lisa/lisa-syslib.sh (docs/28-lisa.md, section 38).
#
# Backstory (14 December 2026). The kernel, the low-level drivers and the Clock were built from source by then;
# everything that draws on the screen is in SYS1LIB (LisaGraf, the fonts, the windows, the menus, the alerts),
# and the screen's size is fixed in it, so the owner's wish for other screen sizes needs this library built.
# The release has lost the exec files that compiled and linked it. What it still has says enough: the link
# map of Apple's own build lists the 71 files in order ("Linkmaps and Misc. 3.0", LINKMAP-SYS1LIB), the exec
# file that assembled the assembly files gives each its segment (BUILD/MAKE/ASYS1LIB), and the installer's
# cut-down library gives the linker's map from the sources' segment names to the library's 23
# (APIN/LINK/SYSLIB). This reads those three from the owner's copy, so the lists themselves are not kept
# here, finds each source, puts the Pascal units in the order their USES clauses need, and writes the
# Workshop's orders. Nothing of Apple's text is in this file or goes into the repository.
#
#   lisalib.py prepare TOP OUT [--edits RULES]...
#       TOP is the release (the folder holding LISA_OS). Into OUT: files/ (each source needed, a .TEXT file
#       under its Lisa name), list.txt (for lisaput.py --list), plan.txt (a line for each step: "comp SOURCE
#       OBJECT", "assemb SOURCE OBJECT SEGMENT|-"), inputs.txt (the link's inputs in Apple's order) and
#       maps.txt (the linker's segment map, "FROM TO" lines)
#   lisalib.py script PLAN OUT.lsc [FIRST LAST]
#       a lisarun script that has the Workshop do the plan's steps (all, or the FIRST to the LAST) with the
#       release's BUILD/COMP and BUILD/ASSEMB, saving the screen after each
#   lisalib.py linkscript INPUTS MAPS OUT.lsc OUTPUT LISTING
#       a lisarun script that has the Workshop's Linker make the library OUTPUT from the inputs with the
#       segment map, as an intrinsic library (the dialogue is the one the release's exec file for the Toolkit's
#       library has), and write its link map to LISTING
#   lisalib.py sizes TOP OURS
#       compares the segments of our library and their sizes, as the Linker's listing gives them (OURS, a host
#       text file), with those in Apple's own listing of the same link in the release. Exit status 0 when
#       they are the same
#   lisalib.py filenumber DIRECTORY NAME
#       the number a library directory (an INTRINSIC.LIB) gives the library file NAME
#   lisalib.py installscript NUMBER DIRECTORY NEW LIBRARY NAME OUT.lsc
#       a lisarun script that has the Workshop's IUManager read DIRECTORY, take the library file LIBRARY as
#       file NUMBER in place of NAME, install it, put NAME back and write the directory NEW
#   lisalib.py fixmove OBJECT OUT
#       Apple's build ran a small program over LIBQD/LINES.OBJ after assembling it: the assembler takes MOVE
#       for an instruction, so the source names a routine MQVE and the name is put right in the object's
#       first 1,024 bytes afterwards. This does the same to a copy of the object
import os
import re
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lisaedit  # noqa: E402
import lisaobj  # noqa: E402
import lisasrc  # noqa: E402
import lisatext  # noqa: E402

# what each library's build reads from the release: the link map of Apple's build, the exec file that assembled
# its assembly files, and the file with the linker's segment map (SYS2LIB has none: its map is worked out from the
# objects and the link map, segment_maps_from_objects)
LIBRARIES = {
    'sys1lib': {
        'link_map': 'LISA_OS/Linkmaps and Misc. 3.0/linkmap-sys1lib.TEXT.unix.txt',
        'assemble': 'LISA_OS/BUILD/BUILD-MAKE-ASYS1LIB.TEXT.unix.txt',
        'segment_map': 'LISA_OS/APIN/APIN-LINK-SYSLIB.TEXT.unix.txt',
        # an input whose source has another name: the International unit's object is called INTRLIBP
        'source_names': {'LIBIN/INTRLIBP': 'LIBIN/INTRLIB'},
        # units the library's own use that are not part of it; compiled first, for their interfaces
        'outside': ('LIBOS/SYSCALL', 'LIBOS/PSYSCALL', 'LIBPL/UCLASCAL'),
        # the sources' segment names that the installer's map does not carry (its cut-down library leaves that
        # unit out): where its routines are in the link map of Apple's build
        'more_maps': (('UTMain', 'UT'), ('UTWrite', 'UT')),
        'compile_uses': False,
        'drop_ff': False,
    },
    'sys2lib': {
        'link_map': 'LISA_OS/Linkmaps and Misc. 3.0/linkmap-sys2lib.TEXT.unix.txt',
        'assemble': 'LISA_OS/BUILD/BUILD-MAKE-ASYS2LIB.TEXT.unix.txt',
        'segment_map': None,
        'outside': ('LIBOS/SYSCALL', 'LIBOS/PSYSCALL'),
        'source_names': {'LIBIN/INTRLIBP': 'LIBIN/INTRLIB'},
        'more_maps': (),
        'compile_uses': True,
        'drop_ff': True,
    },
}
LIB = LIBRARIES['sys1lib']
EXEC_FILES = ('BUILD/COMP', 'BUILD/ASSEMB')
CLEAR = '20'
# the object file block that says where each segment of a library is (in a directory: of every library)
SEG_LOCATION = 0x9C


class PlanError(Exception):
    pass


def read(path):
    with open(path, 'rb') as f:
        return f.read().decode('mac_roman')


def find_file(top, relative):
    """the release's file whatever the case of its folders' and its own name"""
    path = top
    for part in relative.split('/'):
        found = [n for n in os.listdir(path) if n.lower() == part.lower()]
        if not found:
            raise PlanError('%s is not in the release (looked for %s)' % (relative, part))
        path = os.path.join(path, found[0])
    return path


def link_inputs(top):
    names = []
    for line in read(find_file(top, LIB['link_map'])).splitlines():
        m = re.match(r'\s*Reading file:\s*(\S+)\.OBJ\s*$', line, re.I)
        if m and not m.group(1).startswith('-'):
            names.append(m.group(1).upper())
    if not names:
        raise PlanError('the link map names no input files')
    return names


def assemble_segments(top):
    segments = {}
    for line in read(find_file(top, LIB['assemble'])).splitlines():
        m = re.match(r'\s*\$SUBMIT\s+build/assemb\(\s*([^,)\s]+)\s*,\s*[^,)\s]*\s*,\s*(\w+)\s*\)', line, re.I)
        if m:
            segments[m.group(1).upper()] = m.group(2)
    return segments


def segment_maps(top):
    maps = []
    if LIB['segment_map'] is None:
        return maps
    for line in read(find_file(top, LIB['segment_map'])).splitlines():
        m = re.match(r'\s*\+m\s+(\S+)\s+(\S+)\s*$', line, re.I)
        if m:
            maps.append((m.group(1), m.group(2)))
    return maps + list(LIB['more_maps'])


def library_files(top):
    """{Lisa name without .TEXT: host path} for every file of the release's library folders"""
    libs = find_file(top, 'LISA_OS/LIBS')
    dirs = [os.path.join(libs, d) for d in sorted(os.listdir(libs)) if os.path.isdir(os.path.join(libs, d))]
    files = {}
    for name, path in lisasrc.release_files(dirs):
        if name.endswith('.TEXT'):
            files[name[:-len('.TEXT')]] = path
    return files


def path_name(text):
    """LIBQD/GRAFTYPES for 'libqd/GRAFTYPES.TEXT', 'libqd/Storage.obj' or 'libqd/Storage'"""
    name = text.strip().upper()
    for ending in ('.TEXT', '.OBJ'):
        if name.endswith(ending):
            name = name[:-len(ending)]
    return name


def includes(text):
    found = [path_name(m) for m in re.findall(r'(?:\{|\(\*)\$I\s+([^}\s*]+)', text, re.I)]
    found += [path_name(m) for m in re.findall(r'^\s*\.INCLUDE\s+(\S+)', text, re.I | re.M)]
    return found


def uses(text):
    return [path_name(m) for m in re.findall(r'(?:\{|\(\*)\$U\s+([^}\s*]+)', text, re.I)]


def is_assembly(text):
    return bool(re.search(r'^\s*\.(proc|func|def|seg)\b', text, re.I | re.M)) and \
        not re.search(r'^\s*(unit|program)\b', lisasrc.strip_comments(text), re.I | re.M)


def plan(top):
    files = library_files(top)
    inputs = link_inputs(top)
    segments = assemble_segments(top)
    needed = {}             # Lisa name -> host path, of every file to put on the ProFile
    steps = {}              # object name -> (kind, source name, [object names it needs])

    def take(name):
        if name not in files:
            raise PlanError('no source for %s in the release' % name)
        if name in needed:
            return read(files[name])
        needed[name] = files[name]
        text = read(files[name])
        for inc in includes(text):
            if inc in files:
                take(inc)
        return text

    def step(obj):
        source = LIB['source_names'].get(obj, obj)
        text = take(source)
        whole = text + ''.join(read(files[i]) for i in includes(text) if i in files)
        if is_assembly(text):
            steps[obj] = ('assemb', source, [])
        else:
            steps[obj] = ('comp', source, [u for u in uses(whole) if u != obj])

    for obj in list(LIB['outside']) + inputs:
        step(obj)
    # SYS2LIB's units use those of SYS1LIB, whose interfaces set compile-time variables the units test (fSymOK):
    # the cross compiler takes those only from a unit's own object, so each unit used is compiled first too
    extra = []
    while LIB['compile_uses']:
        wanted = [u for kind, source, needs in list(steps.values()) for u in needs
                  if u not in steps and LIB['source_names'].get(u, u) in files]
        if not wanted:
            break
        for u in wanted:
            if u not in steps:
                step(u)
                extra.append(u)
    # a unit that another names by a path of its own (the kernel's OBJECT/ for one of the outside units) is
    # compiled a second time under that name
    for kind, source, needs in list(steps.values()):
        for need in needs:
            same = [o for o in steps if o.split('/')[-1] == need.split('/')[-1]]
            if need not in steps and same:
                steps[need] = steps[same[0]]
    order, done = [], set()

    def visit(obj, trail=()):
        if obj in done or obj not in steps:
            return
        if obj in trail:
            raise PlanError('the units use each other in a circle: %s' % ' '.join(trail + (obj,)))
        for need in steps[obj][2]:
            visit(need, trail + (obj,))
        done.add(obj)
        order.append(obj)

    for obj in list(LIB['outside']) + extra + inputs:
        if steps[obj][0] == 'comp':
            visit(obj)
    lines = ['comp %s %s' % (steps[o][1], o) for o in order]
    for obj in inputs:
        if steps[obj][0] == 'assemb':
            lines.append('assemb %s %s %s' % (steps[obj][1], obj, segments.get(obj, '-')))
    return needed, lines, inputs


def prepare(top, out, edits):
    needed, lines, inputs = plan(top)
    for name in EXEC_FILES:
        needed[name] = find_file(top, 'LISA_OS/BUILD/%s.TEXT.unix.txt' % name.replace('/', '-'))
    edits = dict(edits)
    os.makedirs(os.path.join(out, 'files'), exist_ok=True)
    changed = 0
    with open(os.path.join(out, 'list.txt'), 'w') as listing:
        for name in sorted(needed):
            text = lisaedit.release_lines(needed[name])
            if LIB['drop_ff'] and text and text[-1] == '\u02c7':
                # a line holding only the byte $FF after the last end. (LIBTE/LCUT): the Workshop's compiler
                # stopped reading at end. and never saw it; the cross compiler reads on and stops at it
                text = text[:-1]
            full = name + '.TEXT'
            if full in edits:
                text = lisaedit.apply(full, text, edits.pop(full))
                changed += 1
            target = os.path.join(out, 'files', full.replace('/', '_'))
            with open(target, 'wb') as f:
                f.write(lisatext.to_lisa(text))
            listing.write('%s\t%s\n' % (full, target))
    if edits:
        raise lisaedit.EditError('no file for the rules for %s' % ', '.join(sorted(edits)))
    with open(os.path.join(out, 'plan.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    with open(os.path.join(out, 'inputs.txt'), 'w') as f:
        f.write('\n'.join(inputs) + '\n')
    with open(os.path.join(out, 'maps.txt'), 'w') as f:
        f.write(''.join('%s %s\n' % pair for pair in segment_maps(top)))
    comps = sum(1 for line in lines if line.startswith('comp'))
    print('lisalib: %d files prepared in %s%s; %d units to compile, %d files to assemble, %d inputs to link'
          % (len(needed), out, ', %d changed by our rules' % changed if changed else '', comps, len(lines) - comps,
             len(inputs)))


def script(plan_lines, first, last):
    out = ['# made by tools/lisa/lisalib.py script', 'busy 300', 'idle 5 900']
    for n, line in enumerate(plan_lines, 1):
        if n < first or n > last:
            continue
        kind, source, obj = line.split()[:3]
        out += ['log %s %s %s' % (kind, source, obj), 'type R', 'idle 3 300']
        if kind == 'comp':
            out.append('type <BUILD/COMP(%s,%s,INTRINSIC.LIB)\\n' % (source, obj))
        else:
            out.append('type <BUILD/ASSEMB(%s,%s)\\n' % (source, obj))
        out += ['idle 6 3600', 'shot ${OUT}/%02d-%s.pbm' % (n, obj.replace('/', '-')), 'key ' + CLEAR, 'idle 3 300']
    out += ['log Quit, Yes, Power_off', 'type Q', 'idle 3 300', 'type Y', 'idle 3 300', 'type P', 'off 300', 'end']
    return '\n'.join(out) + '\n'


def link_script(inputs, maps, output, listing):
    out = ['# made by tools/lisa/lisalib.py linkscript', 'busy 300', 'idle 5 900', 'log link %s' % output,
           'type L', 'idle 3 300', 'type ?\\n', 'idle 2 300', 'type +i\\n']
    out += ['type +M %s %s\\n' % pair for pair in maps]
    out += ['type \\n', 'idle 2 300']
    for name in inputs + ['IOSPASLIB']:
        out += ['type %s\\n' % name, 'idle 2 600']
    out += ['type \\n', 'idle 2 300', 'type %s\\n' % listing, 'idle 2 300', 'type %s\\n' % output, 'idle 8 3600',
            'shot ${OUT}/link.pbm', 'key ' + CLEAR, 'idle 3 300',
            'log Quit, Yes, Power_off', 'type Q', 'idle 3 300', 'type Y', 'idle 3 300', 'type P', 'off 300', 'end']
    return '\n'.join(out) + '\n'


def segment_sizes(text):
    """[(segment, size)] from a Linker listing's lines 'Linking segment: NAME ... size: N', in their order"""
    return [(m.group(1).upper(), int(m.group(2))) for m in
            re.finditer(r'Linking segment:\s*(\S+).*?size:\s*(\d+)', text.replace('\r', '\n'))]


def sizes(top, ours):
    a, b = segment_sizes(read(find_file(top, LIB['link_map']))), segment_sizes(ours)
    if not a:
        raise PlanError("Apple's link map names no segments")
    same = sorted(a) == sorted(b)
    print('lisalib: %d segments, %d bytes of code; Apple\'s link of this library: %d segments, %d bytes: %s'
          % (len(b), sum(n for _, n in b), len(a), sum(n for _, n in a),
             'each segment is the size of Apple\'s' if same else 'NOT the same'))
    if not same:
        theirs = dict(a)
        for name, size in b:
            if theirs.get(name) != size:
                print('  %-8s %6d  (Apple\'s: %s)' % (name, size, theirs.get(name, 'none')))
        for name in sorted(set(theirs) - set(n for n, _ in b)):
            print('  %-8s   none  (Apple\'s: %d)' % (name, theirs[name]))
    return 0 if same else 1


def file_number(directory, name):
    """a directory's file table is a run of names, each after a byte with its length, in the files' order"""
    names = [m.group(1) for m in re.finditer(rb'[\x05-\x20]([!-~]+\.OBJ) ?', directory)]
    wanted = name.upper().encode('latin-1')
    for n, found in enumerate(names, 1):
        if found.upper() == wanted or found.upper().endswith(b'-' + wanted):
            return n
    raise PlanError('the directory names no library file %s' % name)


def install_script(number, directory, new, library, name):
    change = ['type C', 'idle 3 300', 'type %d\\n' % number, 'idle 3 300']
    out = ['# made by tools/lisa/lisalib.py installscript', 'busy 300', 'idle 5 900', 'log IUManager',
           'type R', 'idle 3 300', 'type IUMANAGER\\n', 'idle 5 600', 'type %s\\n' % directory, 'idle 4 300',
           'type %s\\n' % new, 'idle 4 300']
    out += change + ['type %s\\n' % library, 'idle 4 300', 'type I', 'idle 3 300', 'type %d\\n' % number,
                     'idle 6 900', 'shot ${OUT}/install-1.pbm']
    out += change + ['type %s\\n' % name, 'idle 4 300', 'type L', 'idle 4 300', 'shot ${OUT}/install-2.pbm',
                     'type Q', 'idle 4 300', 'type Y', 'idle 6 600', 'shot ${OUT}/install-3.pbm',
                     'log Quit, Yes, Power_off', 'type Q', 'idle 3 300', 'type Y', 'idle 3 300', 'type P', 'off 300',
                     'end']
    return '\n'.join(out) + '\n'


def fixmove(data):
    head = data[:1024]
    if b'MQVE' not in head:
        raise PlanError('the object does not name MQVE in its first 1,024 bytes')
    return head.replace(b'MQVE', b'MOVE') + data[1024:]


def segment_maps_from_objects(top, objects):
    """the linker's segment map for a library whose release keeps none (SYS2LIB): each module of the objects is
    looked up in the link map of Apple's build, which says in which of the library's segments each routine went;
    a segment name of the sources goes where its modules went, when they all went to the same one (17 December
    2026: for SYS2LIB the 12 names of its 16 objects agree without exception)"""
    where = {}
    for line in read(find_file(top, LIB['link_map'])).splitlines():
        m = re.match(r'(\w+)\s*:\s*(\S+)\s+at\s+[0-9A-F]+\s*$', line)
        if m:
            where.setdefault(m.group(2).upper(), set()).add(m.group(1))
    went = {}
    for path in objects:
        with open(path, 'rb') as f:
            data = f.read()
        at = 0
        while at + 4 <= len(data):
            kind, size = data[at], int.from_bytes(data[at + 1:at + 4], 'big')
            if size < 4 or at + size > len(data):
                break
            if kind == 0x80 and size >= 20:
                module = data[at + 4:at + 12].decode('latin-1').strip().upper()
                segment = data[at + 12:at + 20].decode('latin-1').strip()
                went.setdefault(segment, set()).update(where.get(module, ()))
            at += size
    maps = []
    for segment in sorted(went):
        if len(went[segment]) > 1:
            raise PlanError('the modules of segment %s went to %s' % (segment, ', '.join(sorted(went[segment]))))
        if went[segment] and went[segment] != {segment}:
            maps.append((segment, went[segment].pop()))
    return maps


def segment_locations(data):
    """(offset of the first record, [28-byte records]) of the segment location block of a library or directory"""
    at = 0
    while at + 4 <= len(data):
        kind, size = data[at], int.from_bytes(data[at + 1:at + 4], 'big')
        if size < 4 or at + size > len(data):
            break
        if kind == SEG_LOCATION:
            count = int.from_bytes(data[at + 4:at + 6], 'big')
            return at + 6, [data[at + 6 + 28 * i:at + 34 + 28 * i] for i in range(count)]
        at += size
    raise PlanError('no segment location block')


def iu_install(directory, library):
    """the directory with the library's segments where the library says they are: what IUManager's Install
    changes (each segment's place in its file, its packed and its unpacked size), found by comparing the
    directory IUManager wrote for SYS1LIB with the one it read (17 December 2026)"""
    first, theirs = segment_locations(directory)
    out = bytearray(directory)
    for record in segment_locations(library)[1]:
        same = [n for n, t in enumerate(theirs) if t[:8] == record[:8] and t[18:20] == record[18:20]]
        if len(same) != 1:
            raise PlanError('the directory has no single entry for segment %s of file %d'
                            % (record[:8].decode('latin-1').strip(), int.from_bytes(record[18:20], 'big')))
        at = first + 28 * same[0] + 20
        out[at:at + 8] = record[20:28]
    return bytes(out)


def library_code(data, table):
    """{segment: (block offset, block size, address, code)} of a library file, packed code unpacked with table"""
    found, segment, at = {}, None, 0
    while at + 4 <= len(data):
        kind, size = data[at], int.from_bytes(data[at + 1:at + 4], 'big')
        if kind == 0 or size < 4 or at + size > len(data):
            break
        if kind == 0x80 and size >= 20:
            segment = data[at + 12:at + 20].decode('latin-1').strip()
        elif kind in (lisaobj.CODE, lisaobj.PACKED_CODE) and segment is not None:
            address = int.from_bytes(data[at + 4:at + 8], 'big')
            if kind == lisaobj.CODE:
                code = data[at + 8:at + size]
            else:
                if table is None:
                    raise PlanError('the code is packed: the unpacking table (SYSTEM.UNPACK) is needed')
                code = lisaobj.unpack(data[at + 12:at + size], int.from_bytes(data[at + 8:at + 12], 'big'), table)
            found[segment] = (at, size, address, code)
        at += size
    return found


def link_layout(text):
    """{segment: (address, vector entries, [(module, file, offset, size)])} from the cross linker's map"""
    out, current = {}, None
    for line in text.splitlines():
        m = re.match(r"segment '(\S+)' MMU \d+ \$([0-9A-F]+) \d+ bytes, (\d+) vector entries", line)
        if m:
            current = m.group(1)
            out[current] = (int(m.group(2), 16), int(m.group(3)), [])
            continue
        m = re.match(r'\s+module (\S+)\s+\$([0-9A-F]+)\s+(\d+)\s+(\S+)', line)
        if m and current:
            out[current][2].append((m.group(1), m.group(4), int(m.group(2), 16), int(m.group(3))))
    return out


def relocate(code, moves):
    """code with every IU trap (JSR, JMP, PEA, LEA with an address in another segment, as the Linker writes them)
    into a segment whose routines moved pointed at where they are now; moves is {segment address: function from
    the old address to the new}"""
    out = bytearray(code)
    at = 0
    while at + 4 <= len(out):
        word = int.from_bytes(out[at:at + 4], 'big')
        top = word >> 24
        if top in (0xA0, 0xA4, 0xAC):
            kind, address, half = word & 0xFF000000, word & 0xFFFFFF, False
        elif 0xA8 <= top <= 0xAB:
            register = (word - 0xA8000000) // 0x800000
            kind, address, half = 0xA8000000 + register * 0x800000, (word - 0xA8000000 - register * 0x800000) * 2, True
        else:
            at += 2
            continue
        base = address & ~0x1FFFF
        if base in moves:
            new = moves[base](address)
            out[at:at + 4] = (kind + (new // 2 if half else new)).to_bytes(4, 'big')
            at += 4
        else:
            at += 2
    return bytes(out)


def relink(theirs, table, plain, plain_map, colour, colour_map):
    """the library file theirs (the Office System's, packed), with what our rules change: each segment the rules
    leave as it was keeps Apple's code; one that our plain build makes byte for byte as Apple's takes the code of
    our build with the rules; one whose Apple code differs from our plain build (the release's source is a
    little older than the disks' library) keeps Apple's code with its calls into the segments whose routines
    moved pointed at their new places, which is accepted only if the same change turns our plain build's code
    into our colour build's exactly (17 December 2026, docs/28-lisa.md section 88)"""
    old, ours_plain, ours_colour = library_code(theirs, table), library_code(plain, None), library_code(colour, None)
    layout_plain, layout_colour = link_layout(plain_map), link_layout(colour_map)
    moves = {}
    for segment, (address, vector, modules) in layout_plain.items():
        if segment not in layout_colour:
            raise PlanError('segment %s is not in the colour build' % segment)
        new_modules = {(name, path): offset for name, path, offset, size in layout_colour[segment][2]}
        if [(n, p, o) for n, p, o, z in modules] == [(n, p, o) for n, p, o, z in layout_colour[segment][2]]:
            continue
        spans = [(offset, offset + size, new_modules[(name, path)]) for name, path, offset, size in modules
                 if (name, path) in new_modules]

        def move(target, address=address, vector=vector, spans=spans):
            offset = target - address - 8
            if offset < 4 * vector:
                return target           # an entry of the vector keeps its place
            for start, end, new in spans:
                if start <= offset < end:
                    return address + 8 + new + offset - start
            raise PlanError('a call to $%06X, in no routine of the segment at $%06X' % (target, address))
        moves[address] = move
    replace, report = {}, []
    for segment, (at, size, address, code) in old.items():
        plain_code, colour_code = ours_plain[segment][3], ours_colour[segment][3]
        if plain_code == colour_code:
            continue
        if code == plain_code:
            replace[segment] = colour_code
            report.append('%s from the colour build' % segment)
            continue
        if relocate(plain_code, moves) != colour_code:
            raise PlanError('segment %s: Apple\'s code is not that of our build, and the rules change more in it than '
                            'the places of the calls it makes' % segment)
        replace[segment] = relocate(code, moves)
        report.append('%s Apple\'s, its calls moved' % segment)
    # the file: theirs, block by block, with the replaced segments' code (unpacked) and their end blocks
    out, places, at, current = bytearray(), {}, 0, None
    while at + 4 <= len(theirs):
        kind, size = theirs[at], int.from_bytes(theirs[at + 1:at + 4], 'big')
        if size < 4:
            break
        block = theirs[at:at + size]
        if kind == 0x80 and size >= 20:
            current = theirs[at + 12:at + 20].decode('latin-1').strip()
        elif kind in (lisaobj.CODE, lisaobj.PACKED_CODE) and current is not None:
            places[current] = len(out)
            if current in replace:
                code = replace[current]
                block = bytes([lisaobj.CODE]) + (8 + len(code)).to_bytes(3, 'big') + theirs[at + 4:at + 8] + code
        elif kind == 0x81 and current in replace:
            block = theirs[at:at + 4] + len(replace[current]).to_bytes(4, 'big')
        out += block
        at += size
        if kind == 0:
            break
    out += bytes(-len(out) % 512)
    first, records = segment_locations(theirs)
    for n, record in enumerate(records):
        start = places[record[:8].decode('latin-1').strip()]
        kind, size = out[start], int.from_bytes(out[start + 1:start + 4], 'big')
        packed = size if kind == lisaobj.PACKED_CODE else 0
        unpacked = int.from_bytes(out[start + 8:start + 12], 'big') + 8 if kind == lisaobj.PACKED_CODE else size
        out[first + 28 * n + 20:first + 28 * n + 28] = (start.to_bytes(4, 'big') + packed.to_bytes(2, 'big') +
                                                       unpacked.to_bytes(2, 'big'))
    return bytes(out), report


def main(argv):
    global LIB
    if len(argv) >= 3 and argv[1] == '--library':
        if argv[2] not in LIBRARIES:
            print('lisalib: no library %s (%s)' % (argv[2], ', '.join(LIBRARIES)), file=sys.stderr)
            return 2
        LIB = LIBRARIES[argv[2]]
        argv = argv[:1] + argv[3:]
    try:
        if len(argv) >= 4 and argv[1] == 'prepare':
            args, edits = argv[4:], {}
            while args:
                if args[0] != '--edits' or len(args) < 2:
                    raise PlanError('prepare TOP OUT [--edits RULES]...')
                for name, rules in lisaedit.load(args[1]).items():
                    edits.setdefault(name, []).extend(rules)
                args = args[2:]
            prepare(argv[2], argv[3], edits)
            return 0
        if len(argv) in (4, 6) and argv[1] == 'script':
            with open(argv[2]) as f:
                lines = [line for line in f.read().splitlines() if line.strip() and not line.startswith('#')]
            first, last = (int(argv[4]), int(argv[5])) if len(argv) == 6 else (1, len(lines))
            with open(argv[3], 'w') as f:
                f.write(script(lines, first, last))
            return 0
        if len(argv) == 7 and argv[1] == 'linkscript':
            with open(argv[2]) as f:
                inputs = f.read().split()
            with open(argv[3]) as f:
                maps = [tuple(line.split()) for line in f.read().splitlines() if line.strip()]
            with open(argv[4], 'w') as f:
                f.write(link_script(inputs, maps, argv[5], argv[6]))
            return 0
        if len(argv) == 4 and argv[1] == 'sizes':
            return sizes(argv[2], read(argv[3]))
        if len(argv) == 4 and argv[1] == 'filenumber':
            with open(argv[2], 'rb') as f:
                print(file_number(f.read(), argv[3]))
            return 0
        if len(argv) == 8 and argv[1] == 'installscript':
            with open(argv[7], 'w') as f:
                f.write(install_script(int(argv[2]), argv[3], argv[4], argv[5], argv[6]))
            return 0
        if len(argv) >= 4 and argv[1] == 'segmaps':
            print(''.join('%s %s\n' % pair for pair in segment_maps_from_objects(argv[2], argv[3:])), end='')
            return 0
        if len(argv) == 9 and argv[1] == 'relink':
            files = []
            for path in argv[2:8]:
                with open(path, 'rb') as f:
                    files.append(f.read())
            theirs, table, plain, plain_map, colour, colour_map = files
            if table[:1] != bytes([lisaobj.PACK_TABLE]):
                raise PlanError('%s is not an unpacking table' % argv[3])
            data, report = relink(theirs, table[8:], plain, plain_map.decode('latin-1'), colour,
                                  colour_map.decode('latin-1'))
            with open(argv[8], 'wb') as f:
                f.write(data)
            print('lisalib: %s' % ('; '.join(report) if report else 'nothing changed'))
            return 0
        if len(argv) == 5 and argv[1] == 'iuinstall':
            with open(argv[2], 'rb') as f:
                directory = f.read()
            with open(argv[3], 'rb') as f:
                library = f.read()
            with open(argv[4], 'wb') as f:
                f.write(iu_install(directory, library))
            return 0
        if len(argv) == 4 and argv[1] == 'fixmove':
            with open(argv[2], 'rb') as f:
                data = f.read()
            with open(argv[3], 'wb') as f:
                f.write(fixmove(data))
            return 0
    except (PlanError, lisaedit.EditError, OSError) as e:
        print('lisalib: %s' % e, file=sys.stderr)
        return 1
    sys.stderr.write('usage: lisalib.py [--library sys1lib|sys2lib] prepare TOP OUT [--edits RULES]... | '
                     'script PLAN OUT.lsc [FIRST LAST] | linkscript INPUTS MAPS OUT.lsc OUTPUT LISTING | '
                     'sizes TOP OURS | filenumber DIRECTORY NAME | '
                     'installscript NUMBER DIRECTORY NEW LIBRARY NAME OUT.lsc | segmaps TOP OBJECT... | '
                     'relink THEIRS TABLE PLAIN PLAINMAP COLOUR COLOURMAP OUT | iuinstall DIRECTORY LIBRARY OUT | '
                     'fixmove OBJECT OUT\n')
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
