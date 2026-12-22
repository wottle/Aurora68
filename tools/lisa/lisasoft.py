#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisasoft.py - looks at disks of applications for the Lisa Office System, and writes the lisarun script that
# copies one onto the ProFile through the Office System itself, as a Lisa's owner did: the disk in the drive,
# its window opened, each icon duplicated and the duplicate carried to the hard disk's icon. It is the eyes of
# tools/lisa/lisa-software.sh, which runs the scripts.
#
# Backstory (14 December 2026). The owner pointed at the Internet Archive's collection of Lisa software and
# asked for what makes sense of it to be on the disk image the one-command build makes: the Office System's
# own seven tools, which Office System 3.0 sold on a disk each, and the applications other people wrote for
# it. Apple's tools are protected: the Office System ties each to the Lisa that first copies it, by that
# Lisa's serial number. Nothing here touches that. The tools are copied by Apple's own software running on
# the emulated Lisa, which does what it does on any Lisa, and a disk it refuses is left alone and named.
#
# What is on a disk, and where its icons lie, is read from the desktop's own list on it ({!CATALOG}, the file
# lisadesk.py describes): an entry's kind (24 a tool, 5 a pad of stationery, 3 a folder, 4 a document, 16 the
# pad of empty folders every disk has, 25 the disk itself), the tool's number, the rectangle of the entry's
# window at offset 18 (top, left, bottom, right) and the place of its icon in the window it lies in at offset
# 26 (down, across). The middle of an icon is 24 pixels right of and 18 below that place, counted from the
# window's corner; in a window kept as a list (the disk's entry has 1 in its byte 15) the rows are the names
# in order, 16 pixels apart, the first 23 below the window's top. Those figures were measured on ten disks'
# windows as lisarun drew them, the same day. A document may go on on a second disk (LisaWrite's dictionary
# does): that disk has no tool, and the same document under the same number. The ProFile's own icon is on the
# desktop (kind 29), drawn low in its square: its middle is 24 right of and 42 below its place. The duplicate
# has to be let go on the drawing itself; let go a few pixels above it, it lands on the desktop, which is
# still the disk it came from, and the Office System says no disk may hold two copies of a tool (found the
# hard way: twelve pixels too high worked or failed with the time of day).
#
# A copy that is on the ProFile is not yet a tool that opens. Two of the collection's ten did not, the day
# this was written: one disk another Lisa had copied from, whose copy the Office System made without a word
# and then would not open ("not licensed for use on this Lisa"), and one tool that opened on Apple's kernel
# and brought the Lisa down on the kernel built from source. So each copy is tried: the ProFile's window
# opened, a sheet torn off the tool's pad of stationery and opened (the tool itself, if it has no pad), and
# the screen's menu bar looked at. An open tool puts its own menus beside Desk, File/Print and Edit; a
# refusal leaves the desktop's bar; a Lisa that went down has no bar. Where the pad lies is reckoned, not
# read: a ProFile window that has never been opened lays its icons out when it first is, five to a row in
# the list's order backwards, 120 pixels apart and 43 down, the first 60 right of and 22 below the window's
# corner, and a press on the lower page box brings the last rows up when there are more than five (measured
# on windows of 5, 13 and 34 icons; with more than seven rows the press was never seen). A window that has
# been opened before, one of another size or one with more rows is not reckoned, and the copy is then kept
# unchecked and said to be.
#
#   lisasoft.py look FILE...             what each disk is, a line each, tab-separated:
#                                          tool  NUMBER  PAGES  NAME  FILE  MORE  TIE   an application's disk
#                                            (MORE: the disk it goes on on, or -; TIE: - not protected, 0
#                                            protected and no Lisa's yet, else the number of the Lisa it is
#                                            tied to)
#                                          left  REASON  FILE                      a Lisa disk that is not one
#                                        files that are no Lisa disks are passed over without a word
#   lisasoft.py gather FOLDER STAGE      the files of FOLDER for look, a line each. A disk image that lies in
#                                        a folder inside it, in a zip, or under a name or path with a space
#                                        in it is first copied to STAGE under a name the scripts can take
#                                        (a folder of ours, emptied first); the rest are named as they are
#   lisasoft.py script PROFILE FILE [MORE]   the script that copies FILE's contents to the ProFile, to
#                                        standard output; lisa-software.sh gives the names in it their meaning
#   lisasoft.py batch PROFILE FILE MORE|- [FILE MORE|-]...   one script for all the disks given, one after the
#                                        other in one start of the Lisa; the names in it end _1, _2... by the
#                                        disk (16 December 2026)
#   lisasoft.py try PROFILE FILE         the script that opens, on the ProFile, the tool copied from FILE
#   lisasoft.py opened DESKTOP SCREEN    what that script's last screen shows, by the desktop's picture:
#                                        opened, refused or down
#   lisasoft.py has PROFILE NUMBER       ends with 0 if tool NUMBER's program is on the ProFile
#   lisasoft.py tied FILE NUMBER         tool NUMBER's TIE on a disk or a ProFile
#   lisasoft.py free PROFILE             the pages (512 bytes) free on the ProFile
import hashlib
import os
import re
import struct
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lisadesk  # noqa: E402
import lisafs  # noqa: E402

TOOL, PAD, FOLDER, DOCUMENT, EMPTY_FOLDERS, DISK, HARD_DISK = 24, 5, 3, 4, 16, 25, 29
SYSTEM_FILES = ('system.os', 'system.shell', 'lisaguide.shell', 'shell.workshop')
COPY = (607, 160)               # the button that agrees to a protected tool's first copy
NEXT_DISK = (607, 118)          # the button that says the next disk is in the drive


def read_list(data):
    """the entries of a desktop's list, however many pages it has. lisadesk.py's own reader takes one page of
    at most 25 entries, which is what it may safely write; a ProFile with a few applications on it has more"""
    entries = []
    for at in range(lisadesk.HEADER, len(data) - lisadesk.PAGE + 1, lisadesk.PAGE):
        page = data[at:at + lisadesk.PAGE]
        count, mark = struct.unpack('>HH', page[2036:2040])
        if mark != lisadesk.MARK or count > 40:
            continue
        starts = [struct.unpack('>H', page[2034 - 2 * i:2036 - 2 * i])[0] for i in range(count + 1)]
        for i in range(count):
            raw = page[starts[i]:starts[i + 1]]
            if len(raw) < lisadesk.FIXED:
                continue
            size, start = struct.unpack('>HH', raw[4:8])
            if start == lisadesk.FIXED and lisadesk.FIXED + size <= len(raw):
                entries.append(raw)
    if not entries:
        raise lisadesk.DeskError('the desktop\'s list is not laid out as expected')
    return entries


class Entry:
    def __init__(self, raw):
        self.parent, self.name, self.number, self.kind, self.flags, self.tool = lisadesk.describe(raw)
        self.list_view = bool(raw[15] & 1)
        self.window = struct.unpack('>4h', raw[18:26])
        self.down, self.across = struct.unpack('>2h', raw[26:30])


class Disk:
    def __init__(self, path):
        self.path = path
        self.volume = lisafs.LisaVolume(path)
        self.files = self.volume.catalog()
        self.entries = []
        for name, sfile, created, modified, length in self.files:
            if name.lower() == lisadesk.CATALOG.lower():
                self.entries = [Entry(raw) for raw in read_list(self.volume.read_file(sfile, length))]
        self.shown = [e for e in self.entries if e.parent == 1]
        self.tools = [e for e in self.shown if e.kind == TOOL]
        self.pages = sum((f[4] + 511) // 512 + 1 for f in self.files if not f[0].startswith('{!'))

    def has_file(self, name):
        return any(f[0].lower() == name.lower() for f in self.files)

    def system(self):
        return any(self.has_file(name) for name in SYSTEM_FILES)

    def opens_itself(self):
        """whether the disk's window opens when the disk is put in (17 December 2026). A disk put away with
        its window open says so in {!SaveDesktop}, in records of 14 bytes: one with 1, the disk's own entry, in
        its word at 6. LisaList's disk and LisaWrite's first were put away so, and open their windows as they
        go in; LisaCalc's, LisaDraw's and LisaGraph's have no such record and open none. Found by putting each in
        and looking at the screen; a double-click on a window that is already open closes it again."""
        for name, sfile, created, modified, length in self.files:
            if name.lower() == '{!savedesktop}':
                data = self.volume.read_file(sfile, length)
                return any(data[i + 6:i + 8] == b'\x00\x01' for i in range(0, len(data) - 13, 14))
        return False

    def program(self):
        """the tool whose program is on the disk, or None"""
        for e in self.tools:
            if self.has_file('{T%d}obj' % e.tool):
                return e
        return None


def tie(volume, files, number):
    """How Apple's protection has marked tool NUMBER's program on a disk: '-' when it is not protected, 0 when
    it is and no Lisa has copied from the disk yet, otherwise the number of the Lisa it is tied to.

    Found on 14 December 2026 by reading one disk before and after the Office System's first copy from it
    (nothing in Apple's source was consulted, and nothing is ever written here): every file has a page of
    its own that describes it, tagged with the file's number made negative and page 0. In it byte 72 is 1
    for a protected file, byte 73 is 1 on the maker's own disk and 0 on a copy, and the four bytes at 66 are
    0 until the first copy is made, when the Office System writes the copying Lisa's number there, on the
    disk and in the copy. A copy opens only on the Lisa with that number."""
    wanted = [f[1] for f in files if f[0].lower() == '{t%d}obj' % number]
    if not wanted:
        return '-'
    for b in range(volume.blocks):
        if volume.file_id(b) == -wanted[0] and volume.page(b) == 0:
            page = volume.block(b)
            if not page[72]:
                return '-'
            return struct.unpack('>I', page[66:70])[0]
    return '-'


def tried(path):
    """Whether the file is one the build was tried with: its SHA-256 is in lisa-known.sha256."""
    known = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'lisa-known.sha256')
    try:
        with open(known, encoding='utf-8') as f:
            sums = set(line.split(None, 1)[0].lower() for line in f if line.strip() and not line.startswith('#'))
        with open(path, 'rb') as f:
            return hashlib.sha256(f.read()).hexdigest() in sums
    except OSError:
        return False


def look(paths):
    disks = []
    for path in paths:
        try:
            disks.append(Disk(path))
        except (OSError, ValueError, IndexError, struct.error, lisadesk.DeskError):
            continue
    # A whole collection in the folder holds a tool several times over, from other releases of the Office
    # System too, and a tool's number is the same in all of them. Of several disks of one tool the one the
    # build was tried with (lisa-known.sha256) is taken, then one no Lisa has copied from, then by name; and
    # a second disk is looked for among the tried ones first.
    apps = [d for d in disks if d.program() and not d.system()]
    fits = {d: tried(d.path) for d in disks}
    disks.sort(key=lambda d: (not fits[d], d.path))
    taken = set()
    seen = {}
    lines = []
    aside = []
    ties = {d: tie(d.volume, d.files, d.program().tool) for d in apps}
    for d in sorted(apps, key=lambda d: (not fits[d], ties[d] not in ('-', 0), d.path)):
        seen.setdefault(d.program().tool, d)
    # disks no Lisa has copied from first: the number this Lisa gives them is then known when one comes that
    # is tied already
    for d in sorted(apps, key=lambda d: (ties[d] not in ('-', 0), d.program().tool, d.path)):
        tool = d.program()
        if seen[tool.tool] is not d:
            aside.append('another disk of tool %d, %s (%s was taken)\t%s'
                         % (tool.tool, tool.name, os.path.basename(seen[tool.tool].path), d.path))
            continue
        # a disk without a tool that holds one of this disk's documents under the same number goes on from it
        more = None
        pages = d.pages
        for other in disks:
            if other is d or other.tools or other.system() or other in taken:
                continue
            for e in other.shown:
                if e.kind == DOCUMENT and any(m.kind == DOCUMENT and m.number == e.number and m.name == e.name
                                              for m in d.shown):
                    more = other
            if more:
                taken.add(more)
                pages += more.pages
                break
        lines.append('tool\t%d\t%d\t%s\t%s\t%s\t%s'
                     % (tool.tool, pages, tool.name, d.path, more.path if more else '-', ties[d]))
    for d in disks:
        if d in apps or d in taken:
            continue
        if d.system():
            reason = 'a disk the Lisa starts from ("%s"), not an application to copy' % d.volume.name
        elif not d.entries:
            reason = 'no Office System disk ("%s")' % d.volume.name
        else:
            reason = 'no application on it ("%s")' % d.volume.name
        aside.append('%s\t%s' % (reason, d.path))
    # A few disks that are no application's are named one by one, as a slip is; a collection's hundreds are
    # counted, and named in the plan only.
    kind = 'left' if len(aside) <= MANY_ASIDE else 'aside'
    return lines + ['%s\t%s' % (kind, line) for line in aside]


MANY_ASIDE = 12                     # more disks than this that are no application's: counted, not listed
LARGEST_DISK = 2 * 1024 * 1024      # a floppy's image is under a megabyte; nothing larger is copied or unpacked


def disk_image(head, size):
    """A DiskCopy 4.2 image, by its first 84 bytes: a name's length, the two lengths, the mark $0100."""
    if len(head) < 84 or head[0] > 63 or head[82:84] != b'\x01\x00':
        return False
    data, tags = struct.unpack('>2I', head[64:72])
    return data > 0 and 84 + data + tags <= size


def gather(folder, stage):
    """The files look() is to be given (14 December 2026; the owner, with a zip of applications' disks: "how
    do I place the applications into the lisa software folder? Just unzip it"). Until then only files lying
    in the folder itself were looked at, and none with a space in its name, which is what an unpacked
    archive seldom is. A file in the folder itself, with no white space in its path and no zip, is named as it
    is; a disk image anywhere else below the folder, in a zip in it, or with white space in its path, is
    copied to stage under a plain name, with its own date, so that the build can tell when it changes."""
    folder = os.path.abspath(folder)
    stage = os.path.abspath(stage)
    os.makedirs(stage, exist_ok=True)
    for name in os.listdir(stage):
        if os.path.isfile(os.path.join(stage, name)):
            os.remove(os.path.join(stage, name))
    found = []
    used = set()

    def keep(name, data, when):
        base = re.sub(r'[^A-Za-z0-9._-]+', '_', os.path.basename(name)).strip('._') or 'disk'
        stem, dot, ext = base.rpartition('.')
        if not dot:
            stem, ext = base, 'dc42'
        plain, n = '%s.%s' % (stem, ext), 1
        while plain.lower() in used:
            n += 1
            plain = '%s_%d.%s' % (stem, n, ext)
        used.add(plain.lower())
        path = os.path.join(stage, plain)
        with open(path, 'wb') as f:
            f.write(data)
        os.utime(path, (when, when))
        found.append(path)

    for where, folders, files in os.walk(folder):
        folders[:] = sorted(d for d in folders if not d.startswith('.') and d != '__MACOSX' and
                            os.path.abspath(os.path.join(where, d)) != stage)
        for name in sorted(files):
            path = os.path.join(where, name)
            if name.startswith('.') or not os.path.isfile(path):
                continue
            try:
                when = os.path.getmtime(path)
                if name.lower().endswith('.zip') and zipfile.is_zipfile(path):
                    with zipfile.ZipFile(path) as z:
                        for member in z.infolist():
                            parts = member.filename.split('/')
                            if (member.is_dir() or parts[-1].startswith('.') or '__MACOSX' in parts or
                                    member.file_size > LARGEST_DISK):
                                continue
                            try:
                                with z.open(member) as f:
                                    data = f.read(LARGEST_DISK + 1)
                            except (OSError, zipfile.BadZipFile, RuntimeError, NotImplementedError, EOFError,
                                    ValueError):
                                continue        # one member that cannot be unpacked: the rest still are
                            if disk_image(data[:84], len(data)):
                                keep(parts[-1], data, when)
                elif where == folder and not any(c.isspace() for c in path):
                    found.append(path)
                elif os.path.getsize(path) <= LARGEST_DISK:
                    with open(path, 'rb') as f:
                        data = f.read()
                    if disk_image(data[:84], len(data)):
                        keep(name, data, when)
            except (OSError, zipfile.BadZipFile, RuntimeError, NotImplementedError, EOFError, ValueError):
                continue
    return found


def places(disk, size=None):
    """[(entry, x, y)] for what the disk's window shows, where a person would press to take each, the
    middle of the window's title bar, whether the window is a list, and the names of those whose duplicate
    would not lie wholly in the window (with SIZE, the window's bottom and right after it has been made
    larger)"""
    own = [e for e in disk.entries if e.kind == DISK]
    if len(own) != 1:
        raise ValueError('the desktop\'s list on it has no entry for the disk itself')
    top, left, bottom, right = own[0].window
    found = []
    if own[0].list_view:
        for i, e in enumerate(sorted(disk.shown, key=lambda e: e.name.lower())):
            found.append((e, left + 21, top + 23 + 16 * i))
    else:
        for e in disk.shown:
            found.append((e, left + e.across + 24, top + e.down + 18))
    for e, x, y in found:
        if not (left + 4 <= x <= right - 20 and top + 4 <= y <= bottom - 16 and 4 <= x <= 715 and 20 <= y <= 359):
            raise ValueError('"%s" lies outside the part of its window the screen shows' % e.name)
    # A duplicate appears some 20 pixels right of and 17 below what it was made from, its name under it
    # (about 6 pixels a letter). One that would reach under the window's scroll bars makes the Office System
    # move the window's contents to show it, and nothing in the window is then where the list says.
    if size:
        bottom, right = size
    wide = set()
    if not own[0].list_view:
        for e, x, y in found:
            if x + 20 + max(24, 3 * len(e.name) + 2) > right - 24 or y + 17 + 32 > bottom - 18:
                wide.add(e.name)
    return found, ((left + right) // 2, top - 8), own[0].list_view, wide


def script(profile, path, more):
    return START + steps(profile, path, more, '') + STOP


def batch(profile, pairs):
    """one start of the Lisa for several disks (16 December 2026): each disk's steps as script() has them, one
    after the other, with its own names: ${DISK_1}, ${MORE_1}, ${KEPT_1}, ${OUT_1} and so on"""
    out = list(START)
    for n, (path, more) in enumerate(pairs, 1):
        out += steps(profile, path, more, '_%d' % n)
    return out + STOP


# the desktop up, before the first disk; the Lisa switched off after the last
START = [
    'busy 300',
    'until 0 0 720 14 ${DESKTOP} 600',
    'idle 3 120',
    'quiet 5 300',
]
STOP = [
    'power',
    'off 300',
    'end',
]


def steps(profile, path, more, tag):
    """what is done for one disk: in, its window opened, each of its icons duplicated and carried to the
    ProFile's, out again"""
    hard_disk = hard_disk_icon(Disk(profile))[1]
    disk = Disk(path)
    tool = disk.program()
    if not tool or disk.system():
        raise ValueError('no application\'s disk')
    items, title, list_view, wide = places(disk)
    items = [item for item in items if item[0].kind != EMPTY_FOLDERS]
    grow = None
    if wide and not list_view:
        grow = larger(disk, items, hard_disk)
        if grow:
            wide = places(disk, grow[2:])[3]
    going_on = set()
    if more:
        other = Disk(more)
        going_on = {(e.number, e.name) for e in other.shown if e.kind == DOCUMENT}
    if list_view:
        # down the list: a duplicate is a row of its own under the row it was made from, and a list too long
        # for its window then moves up a row, which may only happen at the last one
        items.sort(key=lambda item: item[2])
        if any((e.number, e.name) in going_on for e, x, y in items[:-1]):
            raise ValueError('a list whose document goes on on a second disk is not handled')
    else:
        # the tool first; then what leaves the window as it is; one whose duplicate makes the window move
        # its contents after those; what goes on on the second disk last (the first disk is out of the drive
        # by then). Two that move the window, or one before a document that goes on, cannot be found again
        # from the list: such a disk is refused here, and left out with that reason by lisa-software.sh.
        items.sort(key=lambda item: ((item[0].number, item[0].name) in going_on, item[0].name in wide,
                                     item[0].kind != TOOL))
        if any(e.name in wide for e, x, y in items[:-1]):
            raise ValueError('its window is too small for the duplicates of more than one of its icons')
    out = [
        '# written by tools/lisa/lisasoft.py for one disk: %d things from its window to the ProFile' % len(items),
        'move 8 356',
        'still 2 60',
        'mark',
        'insert ${DISK%s} save ${KEPT%s}' % (tag, tag),
        'wait 3',
        'quiet 5 200',
        'still 2 60',
    ]
    if not disk.opens_itself():
        # selected, then File/Print's Open: the script's double-click on the floppy's icon no longer opens its
        # window (18 December 2026; the icon is only selected), the menu's item always does
        out += ['spot', 'click', 'wait 1', 'menu 100 8 110 82']
    out += [
        'wait 3',
        'quiet 4 120',
        'still 2 60',
    ]
    if grow:
        # the window made larger by its size box, the duplicates' room (17 December 2026, LisaWrite's disk)
        out += [
            'home',
            'click %d %d' % title,
            'wait 1',
            'move %d %d' % (grow[0], grow[1]),
            'wait 0.5',
            'down',
            'wait 0.5',
            'move %d %d' % ((grow[0] + grow[3] - 12) // 2, (grow[1] + grow[2] - 8) // 2),
            'wait 0.5',
            'move %d %d' % (grow[3] - 12, grow[2] - 8),
            'wait 1',
            'up',
            'wait 3',
            'quiet 3 120',
        ]
    for e, x, y in items:
        second = (e.number, e.name) in going_on
        if second:
            out.append('next ${MORE%s}' % tag)
        out += [
            # the pointer by the corner, so that it is where the script believes; then the window's title bar:
            # after a folder has gone to the ProFile the window is no longer the active one, and a press in
            # it would only make it so
            'home',
            'click %d %d' % title,
            'wait 1',
            'click %d %d' % (x, y),
            'wait 1',
            'menu 100 8 110 98',        # File/Print: Duplicate
            'wait 2',
            'quiet 3 120',
            'blink 30',
            'down',
            'wait 0.5',
            'move %d %d' % hard_disk,
            'wait 1',
            'up',
            'wait 3',
            'idle 3 600',
        ]
        if e.kind == TOOL:
            # Apple's question before a protected tool's first copy; a press on the bare desktop otherwise
            out += ['click %d %d' % COPY, 'wait 3', 'idle 4 900']
        if second:
            out += ['wait 3', 'idle 4 900', 'click %d %d' % NEXT_DISK, 'wait 3', 'idle 4 900']
        out.append('log copied: %s' % e.name.encode('ascii', 'replace').decode('ascii'))
    out += [
        'next',
        'still 2 60',
        'shot ${OUT%s}/copied.pbm' % tag,
        'home',
        'click %d %d' % title,          # the disk's window the active one again, for the menu to mean it
        'wait 1',
        'menu 250 8 280 23',            # Housekeeping: Eject Micro Diskette
        'ejected 120',
        'wait 3',
        'quiet 4 120',
    ]
    return out


def larger(disk, items, hard_disk):
    """(x, y of the window's size box, bottom, right) for a window made just large enough for the duplicates of
    all its icons, or None if it cannot be without covering the ProFile's icon or leaving the screen (17 December
    2026: LisaWrite's first disk, four icons in two rows in a window with room for one row of duplicates). The
    size box is the square where the scroll bars meet, its middle 12 left of and 8 above the window's corner;
    dragged, the corner follows the pointer (tried on LisaWrite's disk the same day)"""
    own = [e for e in disk.entries if e.kind == DISK][0]
    top, left, bottom, right = own.window
    need_right = max([x + 20 + max(24, 3 * len(e.name) + 2) + 24 + 4 for e, x, y in items] + [right])
    need_bottom = max([y + 17 + 32 + 18 + 4 for e, x, y in items] + [bottom])
    hx, hy = hard_disk
    if need_right > 715 or need_bottom > 359:
        return None
    if left - 30 <= hx <= need_right + 30 and top - 30 <= hy <= need_bottom + 30:
        return None
    return (right - 12, bottom - 8, need_bottom, need_right)


def hard_disk_icon(profile_disk):
    hard = [e for e in profile_disk.entries if e.kind == HARD_DISK and e.parent == 0]
    if len(hard) != 1 or not (0 <= hard[0].across <= 680 and 0 <= hard[0].down <= 310):
        raise ValueError('the ProFile\'s desktop has no icon for the disk itself')
    return hard[0], (hard[0].across + 24, hard[0].down + 42)


def try_script(profile, path):
    """the script that opens the tool copied from the disk at path, from the ProFile's window"""
    there = Disk(profile)
    hard, hard_disk = hard_disk_icon(there)
    disk = Disk(path)
    tool = disk.program()
    if not tool:
        raise ValueError('no application\'s disk')
    top, left, bottom, right = hard.window
    if (top, left, bottom, right) != (40, 10, 290, 640):
        raise ValueError('the ProFile\'s window is not the size its icons\' places were measured in')
    if any(e.across != 32767 or e.down != 32767 for e in there.shown):
        raise ValueError('the ProFile\'s window has been opened before, and its icons are no longer where'
                         ' a first opening puts them')
    names = [e.name for e in there.shown]
    pads = [e.name for e in disk.shown if e.kind == PAD and e.name in names]
    what = pads[0] if pads else tool.name
    if what not in names:
        raise ValueError('"%s" is not in the ProFile\'s window' % what)
    at = len(names) - 1 - names.index(what)
    rows = (len(names) + 4) // 5
    x = left + 60 + 120 * (at % 5)
    y = top + 22 + 43 * (at // 5)
    out = [
        '# written by tools/lisa/lisasoft.py: opens "%s" from the ProFile\'s window' % what,
        'busy 300',
        'until 0 0 720 14 ${DESKTOP} 600',
        'idle 3 120',
        'quiet 5 300',
        'dclick %d %d' % hard_disk,
        'wait 5',
        'idle 4 300',
        'still 2 60',
    ]
    if at // 5 >= 5:
        if rows > 7:
            raise ValueError('the ProFile\'s window holds more rows of icons than a press on its page box'
                             ' was seen to bring up')
        # the lower page box: the window's contents go up until their end (75 pixels below the last row's
        # middle) is at the window's foot (16 above its bottom edge)
        out += ['click %d %d' % (right - 12, bottom - 38), 'wait 2', 'still 2 60']
        y -= top + 22 + 43 * (rows - 1) + 75 - (bottom - 16)
    if pads:
        # a sheet off the pad: it appears beside the pad, and the pointer goes to what is new on the screen
        out += ['move 8 356', 'still 2 60', 'mark', 'dclick %d %d' % (x, y), 'wait 4', 'idle 3 300',
                'move 8 356', 'still 2 60', 'spot', 'dclick']
    else:
        out.append('dclick %d %d' % (x, y))
    # an open tool may blink its insertion point for ever: only the disks are waited for
    out += ['wait 8', 'quiet 5 900', 'wait 5', 'shot ${OUT}/opened.pbm', 'end']
    return out


def opened(desktop, screen, any_menu=False):
    """'opened', 'refused' or 'down', from a screen and the picture of the desktop: the menu bar's rows, left
    of where the desktop's fourth menu begins (the first 16 pixels may hold the pointer) and right of it.
    any_menu (--any-menu): for a tool with a menu bar of its own, as lisa-app.sh tests them. Every tool keeps
    the Desk menu, so only its columns must match ('down' otherwise: a Lisa that failed has none); a bar that is
    the desktop's altogether means the tool did not open."""
    def bar(path):
        data = open(path, 'rb').read()
        if not data.startswith(b'P4\n720 364\n') or len(data) != 11 + 90 * 364:
            raise ValueError('%s is not a 720 by 364 PBM' % path)
        return [data[11 + 90 * row:11 + 90 * row + 90] for row in range(14)]
    was, now = bar(desktop), bar(screen)
    if any_menu:
        if any(a[2:7] != b[2:7] for a, b in zip(was, now)):
            return 'down'
        return 'refused' if all(a[2:] == b[2:] for a, b in zip(was, now)) else 'opened'
    if any(a[2:24] != b[2:24] for a, b in zip(was, now)):
        return 'down'
    if all(a[24:] == b[24:] for a, b in zip(was, now)):
        return 'refused'
    return 'opened'


def has(profile, number):
    return any(f[0].lower() == '{t%d}obj' % number for f in lisafs.LisaVolume(profile).catalog())


def main(argv):
    try:
        if len(argv) >= 3 and argv[1] == 'look':
            for line in look(argv[2:]):
                print(line)
            return 0
        if len(argv) == 4 and argv[1] == 'gather':
            for path in gather(argv[2], argv[3]):
                print(path)
            return 0
        if len(argv) in (4, 5) and argv[1] == 'script':
            print('\n'.join(script(argv[2], argv[3], argv[4] if len(argv) == 5 else None)))
            return 0
        if len(argv) >= 5 and len(argv) % 2 == 1 and argv[1] == 'batch':
            pairs = [(argv[i], None if argv[i + 1] == '-' else argv[i + 1]) for i in range(3, len(argv), 2)]
            print('\n'.join(batch(argv[2], pairs)))
            return 0
        if len(argv) == 4 and argv[1] == 'has' and argv[3].isdigit():
            return 0 if has(argv[2], int(argv[3])) else 1
        if len(argv) == 4 and argv[1] == 'try':
            print('\n'.join(try_script(argv[2], argv[3])))
            return 0
        if len(argv) in (4, 5) and argv[1] == 'opened':
            print(opened(argv[2], argv[3], argv[4:] == ['--any-menu']))
            return 0
        if len(argv) == 4 and argv[1] == 'tied':
            volume = lisafs.LisaVolume(argv[2])
            print(tie(volume, volume.catalog(), int(argv[3])))
            return 0
        if len(argv) == 3 and argv[1] == 'free':
            print(lisafs.LisaVolume(argv[2]).free_count)
            return 0
    except (OSError, ValueError, IndexError, struct.error, lisadesk.DeskError) as error:
        print('lisasoft: %s' % error, file=sys.stderr)
        return 1
    sys.stderr.write('usage: lisasoft.py look FILE... | gather FOLDER STAGE | script PROFILE FILE [MORE] |'
                     ' batch PROFILE FILE MORE|- [FILE MORE|-...] | try PROFILE FILE |'
                     ' opened DESKTOP SCREEN | has PROFILE NUMBER | tied FILE NUMBER | free PROFILE\n')
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
