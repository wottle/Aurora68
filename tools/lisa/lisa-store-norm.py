#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisa-store-norm.py - what tools/lisa/lisa-store-sync.sh does to the owner's files before it makes rules of them:
# Aurora68's rules may hold none of Apple's lines (lisarules.py stops the build when a new line is one of the
# file's own), and the owner's Desktop Manager repeats one of them, "IF activeProcess <> filerProcess THEN ... EXIT",
# in two places of DoCatalogEvent (fcDupIcon and fcMakeTool). Here that block becomes a call of LnDeskActive, a
# function of ours at the head of APDM-LNDUP, which does the same.
#
#   lisa-store-norm.py desk IN OUT ORIGINAL
#                                       the owner's APDM-DESK.TEXT.unix.txt with the two blocks as the call, and with
#                                       Apple's "VAR debugStartup" declaration, which the owner's copy has joined to
#                                       its own variables, back as Apple's two lines (taken from ORIGINAL, Apple's
#                                       file: not kept here) after them in a VAR block of their own
#   lisa-store-norm.py lndup IN OUT     the owner's APDM-LNDUP.TEXT.unix.txt with LnDeskActive put at its head
import re
import sys

HELPER = """FUNCTION LnDeskActive: BOOLEAN;
{ LisaNet: TRUE when the Desk is the active process.  Otherwise it asks to become
  active and puts curEvent back in its own queue, to be handled again once it is:
  the Desk's alerts need it active. }
BEGIN
LnDeskActive := activeProcess = filerProcess;
IF activeProcess <> filerProcess THEN
   BEGIN
   MakeObjActive(deskObject);           { request "activeness" }
   SendEvent(curEvent, filerProcess);   { re-queue the event for myself }
   END;
END;

"""

BLOCK = re.compile(
    r'^(?P<indent>[ ]*)IF activeProcess <> filerProcess THEN[ ]*\n'
    r'[ ]*BEGIN[ ]*\n'
    r'[ ]*MakeObjActive\(deskObject\);[^\n]*\n'
    r'[ ]*SendEvent\(curEvent, ?filerProcess\);[^\n]*\n'
    r'[ ]*EXIT\(DoCatalogEvent\);[ ]*\n'
    r'[ ]*END;[ ]*\n', re.M)


def desk(text, original):
    text = split_debug(text, original)
    new, n = BLOCK.subn(lambda m: m.group('indent') +
                        'IF NOT LnDeskActive THEN EXIT(DoCatalogEvent);   { it comes back once the Desk is }\n', text)
    if n != 2:
        sys.exit('lisa-store-norm: %d blocks of the Desk-active test in DoCatalogEvent, not the two there were' % n)
    return new


def split_debug(text, original):
    """The owner's joined declaration as his own VAR block and Apple's lines as they are in ORIGINAL."""
    lines = text.split('\n')
    theirs = original.split('\n')
    try:
        k = next(i for i, l in enumerate(theirs) if re.match(r'^VAR debugStartup:', l))
    except StopIteration:
        return text
    apple = theirs[k:k + 2]
    for i, l in enumerate(lines):
        if re.match(r'^\s+debugStartup:\s+BOOLEAN;', l) and i > 0 and lines[i - 1].lstrip().startswith(('updHdl', 'updPath', 'updTool', 'updPend')):
            return '\n'.join(lines[:i] + [''] + apple + lines[i + 2:])
    return text


def lndup(text):
    if 'LnDeskActive' in text:
        return text
    lines = text.split('\n', 1)           # the file's first line stays first (its own comment or a $ line)
    return lines[0] + '\n' + HELPER + (lines[1] if len(lines) > 1 else '')


def main(argv):
    if argv[1:2] == ['desk'] and len(argv) == 5:
        out = desk(open(argv[2], 'rb').read().decode('latin1'), open(argv[4], 'rb').read().decode('latin1'))
        open(argv[3], 'wb').write(out.encode('latin1'))
        return 0
    if len(argv) != 4 or argv[1] != 'lndup':
        sys.stderr.write('usage: lisa-store-norm.py desk IN OUT ORIGINAL | lndup IN OUT\n')
        return 2
    text = open(argv[2], 'rb').read().decode('latin1')
    out = lndup(text)
    open(argv[3], 'wb').write(out.encode('latin1'))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
