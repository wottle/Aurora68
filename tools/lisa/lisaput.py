#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisaput.py - writes files into a Lisa file system volume (Lisa OS 3 and the Workshop's version 17) on a ProFile
# image, the third piece of the one-command build (docs/29-lisa-source.md, section 3).
#
# Backstory (14 December 2026). Written for this project. The record layouts are the ones lisafs.py reads; the
# rest was worked out from volumes Lisa OS made itself (the Workshop installed on an empty ProFile in lisarun):
#  - the MDDF (page 0) says where the allocation bitmap is (one bit a page, the lowest bit first), where the
#    s-list is (one 14-byte entry per file number, 36 to a page: the file's hint page, its first data page,
#    its length in bytes, a version; all zero when unused) and the counts kept for the volume (files, free
#    pages, and a file number below which none is free, which Lisa OS leaves low and searches up from);
#  - each file has a hint page: its name and dates at the start, and at byte 128 a small map of up to ten runs
#    of pages (a count of pages, then each run's first page and length);
#  - each page's 20-byte tag names its file (the hint page as minus the file number), the bytes it holds (with
#    the top bit set), its own page number, a check byte, its page within the file and the pages before and
#    after it in the file. The check byte is the exclusive or of the 512 data bytes and the other 19 tag bytes;
#  - the catalog is a B-tree of 2,048-byte nodes (four pages each, s-file 4, allocated from the bitmap): a key of
#    36 bytes (its length, the parent's number, the name padded with NULs, a NUL), ordered by the parent and
#    then the name with a-z taken as A-Z, as unsigned bytes. A leaf's file record adds 28 bytes: the type (3),
#    the file number, the dates, the length, the length in whole pages, one page of overhead and flags. An
#    index record is a child's page and the first key below it. The node's last 12 bytes count its records
#    and link it to the nodes before and after it; the records' offsets run back from there.
#  - the desktop's label for a tool (14 December 2026, for Aurora68's own tool) is in the hint page of the
#    tool's program file, from the place the file's own fields end: a version (2), the name as a length and 63
#    characters, the kind of object, two flags (a tool without documents; several documents at once), the
#    window's rectangle, three more fields. The Clock's and the Calculator's on an installed disk show it;
# Nothing is taken from Apple's source, LisaEm or the community build. Floppies (12-byte tags) are read by
# lisafs.py; --replace was the first thing done to them (the evening of 14 December 2026, to put a rebuilt ProFile
# driver on a copy of the Office System's first disk): new contents of the same length, which rewrites the
# file's own data blocks and nothing else. A floppy's tags hold no check of the data. Since 15 December 2026
# files are added to a floppy as to a ProFile (the 12-byte tag is described at make_tag), for the LisaTCP test
# diskette (docs/28-lisa.md, section 56.3): to a volume Lisa OS initialised and put away itself.
#
#   lisaput.py IMAGE OUT NAME=FILE ...        IMAGE with the files added, as OUT (IMAGE is not changed)
#   lisaput.py IMAGE OUT --list LIST          the same for each "NAME<tab>FILE" line of LIST
#   lisaput.py IMAGE OUT --replace NAME=FILE  new contents for a file already there (in place when the length is
#                                             the same; otherwise in new pages, the old ones freed), a ProFile
#                                             or a floppy
#   ... --delete NAME                         after the files: NAME removed (its pages freed)
#   ... --volume-name NAME                    the volume's name (up to 32 characters)
#   ... --tool-label NAME=TITLE               after the files: the desktop's label on a tool's program file
#                                             ({Tn}obj), which is where the Office System's desktop reads the
#                                             name of a tool it has no name of its own for
# A name may hold up to 32 characters; the Workshop's names such as "OS/SOURCE-FS.TEXT" are single names.
import os
import struct
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lisafs  # noqa: E402

NODE = 2048
TOOL_KIND = 24         # what the desktop calls a tool that is none of its own
WINDOW = (40, 10, 290, 640)  # where a tool's window first opens: top, left, bottom, right
DESC = 2036            # the node's descriptor: record count, prior node, next node, kind, check
KEY = 36
FILE_RECORD = 64
INDEX_RECORD = 4 + KEY
NONE = 0xffffffff


class PutError(Exception):
    pass


def key_for(parent, name):
    raw = name.encode('mac_roman')
    if not 0 < len(raw) <= 32:
        raise PutError('"%s": a name has 1 to 32 characters' % name)
    return bytes([KEY]) + struct.pack('>H', parent) + raw + bytes(33 - len(raw))


def key_order(key):
    """The order the Lisa's catalog search uses: parent, then the name with a-z as A-Z, unsigned."""
    return bytes(c - 32 if 97 <= c <= 122 else c for c in key[:KEY])


class Volume(lisafs.LisaVolume):
    def __init__(self, path):
        super().__init__(path)
        self.tb = self.tag_bytes                # 20 on a ProFile, 12 on a floppy (15 December 2026)
        with open(path, 'rb') as f:
            self.image = bytearray(f.read())
        self.data_at = 84
        self.tags_at = 84 + self.blocks * 512
        self.block_page = {b: p for p, b in self.page_block.items()}
        m = self.page_bytes(0)
        self.bitmap_page = self.mddf_long(136)
        self.bitmap_bits = self.mddf_long(140)
        self.bitmap_pages = struct.unpack('>h', m[146:148])[0]
        self.slist_page = self.mddf_long(148)
        self.slist_per_page = struct.unpack('>h', m[152:154])[0]
        self.slist_pages = struct.unpack('>h', m[154:156])[0]
        self.max_files = struct.unpack('>h', m[160:162])[0]
        self.small_map_at = struct.unpack('>h', m[276:278])[0] or 128
        self.label_at = struct.unpack('>h', m[168:170])[0] or 384
        self.uid_serial = 0

    # ---- pages and tags

    def page_bytes(self, p):
        b = self.page_block[p]
        return bytes(self.image[self.data_at + b * 512:self.data_at + (b + 1) * 512])

    def page_tag(self, p):
        b = self.page_block[p]
        return bytearray(self.image[self.tags_at + b * self.tb:self.tags_at + (b + 1) * self.tb])

    def write_page(self, p, data, tag=None):
        if len(data) != 512:
            raise PutError('a page is 512 bytes')
        b = self.page_block[p]
        tag = bytearray(tag if tag is not None else self.page_tag(p))
        if self.tb == 20:
            tag[8:11] = p.to_bytes(3, 'big')
            check = 0
            for c in data:
                check ^= c
            for i, c in enumerate(tag):
                if i != 11:
                    check ^= c
            tag[11] = check
        self.image[self.data_at + b * 512:self.data_at + (b + 1) * 512] = data
        self.image[self.tags_at + b * self.tb:self.tags_at + (b + 1) * self.tb] = tag

    def make_tag(self, version, kind, file_id, used, relpage, fwd, back):
        if self.tb == 12:
            # a floppy's (15 December 2026, from volumes Lisa OS initialised in lisarun): the page within the
            # file, then the next and the previous page in eleven bits each ($7FF none), the bytes used split
            # over the five bits above them (the top five bits of the count above the next page, the low five
            # above the previous one); no check byte, and a page's block is its number plus the first block
            return bytearray(struct.pack('>HHhHHH', version, kind, file_id, relpage,
                                         ((used >> 5) & 0x1f) << 11 | (fwd & 0x7ff),
                                         (used & 0x1f) << 11 | (back & 0x7ff)))
        return bytearray(struct.pack('>HHhH', version, kind, file_id, 0x8000 | used) + bytes(4) +
                         struct.pack('>H', relpage) + (fwd & 0xffffff).to_bytes(3, 'big') +
                         (back & 0xffffff).to_bytes(3, 'big'))

    # ---- the MDDF

    def mddf_long(self, at):
        return struct.unpack('>i', self.page_bytes(0)[at:at + 4])[0]

    def mddf_set(self, at, fmt, value):
        m = bytearray(self.page_bytes(0))
        struct.pack_into(fmt, m, at, value)
        self.write_page(0, bytes(m))

    # ---- the bitmap

    def bitmap(self):
        return bytearray(b''.join(self.page_bytes(self.bitmap_page + i) for i in range(self.bitmap_pages)))

    def set_bitmap(self, bm):
        for i in range(self.bitmap_pages):
            self.write_page(self.bitmap_page + i, bytes(bm[i * 512:(i + 1) * 512]))

    def allocate(self, count):
        """count free pages in one run; marked used here."""
        bm = self.bitmap()
        run = 0
        for p in range(self.bitmap_bits):
            if bm[p >> 3] >> (p & 7) & 1 or p not in self.page_block:
                run = 0
                continue
            run += 1
            if run == count:
                first = p - count + 1
                for q in range(first, first + count):
                    bm[q >> 3] |= 1 << (q & 7)
                self.set_bitmap(bm)
                m = self.page_bytes(0)
                free = struct.unpack('>i', m[186:190])[0]
                self.mddf_set(186, '>i', free - count)
                return first
        raise PutError('no run of %d free pages left on the volume' % count)

    # ---- the s-list

    def slist_entry(self, n):
        page, slot = divmod(n, self.slist_per_page)
        data = self.page_bytes(self.slist_page + page)
        return struct.unpack('>iiih', data[slot * 14:slot * 14 + 14])

    def set_slist_entry(self, n, entry):
        page, slot = divmod(n, self.slist_per_page)
        data = bytearray(self.page_bytes(self.slist_page + page))
        struct.pack_into('>iiih', data, slot * 14, *entry)
        self.write_page(self.slist_page + page, bytes(data))

    # ---- catalog nodes

    def read_node(self, page):
        return bytearray(b''.join(self.page_bytes(page + i) for i in range(4)))

    def write_node(self, page, node):
        for i in range(4):
            self.write_page(page + i, bytes(node[i * 512:(i + 1) * 512]))

    @staticmethod
    def node_records(node):
        count = struct.unpack('>h', node[DESC:DESC + 2])[0]
        offsets = [struct.unpack('>h', node[DESC - 2 - 2 * i:DESC - 2 * i])[0] for i in range(count + 1)]
        return [bytes(node[offsets[i]:offsets[i + 1]]) for i in range(count)]

    @staticmethod
    def node_desc(node):
        return struct.unpack('>hiiBB', node[DESC:NODE])

    @staticmethod
    def build_node(records, prior, nxt, kind, check=0xff):
        node = bytearray(NODE)
        at = 0
        offsets = []
        for r in records:
            offsets.append(at)
            node[at:at + len(r)] = r
            at += len(r)
        offsets.append(at)
        if at + 2 * len(offsets) > DESC:
            raise PutError('records overflow a node')
        for i, o in enumerate(offsets):
            struct.pack_into('>h', node, DESC - 2 - 2 * i, o)
        struct.pack_into('>hiiBB', node, DESC, len(records), prior, nxt, kind, check)
        return node

    @staticmethod
    def fits(records):
        return sum(len(r) for r in records) + 2 * (len(records) + 1) <= DESC

    def new_node(self, like_page, index=False):
        """Four pages for a node, tagged as the node at like_page is (an index node's second tag word is 0)."""
        first = self.allocate(4)
        like = self.page_tag(like_page)
        kind = 0 if index else struct.unpack('>H', like[2:4])[0]
        for i in range(4):
            tag = self.make_tag(struct.unpack('>H', like[0:2])[0], kind, 4, 512, i,
                                first + i + 1 if i < 3 else NONE, first + i - 1 if i > 0 else NONE)
            self.write_page(first + i, bytes(512), tag)
        return first

    def insert_record(self, key, record):
        """Put a leaf record (its key at its start) into the catalog, splitting nodes as needed."""
        m = self.page_bytes(0)
        root = struct.unpack('>i', m[302:306])[0]
        depth = struct.unpack('>h', m[306:308])[0]
        path = []
        page = root
        for level in range(depth - 1):
            node = self.read_node(page)
            records = self.node_records(node)
            choice = 0
            for i, r in enumerate(records):
                if key_order(r[4:4 + KEY]) <= key_order(key):
                    choice = i
            path.append((page, choice))
            page = struct.unpack('>i', records[choice][0:4])[0]
        leaf = page
        node = self.read_node(leaf)
        records = self.node_records(node)
        for r in records:
            if key_order(r[:KEY]) == key_order(key):
                raise PutError('"%s" is already on the volume' % key[3:35].rstrip(b'\0').decode('mac_roman'))
        place = sum(1 for r in records if key_order(r[:KEY]) < key_order(key))
        records.insert(place, record)
        self.store(leaf, records, path, lambda r: r[:KEY])

    def store(self, page, records, path, key_of):
        node = self.read_node(page)
        count, prior, nxt, kind, check = self.node_desc(node)
        if self.fits(records):
            self.write_node(page, self.build_node(records, prior, nxt, kind, check))
            if path and records:
                self.fix_parent_key(path, key_of(records[0]))
            return
        half = len(records) // 2
        left, right = records[:half], records[half:]
        new = self.new_node(page, index=kind != 0)
        self.write_node(page, self.build_node(left, prior, new, kind, check))
        self.write_node(new, self.build_node(right, page, nxt, kind, check))
        if nxt not in (-1, NONE) and kind == 0:
            after = self.read_node(nxt)
            c2, p2, n2, k2, ch2 = self.node_desc(after)
            self.write_node(nxt, self.build_node(self.node_records(after), new, n2, k2, ch2))
        separator = struct.pack('>i', new) + key_of(right[0])
        if not path:
            # the root split: a new root above it
            root = self.new_node(page, index=True)
            self.write_node(root, self.build_node([struct.pack('>i', page) + key_of(left[0]), separator],
                                                  -1, -1, 1, 0xff))
            m = self.page_bytes(0)
            depth = struct.unpack('>h', m[306:308])[0]
            self.mddf_set(302, '>i', root)
            self.mddf_set(306, '>h', depth + 1)
            return
        parent, choice = path[-1]
        precords = self.node_records(self.read_node(parent))
        precords[choice] = struct.pack('>i', page) + key_of(left[0])
        precords.insert(choice + 1, separator)
        self.store(parent, precords, path[:-1], lambda r: r[4:4 + KEY])

    def fix_parent_key(self, path, first_key):
        """A node's first key changed: so does its entry in the index above (and above that, if first there)."""
        for level in range(len(path) - 1, -1, -1):
            parent, choice = path[level]
            pnode = self.read_node(parent)
            precords = self.node_records(pnode)
            old = precords[choice]
            if old[4:4 + KEY] == first_key:
                return
            precords[choice] = old[0:4] + first_key
            count, prior, nxt, kind, check = self.node_desc(pnode)
            self.write_node(parent, self.build_node(precords, prior, nxt, kind, check))
            if choice != 0:
                return

    # ---- files

    def newest_date(self):
        dates = [modified for name, sfile, created, modified, length in self.catalog()]
        return max(dates) if dates else self.created

    def template_hint(self):
        for name, sfile, created, modified, length in self.catalog():
            hint = self.slist_entry(sfile)[0]
            if hint > 0:
                return bytearray(self.page_bytes(hint)), self.slist_entry(sfile)[3], self.page_tag(hint)
        raise PutError('no file on the volume to take a hint page from')

    def put(self, name, data, date=None):
        key = key_for(0, name)
        date = date if date is not None else self.newest_date()
        pages = (len(data) + 511) // 512
        if pages > 0xffff:
            raise PutError('"%s" is too long' % name)
        m = self.page_bytes(0)
        lowest = struct.unpack('>h', m[158:160])[0]
        sfile = lowest
        while sfile < self.max_files and self.slist_entry(sfile)[0] != 0:
            sfile += 1
        if sfile >= self.max_files:
            raise PutError('no free file number (the s-list is full)')
        hint_page, version, hint_tag = self.template_hint()
        first = self.allocate(pages + 1)
        hint_at, data_at = first, first + 1
        # the hint page: name, unique id, dates, the small map
        raw = name.encode('mac_roman')
        hint_page[0:34] = bytes([len(raw)]) + raw + bytes(33 - len(raw))
        self.uid_serial += 1
        hint_page[34:42] = struct.pack('>II', date & 0xffffffff, (sfile << 16 | self.uid_serial) & 0xffffffff)
        struct.pack_into('>III', hint_page, 46, date, date, date)
        struct.pack_into('>II', hint_page, 58, 0, 0)
        at = self.small_map_at
        hint_page[at:at + 8 + 6 * 10] = bytes(8 + 6 * 10)
        struct.pack_into('>ihh', hint_page, at, pages, 9, 1 if pages else 0)
        if pages:
            struct.pack_into('>ih', hint_page, at + 8, data_at, pages)
        hint_page[self.label_at:512] = bytes(512 - self.label_at)
        tag = self.make_tag(version, struct.unpack('>H', hint_tag[2:4])[0], -sfile, 0, 0, NONE, NONE)
        self.write_page(hint_at, bytes(hint_page), tag)
        for i in range(pages):
            chunk = data[i * 512:(i + 1) * 512]
            tag = self.make_tag(version, 0, sfile, len(chunk), i,
                                data_at + i + 1 if i + 1 < pages else NONE, data_at + i - 1 if i else NONE)
            self.write_page(data_at + i, chunk + bytes(512 - len(chunk)), tag)
        self.set_slist_entry(sfile, (hint_at, data_at if pages else 0, len(data), version))
        m = self.page_bytes(0)
        self.mddf_set(176, '>h', struct.unpack('>h', m[176:178])[0] + 1)
        record = key + struct.pack('>BBhIIIIhHI', 3, 0, sfile, date, date, len(data), pages * 512, 1, 0, 0)
        self.insert_record(key, record)
        self.read_mddf()
        return sfile

    def overwrite(self, name, data):
        """New contents for a file already on the volume, of the same length: its own pages are rewritten in
        place and nothing else changes (the catalog, the hint page and the dates stay as they are)."""
        found = [f for f in self.catalog() if f[0].lower() == name.lower()]
        if not found:
            raise PutError('no file "%s" on the volume' % name)
        sfile, length = found[0][1], found[0][4]
        if length != len(data):
            return self.resize(name, sfile, data)
        done = 0
        for b in range(self.blocks):
            # pages in use only: a file replaced before by one of another length has left its old pages
            # behind, free but still tagged as its own
            if self.file_id(b) == sfile and b in self.block_page and self.page_in_use(self.block_page[b]):
                rel = self.page(b)
                chunk = data[rel * 512:(rel + 1) * 512]
                self.write_page(self.block_page[b], chunk + bytes(512 - len(chunk)))
                done += 1
        if done != (length + 511) // 512:
            raise PutError('"%s" has %d pages on the volume, not %d' % (name, done, (length + 511) // 512))
        return sfile

    def set_tool_label(self, name, title, window=WINDOW):
        """The desktop's label for a tool's program file ({Tn}obj): the name its icon is shown under, and the
        rectangle its window first opens in (top, left, bottom, right)."""
        found = [f for f in self.catalog() if f[0].lower() == name.lower()]
        if not found:
            raise PutError('no file "%s" on the volume' % name)
        raw = title.encode('mac_roman')
        if not 0 < len(raw) < 64:
            raise PutError('a tool\'s name has 1 to 63 characters')
        hint = self.slist_entry(found[0][1])[0]
        page = bytearray(self.page_bytes(hint))
        label = struct.pack('>hB63sh??hhhhHii', 2, len(raw), raw, TOOL_KIND, True, False, *window, 0x8000, 0, 1)
        page[self.label_at:self.label_at + len(label)] = label
        self.write_page(hint, bytes(page))

    def resize(self, name, sfile, data):
        """New contents of another length: the file's data pages are freed, the new contents go into one new run,
        and the hint page's map, the s-list entry and the catalog record are changed to match. The file keeps its
        number, its name and its dates. The old pages keep their tags, as Lisa OS leaves them."""
        hint, first, length, version = self.slist_entry(sfile)
        if hint <= 0:
            raise PutError('"%s" has no hint page' % name)
        bm = self.bitmap()
        freed = 0
        for b in range(self.blocks):
            p = self.block_page.get(b)
            if p is not None and self.file_id(b) == sfile and bm[p >> 3] >> (p & 7) & 1:
                bm[p >> 3] &= ~(1 << (p & 7)) & 0xff
                freed += 1
        self.set_bitmap(bm)
        self.mddf_set(186, '>i', struct.unpack('>i', self.page_bytes(0)[186:190])[0] + freed)
        pages = (len(data) + 511) // 512
        data_at = self.allocate(pages) if pages else 0
        for i in range(pages):
            chunk = data[i * 512:(i + 1) * 512]
            tag = self.make_tag(version, 0, sfile, len(chunk), i,
                                data_at + i + 1 if i + 1 < pages else NONE, data_at + i - 1 if i else NONE)
            self.write_page(data_at + i, chunk + bytes(512 - len(chunk)), tag)
        hint_page = bytearray(self.page_bytes(hint))
        at = self.small_map_at
        hint_page[at:at + 8 + 6 * 10] = bytes(8 + 6 * 10)
        struct.pack_into('>ihh', hint_page, at, pages, 9, 1 if pages else 0)
        if pages:
            struct.pack_into('>ih', hint_page, at + 8, data_at, pages)
        self.write_page(hint, bytes(hint_page))
        self.set_slist_entry(sfile, (hint, data_at, len(data), version))
        self.set_record_length(sfile, len(data), pages * 512)
        if hasattr(self, 'used'):
            del self.used
        self.read_mddf()
        return sfile

    def set_record_length(self, sfile, length, physical):
        """The catalog leaf record of file sfile gets the new length and length in whole pages."""
        for b in range(self.blocks):
            p = self.block_page.get(b)
            if p is None or self.file_id(b) != self.root_sfile or self.page(b) % 4 or not self.page_in_use(p):
                continue
            node = self.read_node(p)
            count, prior, nxt, kind, check = self.node_desc(node)
            if kind != 0 or not 0 <= count <= 200:
                continue
            records = self.node_records(node)
            for i, r in enumerate(records):
                if len(r) >= KEY + 28 and r[KEY] == 3 and struct.unpack('>h', r[KEY + 2:KEY + 4])[0] == sfile:
                    r = bytearray(r)
                    struct.pack_into('>II', r, KEY + 12, length, physical)
                    records[i] = bytes(r)
                    self.write_node(p, self.build_node(records, prior, nxt, kind, check))
                    return
        raise PutError('file %d has no catalog record' % sfile)

    def delete(self, name):
        """Removes a file: its pages (the hint page too) are freed, its s-list entry is cleared and its catalog
        record taken out. The freed pages keep their tags, as Lisa OS leaves them (21 December 2026, so a release
        floppy need not carry the build disk's own data files)."""
        found = [f for f in self.catalog() if f[0].lower() == name.lower()]
        if not found:
            raise PutError('no file "%s" on the volume' % name)
        sfile = found[0][1]
        self.remove_record(sfile)
        bm = self.bitmap()
        freed = 0
        for b in range(self.blocks):
            p = self.block_page.get(b)
            if p is not None and self.file_id(b) in (sfile, -sfile) and bm[p >> 3] >> (p & 7) & 1:
                bm[p >> 3] &= ~(1 << (p & 7)) & 0xff
                freed += 1
        self.set_bitmap(bm)
        self.mddf_set(186, '>i', struct.unpack('>i', self.page_bytes(0)[186:190])[0] + freed)
        self.set_slist_entry(sfile, (0, 0, 0, 0))
        m = self.page_bytes(0)
        self.mddf_set(176, '>h', struct.unpack('>h', m[176:178])[0] - 1)
        if hasattr(self, 'used'):
            del self.used
        self.read_mddf()
        return sfile

    def remove_record(self, sfile):
        """The catalog leaf record of file sfile taken out. In a catalog of one node (a floppy's) any record; in a
        deeper one only a record that is not its node's first (the index above names the first)."""
        depth = struct.unpack('>h', self.page_bytes(0)[306:308])[0]
        for b in range(self.blocks):
            p = self.block_page.get(b)
            if p is None or self.file_id(b) != self.root_sfile or self.page(b) % 4 or not self.page_in_use(p):
                continue
            node = self.read_node(p)
            count, prior, nxt, kind, check = self.node_desc(node)
            if kind != 0 or not 0 <= count <= 200:
                continue
            records = self.node_records(node)
            for i, r in enumerate(records):
                if len(r) >= KEY + 28 and r[KEY] == 3 and struct.unpack('>h', r[KEY + 2:KEY + 4])[0] == sfile:
                    if depth > 1 and i == 0:
                        raise PutError('file %d is the first of a node in a deep catalog: not removed' % sfile)
                    del records[i]
                    self.write_node(p, self.build_node(records, prior, nxt, kind, check))
                    return
        raise PutError('file %d has no catalog record' % sfile)

    def set_volume_name(self, name):
        """The volume's name (15 December 2026, for the LisaTCP test floppy): the MDDF's volname, a length byte
        at 12 and up to 32 characters after it, where lisafs.py reads it."""
        raw = name.encode('mac_roman')
        if not 0 < len(raw) <= 32:
            raise PutError('a volume name is 1 to 32 characters')
        m = bytearray(self.page_bytes(0))
        m[12:45] = bytes([len(raw)]) + raw.ljust(32, b'\0')
        self.write_page(0, bytes(m))
        self.name = name

    def save(self, path):
        # DiskCopy 4.2's two checksums: each a sum of big-endian words, rotated right a bit after each
        checksum = checksum42
        if self.tb == 12:
            # a floppy goes out as one put away (15 December 2026): Lisa OS keeps a "left mounted" flag in the
            # MDDF's last field (byte 312, set while the disk is in use, cleared when it is put away), and a disk
            # found with it set brings the "was in use when the Lisa failed" alert. A floppy initialised in
            # lisarun is saved with the emulator still running, so the flag is cleared here
            self.image[self.data_at + self.page_block[0] * 512 + 312] = 0
        data = self.image[self.data_at:self.tags_at]
        tags = self.image[self.tags_at:self.tags_at + self.blocks * self.tb]
        struct.pack_into('>II', self.image, 72, checksum(data), checksum(tags[12:]))
        with open(path + '.part', 'wb') as f:
            f.write(self.image)
        os.replace(path + '.part', path)

    # the reader's views follow the image as it changes
    def block(self, b):
        return bytes(self.image[self.data_at + b * 512:self.data_at + (b + 1) * 512]) \
            if hasattr(self, 'image') else super().block(b)

    def tag(self, b):
        return bytes(self.image[self.tags_at + b * self.tb:self.tags_at + (b + 1) * self.tb]) \
            if hasattr(self, 'image') else super().tag(b)


def checksum42(data):
    """DiskCopy 4.2's checksum: a sum of big-endian words, rotated right a bit after each."""
    total = 0
    for (word,) in struct.iter_unpack('>H', bytes(data[:len(data) & ~1])):
        total = (total + word) & 0xffffffff
        total = (total >> 1 | total << 31) & 0xffffffff
    return total


def main(argv):
    if len(argv) < 4:
        sys.stderr.write('usage: lisaput.py IMAGE OUT NAME=FILE ... | --list LIST | --replace NAME=FILE ...\n')
        return 2
    pairs = []
    rest = argv[3:]
    labels = []
    while '--tool-label' in rest:
        at = rest.index('--tool-label')
        if at + 1 >= len(rest) or '=' not in rest[at + 1]:
            sys.stderr.write('lisaput: --tool-label NAME=TITLE\n')
            return 2
        labels.append(rest[at + 1].split('=', 1))
        del rest[at:at + 2]
    deletes = []
    while '--delete' in rest:
        at = rest.index('--delete')
        if at + 1 >= len(rest):
            sys.stderr.write('lisaput: --delete NAME\n')
            return 2
        deletes.append(rest[at + 1])
        del rest[at:at + 2]
    volname = None
    if '--volume-name' in rest:
        at = rest.index('--volume-name')
        if at + 1 >= len(rest):
            sys.stderr.write('lisaput: --volume-name NAME\n')
            return 2
        volname = rest[at + 1]
        del rest[at:at + 2]
    if not rest:
        rest = ['--list', os.devnull]
    replace = rest[0] == '--replace'
    if replace:
        rest = rest[1:]
    if rest[0] == '--list' and len(rest) == 2:
        with open(rest[1], encoding='utf-8') as f:
            for line in f:
                line = line.rstrip('\n')
                if line and not line.startswith('#'):
                    name, path = line.split('\t', 1)
                    pairs.append((name, path))
    else:
        for item in rest:
            name, path = item.split('=', 1)
            pairs.append((name, path))
    try:
        vol = Volume(argv[1])
        for name, path in pairs:
            with open(path, 'rb') as f:
                data = f.read()
            sfile = vol.overwrite(name, data) if replace else vol.put(name, data)
            print('%-32s %8d bytes, file %d%s' % (name, len(data), sfile, ' (replaced)' if replace else ''))
        for name in deletes:
            sfile = vol.delete(name)
            print('%-32s deleted (file %d)' % (name, sfile))
        for name, title in labels:
            vol.set_tool_label(name, title)
            print('%-32s labelled "%s"' % (name, title))
        if volname is not None:
            vol.set_volume_name(volname)
            print('volume named "%s"' % volname)
        vol.save(argv[2])
    except (PutError, OSError) as e:
        print('lisaput: %s' % e, file=sys.stderr)
        return 1
    print('%d files written; %d pages free' % (len(pairs), vol.free_count))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
