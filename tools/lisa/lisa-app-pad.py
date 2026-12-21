#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisa-app-pad.py IN OUT LENGTH - IN with zeros after it to LENGTH bytes (tools/lisa/lisa-app.sh: lisaput.py replaces
# a file on a floppy only by one of the same length). A file longer than LENGTH is an error: there is no room.
import sys

data = open(sys.argv[1], 'rb').read()
want = int(sys.argv[3])
if len(data) > want:
    sys.exit('lisa-app-pad: %s is %d bytes and its place on the floppy %d' % (sys.argv[1], len(data), want))
open(sys.argv[2], 'wb').write(data + b'\0' * (want - len(data)))
