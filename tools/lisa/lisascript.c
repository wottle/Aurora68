/* SPDX-License-Identifier: MPL-2.0
 *
 * lisascript.c — lisarun's script mode (lisascript.h): a Lisa driven from a text file.
 *
 * Backstory (14 December 2026): written so that installing Lisa OS, and later building it with the Workshop,
 * can run unattended from one command (docs/29-lisa-source.md, section 3). One command a line; # starts a
 * comment. Times are the Lisa's own seconds (at --speed 4 they pass four times faster for the 68000, the
 * disks and the clock keep theirs). Screen positions are the Lisa's pixels, 720 by 364, from the top left
 * (or those of the larger screen a Lisa OS built for one has switched on: move, click, menu, drag, still, idle
 * and shot work there; until, expect, blink, mark and spot are for 720 by 364 and say so).
 *
 *   wait S                     let S seconds pass
 *   quiet S MAX                until neither disk has moved for S seconds (the ProFile read or written, the
 *                              floppy's motor on); fails after MAX seconds
 *   still S MAX                until the screen has not changed for S seconds
 *   idle S MAX                 both: Lisa OS waiting for someone
 *   busy MAX                   until a disk moves (from this line on); before idle at a start, where the boot
 *                              ROM's self-test can sit still for seconds before the disks are read
 *   until X Y W H FILE MAX     until the screen's W by H pixels at X,Y are as in FILE (a 720 by 364 PBM,
 *                              e.g. one written by shot)
 *   expect X Y W H FILE        the same, now, or the script fails
 *   move X Y                   the pointer to X,Y (the first move goes to the top left corner first, so the
 *                              pointer's place is known; then a few counts at a time, each lot only when
 *                              the Lisa has taken the one before: see pointerStep)
 *   home                       the next move, click or menu goes by the top left corner again: the pointer's
 *                              place is known afresh. Not while the button is down
 *   down / up                  the mouse button
 *   click X Y                  move, press, let go;  dclick X Y: a double click; without X Y, where the
 *                              pointer is
 *   menu X Y X2 Y2             press at X,Y (a menu's title), drag to X2,Y2 (its item), let go
 *   drag X Y X2 Y2             the same movement under its own name: an icon taken from X,Y to X2,Y2
 *   blink MAX                  the pointer onto something that blinks: the Office System's duplicate of an
 *                              icon blinks until it is moved, and where it lies differs from disk to disk;
 *                              fails if nothing on the screen has changed and changed back within MAX
 *                              seconds. Then down, move X Y, up takes it away
 *   mark                       remember the screen as it is
 *   spot                       the pointer onto what has come to the screen, or changed on it, since mark (the
 *                              top left one, if there are several): a disk's icon, which the Office System
 *                              puts where it lay when the disk was last used. Fails if nothing has
 *   key CODE[+CODE...]         press the keys together and let go; codes in hex as the Lisa Hardware Reference
 *                              Manual numbers them (7f is the Apple key, 7e Shift: key 7f+71 is Apple-2)
 *   type TEXT                  the rest of the line, typed as on a US Lisa keyboard (\n is Return)
 *   insert FILE [save OUT]     a floppy image (DiskCopy 4.2 or a bare 400 or 800 KB image) into the empty
 *                              drive, writable in memory; with save, written to OUT once Lisa OS has changed it,
 *                              when it comes out or at the end
 *   ejected MAX                until the drive is empty
 *   next [FILE]                FILE is the disk that follows the one in the drive: when the Lisa pushes that
 *                              one out by itself (a document that goes on on a second disk, and the Lisa asks
 *                              for it), FILE goes in two seconds later, as a person holding it would put it
 *                              in. Once only; next by itself takes the order back
 *   power                      press the soft power switch: Lisa OS puts everything away and turns itself off
 *   off MAX                    until the Lisa has turned its power off (after power, or a Shut Down)
 *   shot FILE                  the screen to FILE (PBM)
 *   cshot FILE                 the screen to FILE in its colours (PPM; 15 December 2026, lisa_board.h's colour plane)
 *   log TEXT                   TEXT to standard output, with the time
 *   end                        the script, and the run, end here
 * ${NAME} anywhere in a line is the environment variable NAME (a script names no disk of Apple's itself:
 * DISK1=... lisarun --script ...); a name not set stops the script before it starts.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lisascript.h"

#define MAX_ARGS 8
#define MAX_DISKS 16
#define STEP (1.0 / 100)

enum Verb {
    WAIT, QUIET, STILL, IDLE, UNTIL, EXPECT, MOVE, DOWN, UP, CLICK, DCLICK, MENU, KEY, TYPE, INSERT, EJECTED,
    SHOT, LOG, END, POWER, OFF, BUSY, DRAG, BLINK, NEXT, MARK, SPOT, HOME, CSHOT
};

static const struct {
    const char *name;
    int min_args, max_args;
} VERBS[] = {
    [WAIT] = {"wait", 1, 1}, [QUIET] = {"quiet", 2, 2}, [STILL] = {"still", 2, 2}, [IDLE] = {"idle", 2, 2},
    [UNTIL] = {"until", 6, 6}, [EXPECT] = {"expect", 5, 5}, [MOVE] = {"move", 2, 2}, [DOWN] = {"down", 0, 0},
    [UP] = {"up", 0, 0}, [CLICK] = {"click", 0, 2}, [DCLICK] = {"dclick", 0, 2}, [MENU] = {"menu", 4, 4},
    [KEY] = {"key", 1, 1}, [TYPE] = {"type", 0, 99}, [INSERT] = {"insert", 1, 3}, [EJECTED] = {"ejected", 1, 1},
    [SHOT] = {"shot", 1, 1}, [LOG] = {"log", 0, 99}, [END] = {"end", 0, 0}, [POWER] = {"power", 0, 0},
    [OFF] = {"off", 1, 1}, [BUSY] = {"busy", 1, 1}, [DRAG] = {"drag", 4, 4}, [BLINK] = {"blink", 1, 1},
    [NEXT] = {"next", 0, 1}, [MARK] = {"mark", 0, 0}, [SPOT] = {"spot", 0, 0},
    [HOME] = {"home", 0, 0}, [CSHOT] = {"cshot", 1, 1},
};

struct Line {
    int number;
    enum Verb verb;
    int argc;
    char *argv[MAX_ARGS];
    char *rest;                 /* type and log: the text after the verb */
    double num[6];
    uint8_t *picture;           /* until and expect: FILE's pixels, 90 bytes a row, read when the line runs (a
                                   picture written by an earlier shot of the same run will do) */
};

struct Disk {
    char *path, *save;
    uint8_t *file;
    uint32_t size;
    uint8_t *data, *tags;
    int sides;
    int dirty;
};

struct LisaScript {
    struct Line *lines;
    int count;
    int at;                     /* the line running */
    int phase;
    double started, until;
    /* what the disks and the screen last did */
    uint32_t io_seen;
    double io_moved;
    uint32_t screen_hash;
    double screen_moved;
    /* the pointer, in the Lisa's pixels from the top left corner */
    int known;
    int cx, cy;
    int tx, ty;
    int home_x, home_y;
    /* type: the next character, and whether Shift is down */
    int pos;
    int shifted;
    struct Disk disks[MAX_DISKS];
    int ndisks;
    int in_drive;               /* the disk in the drive, -1 none */
    uint8_t *blink_a, *blink_b; /* blink: the screen as it was, and as it was when it differed most */
    int blink_n;                /* in how many bytes that was */
    int held;                   /* looks since the controller was given counts it has not passed on */
    double blink_t;             /* when the first was taken */
    uint8_t *mark;              /* mark: the screen then */
    char *next;                 /* next: the disk that follows, 0 none */
    double next_at;             /* when it goes in, 0 while the one before it is still in the drive */
};

static double now(const struct LisaMachine *m)
{
    return (double)m->cycles / LISA_CPU_HZ;
}

static uint8_t *loadPicture(const char *path)
{
    FILE *f = fopen(path, "rb");
    char magic[3] = {0};
    int w = 0, h = 0;
    uint8_t *p;

    if (!f) {
        return 0;
    }
    if (fscanf(f, "%2s %d %d", magic, &w, &h) != 3 || strcmp(magic, "P4") || w != 720 || h != 364) {
        fclose(f);
        return 0;
    }
    fgetc(f);
    p = malloc(90 * 364);
    if (p && fread(p, 1, 90 * 364, f) != 90 * 364) {
        free(p);
        p = 0;
    }
    fclose(f);
    return p;
}

#define KEEP '\x1f'
static int expand(const char *in, char *out, size_t size, const char *path, int number);
static char *unkeep(char *text);

struct LisaScript *lisaScriptLoad(const char *path)
{
    FILE *f = fopen(path, "r");
    struct LisaScript *s;
    char raw[1024], buffer[2048];
    int number = 0;

    if (!f) {
        perror(path);
        return 0;
    }
    s = calloc(1, sizeof(*s));
    s->in_drive = -1;
    while (fgets(raw, sizeof(raw), f)) {
        char *text = buffer, *word;
        struct Line line = {0};
        size_t v;

        number++;
        raw[strcspn(raw, "\r\n")] = 0;
        if (raw[strspn(raw, " \t")] == '#') {
            continue;
        }
        if (!expand(raw, buffer, sizeof(buffer), path, number)) {
            fclose(f);
            return 0;
        }
        while (*text == ' ' || *text == '\t') {
            text++;
        }
        if (*text == 0 || *text == '#') {
            continue;
        }
        line.number = number;
        word = text;
        text += strcspn(text, " \t");
        if (*text) {
            *text++ = 0;
        }
        for (v = 0; v < sizeof(VERBS) / sizeof(VERBS[0]) && strcmp(VERBS[v].name, word); v++) {
        }
        if (v == sizeof(VERBS) / sizeof(VERBS[0])) {
            fprintf(stderr, "lisarun: %s line %d: no command \"%s\"\n", path, number, word);
            fclose(f);
            return 0;
        }
        line.verb = (enum Verb)v;
        line.rest = unkeep(strdup(text));
        if (line.verb != TYPE && line.verb != LOG) {
            char *save = 0, *token;

            for (token = strtok_r(text, " \t", &save); token; token = strtok_r(0, " \t", &save)) {
                if (line.argc == MAX_ARGS) {
                    break;
                }
                line.argv[line.argc++] = unkeep(strdup(token));
            }
            if (line.argc < VERBS[v].min_args || line.argc > VERBS[v].max_args ||
                (line.verb == INSERT && line.argc != 1 && (line.argc != 3 || strcmp(line.argv[1], "save"))) ||
                ((line.verb == CLICK || line.verb == DCLICK) && line.argc == 1)) {
                fprintf(stderr, "lisarun: %s line %d: %s takes other arguments (lisascript.c)\n", path, number, word);
                fclose(f);
                return 0;
            }
            for (int i = 0; i < line.argc && i < 6; i++) {
                line.num[i] = atof(line.argv[i]);
            }
        }
        s->lines = realloc(s->lines, sizeof(struct Line) * (size_t)(s->count + 1));
        s->lines[s->count++] = line;
    }
    fclose(f);
    return s;
}

/* ${NAME} from the environment, into out; 0 if a name is not set or the line gets too long. Spaces and tabs in a
   value become KEEP so a path with spaces stays one argument; unkeep() turns them back after the line is split. */
static int expand(const char *in, char *out, size_t size, const char *path, int number)
{
    size_t n = 0;

    while (*in) {
        if (in[0] == '$' && in[1] == '{') {
            const char *close = strchr(in, '}');
            char name[64];
            const char *value;

            if (!close || (size_t)(close - in - 2) >= sizeof(name)) {
                fprintf(stderr, "lisarun: %s line %d: an unfinished ${\n", path, number);
                return 0;
            }
            memcpy(name, in + 2, (size_t)(close - in - 2));
            name[close - in - 2] = 0;
            value = getenv(name);
            if (!value) {
                fprintf(stderr, "lisarun: %s line %d: ${%s} is not set\n", path, number, name);
                return 0;
            }
            while (*value && n + 1 < size) {
                out[n++] = (*value == ' ' || *value == '\t') ? KEEP : *value;
                value++;
            }
            in = close + 1;
        } else if (n + 1 < size) {
            out[n++] = *in++;
        } else {
            break;
        }
    }
    out[n] = 0;
    return n + 1 < size;
}

static char *unkeep(char *text)
{
    for (char *p = text; *p; p++) {
        if (*p == KEEP) {
            *p = ' ';
        }
    }
    return text;
}

static uint32_t screenHash(const struct LisaMachine *m)
{
    int w, h;
    const uint8_t *p = lisaScreen(m, &w, &h);
    uint32_t hash = 2166136261u;

    for (int i = 0; i < w / 8 * h; i++) {
        hash = (hash ^ p[i]) * 16777619u;
    }
    return hash;
}

static int screenMatches(const struct LisaMachine *m, const struct Line *line)
{
    int w, h;
    const uint8_t *p = lisaScreen(m, &w, &h);
    int x0 = (int)line->num[0], y0 = (int)line->num[1], x1 = x0 + (int)line->num[2], y1 = y0 + (int)line->num[3];

    if (w != 720 || h != 364) {
        return 0;
    }
    for (int y = y0 < 0 ? 0 : y0; y < y1 && y < h; y++) {
        for (int x = x0 < 0 ? 0 : x0; x < x1 && x < w; x++) {
            int at = y * 90 + x / 8, bit = 0x80 >> (x & 7);
            if ((p[at] & bit) != (line->picture[at] & bit)) {
                return 0;
            }
        }
    }
    return 1;
}

/* Where to take hold of what blinks, from the screen in its two states (720 by 364, 90 bytes a row): the top row
 * that differs, and eight pixels down from it the leftmost pixel that differs within two rows either way,
 * eight pixels in. An icon's blinking part is its whole shape, so that point lies in the topmost icon, and
 * in the leftmost of those that reach that height. 0 if the two are the same. (14 December 2026: written for
 * the software step of the one-command build, where each disk's window lays its icons out differently.) */
int lisaScriptBlinkSpot(const uint8_t *a, const uint8_t *b, int *x, int *y)
{
    int top = -1, left = -1;

    for (int i = 0; i < 90 * 364 && top < 0; i++) {
        if (a[i] != b[i]) {
            top = i / 90;
        }
    }
    if (top < 0) {
        return 0;
    }
    int at = top + 8 < 364 ? top + 8 : top;
    for (int row = at - 2; row <= at + 2; row++) {
        if (row < top || row >= 364) {
            continue;
        }
        for (int col = 0; col < 720 && (left < 0 || col < left); col++) {
            int byte = row * 90 + col / 8, bit = 0x80 >> (col & 7);
            if ((a[byte] ^ b[byte]) & bit) {
                left = col;
            }
        }
    }
    if (left < 0) {         /* nothing that low: the thing is less than eight rows high; its top row then */
        at = top;
        for (int col = 0; col < 720 && left < 0; col++) {
            int byte = at * 90 + col / 8, bit = 0x80 >> (col & 7);
            if ((a[byte] ^ b[byte]) & bit) {
                left = col;
            }
        }
    }
    *x = left + 8 < 720 ? left + 8 : left;
    *y = at;
    return 1;
}

/* the pointer a step nearer its target: 1 when it is there.
 *
 * Lisa OS takes the mouse's counts in lots, one each time the keyboard controller reports them, and turns each
 * lot into pixels by itself: across, a count is a pixel; down, a lot of n counts is (5n + 5) / 8 pixels,
 * rounded down (one count a pixel, three counts two), as long as the lot's counts across and down together
 * are no more than eight. Above eight the movement is taken for a sweep of the arm and scaled differently.
 * So what a move comes to depends on how the counts fall into lots. Until 14 December 2026 this sent two
 * counts every 10 ms and reckoned three counts for two pixels down: right to a few pixels in a few dozen
 * moves, which was enough for buttons and not enough for a menu's item or an icon 8 pixels high (a duplicate
 * let go on the ProFile's icon landed above or below it with the time of day). Now a lot is sent only when
 * the controller has passed the one before on, and is made of counts whose pixels are certain: up to four
 * across, and one (a pixel) or three (two pixels) down. A lot not taken after 400 looks is added to. */
static int pointerStep(struct LisaScript *s, struct LisaMachine *m)
{
    int dx, dy;

    if (m->cops.mouse_enabled && (m->cops.mouse_dx || m->cops.mouse_dy) && ++s->held < 400) {
        return 0;               /* not for ever: a Lisa that takes no counts would stop the script here */
    }
    s->held = 0;
    if (!s->known) {
        if (s->home_x == 0 && s->home_y == 0) {
            int w = 720, h = 364;

            lisaScreen(m, &w, &h);              /* further to the corner of a larger screen (--desktop) */
            s->home_x = 800 + (w > 720 ? w - 720 : 0);
            s->home_y = 600 + (h > 364 ? (h - 364) * 2 : 0);
        }
        dx = s->home_x > 4 ? 4 : s->home_x;
        dy = s->home_y > 4 ? 4 : s->home_y;
        lisaCopsMouseMove(&m->cops, -dx, -dy);
        s->home_x -= dx;
        s->home_y -= dy;
        if (s->home_x == 0 && s->home_y == 0) {
            s->known = 1;
            s->cx = 0;
            s->cy = 0;
        }
        return 0;
    }
    dx = s->tx - s->cx;
    dy = s->ty - s->cy;
    dx = dx > 4 ? 4 : dx < -4 ? -4 : dx;
    dy = dy > 2 ? 2 : dy < -2 ? -2 : dy;
    if (dx == 0 && dy == 0) {
        return 1;
    }
    if (lisaScreenTall(m)) {
        lisaCopsMouseMove(&m->cops, dx, dy == 2 ? 3 : dy == -2 ? -3 : dy);
    } else {
        lisaCopsMouseMove(&m->cops, dx, dy);    /* a larger screen of square pixels: a count is a pixel down too */
    }
    s->cx += dx;
    s->cy += dy;
    return 0;
}

static void aim(struct LisaScript *s, const struct LisaMachine *m, double x, double y)
{
    int w = 720, h = 364;

    lisaScreen(m, &w, &h);                      /* 720 by 364, or the larger screen Lisa OS has switched on */
    s->tx = (int)x < 0 ? 0 : (int)x > w - 1 ? w - 1 : (int)x;
    s->ty = (int)y < 0 ? 0 : (int)y > h - 1 ? h - 1 : (int)y;
}

/* ASCII to the Lisa's key codes (the Hardware Reference Manual's), with Shift where a US keyboard needs it */
static int asciiKey(int c, int *shift)
{
    static const char plain[] = "abcdefghijklmnopqrstuvwxyz1234567890 \n\t-=[]\\;',./`\b";
    static const uint8_t codes[] = {
        0x70, 0x6e, 0x6d, 0x7b, 0x60, 0x69, 0x6a, 0x6b, 0x53, 0x54, 0x55, 0x59, 0x58, 0x6f, 0x5f, 0x44, 0x75, 0x65,
        0x76, 0x66, 0x52, 0x6c, 0x77, 0x7a, 0x67, 0x79, 0x74, 0x71, 0x72, 0x73, 0x64, 0x61, 0x62, 0x63, 0x50, 0x51,
        0x5c, 0x48, 0x78, 0x40, 0x41, 0x56, 0x57, 0x42, 0x5a, 0x5b, 0x5d, 0x5e, 0x4c, 0x68, 0x45,
    };
    static const char shifted[] = "!@#$%^&*()_+{}|:\"<>?~";
    static const char base[] = "1234567890-=[]\\;',./`";
    const char *at;

    *shift = 0;
    if (c >= 'A' && c <= 'Z') {
        *shift = 1;
        c += 32;
    } else if (c != 0 && (at = strchr(shifted, c)) != 0) {
        *shift = 1;
        c = base[at - shifted];
    }
    at = c != 0 ? strchr(plain, c) : 0;
    return at ? codes[at - plain] : -1;
}

static struct Disk *diskFor(struct LisaScript *s, const char *path, const char *save)
{
    for (int i = 0; i < s->ndisks; i++) {
        if (!strcmp(s->disks[i].path, path)) {
            return &s->disks[i];
        }
    }
    if (s->ndisks == MAX_DISKS) {
        return 0;
    }
    struct Disk *d = &s->disks[s->ndisks];
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    d->file = malloc(900000);
    d->size = (uint32_t)fread(d->file, 1, 900000, f);
    fclose(f);
    d->sides = lisaSonyImage(d->file, d->size, &d->data, &d->tags);
    if (!d->sides) {
        free(d->file);
        return 0;
    }
    d->path = strdup(path);
    d->save = save ? strdup(save) : 0;
    s->ndisks++;
    return d;
}

static void diskSave(struct Disk *d)
{
    FILE *f;

    if (!d->save || !d->dirty) {
        return;
    }
    if (d->file[0] < 64 && d->file[82] == 1) {
        lisaSonyDc42Checksums(d->file);
    }
    f = fopen(d->save, "wb");
    if (!f || fwrite(d->file, 1, d->size, f) != d->size) {
        fprintf(stderr, "lisarun: cannot write %s\n", d->save);
    }
    if (f) {
        fclose(f);
    }
    d->dirty = 0;
}

static int diskIn(struct LisaScript *s, struct LisaMachine *m, const char *path, const char *save)
{
    struct Disk *d = diskFor(s, path, save);

    if (!d) {
        return 0;
    }
    lisaSonyInsert(&m->fdc.drive, d->data, d->tags, d->sides, 1);
    m->fdc.drive.changed = 0;
    s->in_drive = (int)(d - s->disks);
    printf("lisarun: %.1f s: %s in the drive\n", now(m), d->path);
    return 1;
}

/* what goes on whatever the line: the disks' and the screen's last change, a disk coming out, the next going in */
static void watch(struct LisaScript *s, struct LisaMachine *m)
{
    double t = now(m);
    uint32_t io = m->profile.reads + m->profile.writes;
    uint32_t hash = screenHash(m);

    if (io != s->io_seen || m->fdc.drive.motor) {
        s->io_seen = io;
        s->io_moved = t;
    }
    if (hash != s->screen_hash) {
        s->screen_hash = hash;
        s->screen_moved = t;
    }
    if (s->in_drive >= 0) {
        struct Disk *d = &s->disks[s->in_drive];

        if (m->fdc.drive.changed) {
            d->dirty = 1;
        }
        if (!m->fdc.drive.inserted) {
            printf("lisarun: %.1f s: %s came out\n", t, d->path);
            diskSave(d);
            s->in_drive = -1;
            if (s->next) {
                s->next_at = t + 2;
            }
        }
    } else if (s->next && s->next_at != 0 && t >= s->next_at && !m->fdc.drive.inserted) {
        if (!diskIn(s, m, s->next, 0)) {
            fprintf(stderr, "lisarun: next: %s is not a 400 or 800 KB disk image\n", s->next);
        }
        free(s->next);
        s->next = 0;
        s->next_at = 0;
    }
}

static int fail(const struct Line *line, const char *why, double t)
{
    fprintf(stderr, "lisarun: script line %d (%s): %s at %.1f s\n", line->number, VERBS[line->verb].name, why, t);
    return -1;
}

/* one step of the line running: 0 not done, 1 done, -1 failed */
static int lineStep(struct LisaScript *s, struct LisaMachine *m, struct Line *line)
{
    double t = now(m), since = t - s->started;
    int shift, code;

    switch (line->verb) {
    case WAIT:
        return since >= line->num[0];
    case QUIET:
    case STILL:
    case IDLE: {
        int io_ok = line->verb == STILL || t - s->io_moved >= line->num[0];
        int screen_ok = line->verb == QUIET || t - s->screen_moved >= line->num[0];

        if (io_ok && screen_ok && since >= line->num[0]) {
            return 1;
        }
        return since > line->num[1] ? fail(line, "still busy", t) : 0;
    }
    case BUSY:
        if (s->io_moved > s->started) {
            return 1;
        }
        return since > line->num[0] ? fail(line, "no disk moved", t) : 0;
    case UNTIL:
    case EXPECT:
        if (!line->picture) {
            line->picture = loadPicture(line->argv[4]);
            if (!line->picture) {
                return fail(line, "the picture is not a 720 by 364 PBM", t);
            }
        }
        if (line->verb == EXPECT) {
            return screenMatches(m, line) ? 1 : fail(line, "the screen does not match", t);
        }
        if (screenMatches(m, line)) {
            return 1;
        }
        return since > line->num[5] ? fail(line, "the screen never matched", t) : 0;
    case MOVE:
        if (s->phase == 0) {
            aim(s, m, line->num[0], line->num[1]);
            s->phase = 1;
        }
        return pointerStep(s, m);
    case DOWN:
    case UP:
        lisaCopsMouseButton(&m->cops, line->verb == DOWN);
        return 1;
    case CLICK:
    case DCLICK:
        switch (s->phase) {
        case 0:
            if (line->argc) {
                aim(s, m, line->num[0], line->num[1]);
            }
            s->phase = 1;
            return 0;
        case 1:
            if (pointerStep(s, m)) {
                s->phase = 2;
                s->until = t + 0.3;
            }
            return 0;
        case 2:
        case 4:
            if (t >= s->until) {
                lisaCopsMouseButton(&m->cops, 1);
                s->phase++;
                s->until = t + 0.1;
            }
            return 0;
        case 3:
        case 5:
            if (t >= s->until) {
                lisaCopsMouseButton(&m->cops, 0);
                /* 19 December 2026: the second press of a double click 0.15 s after the first, not 0.2: the Office
                 * System counts a double click only when the presses are about 0.15 s apart or less (tried from
                 * 0.15 to 0.5 s at --speed 1, 4 and 16: the same at every speed) */
                s->until = t + (s->phase == 3 ? 0.05 : 0.3);
                s->phase = s->phase == 3 && line->verb == DCLICK ? 4 : 6;
            }
            return 0;
        default:
            return t >= s->until;
        }
    case BLINK: {
        int w, h;
        const uint8_t *p = lisaScreen(m, &w, &h);

        if (w != 720 || h != 364) {
            return fail(line, "the screen is not 720 by 364", t);
        }
        if (!s->blink_a) {
            s->blink_a = malloc(90 * 364);
            s->blink_b = malloc(90 * 364);
        }
        switch (s->phase) {
        case 0:             /* the screen as it is */
            memcpy(s->blink_a, p, 90 * 364);
            s->blink_n = 0;
            s->blink_t = t;
            s->phase = 1;
            break;
        case 1: {           /* until it is as it was again, keeping the state that differed most: the Lisa
                             * draws a blink in parts, and a look may fall between two of them */
            int n = 0;

            for (int i = 0; i < 90 * 364; i++) {
                n += s->blink_a[i] != p[i];
            }
            if (n > s->blink_n) {
                memcpy(s->blink_b, p, 90 * 364);
                s->blink_n = n;
            } else if (!n && s->blink_n) {
                int x, y;

                lisaScriptBlinkSpot(s->blink_a, s->blink_b, &x, &y);
                printf("lisarun: %.1f s: something blinks at %d,%d\n", t, x, y);
                aim(s, m, x, y);
                s->phase = 3;
            } else if (t - s->blink_t > 3) {
                s->phase = 0;   /* it never came back: that first look was between two parts, or
                                 * something else changed. From the start */
            }
            break;
        }
        default:
            return pointerStep(s, m);
        }
        return since > line->num[0] ? fail(line, "nothing blinked", t) : 0;
    }
    case MARK:
    case SPOT: {
        int w, h, x, y;
        const uint8_t *p = lisaScreen(m, &w, &h);

        if (w != 720 || h != 364) {
            return fail(line, "the screen is not 720 by 364", t);
        }
        if (line->verb == MARK) {
            if (!s->mark) {
                s->mark = malloc(90 * 364);
            }
            memcpy(s->mark, p, 90 * 364);
            return 1;
        }
        if (s->phase == 0) {
            if (!s->mark) {
                return fail(line, "no mark before it", t);
            }
            if (!lisaScriptBlinkSpot(s->mark, p, &x, &y)) {
                return fail(line, "nothing has changed since the mark", t);
            }
            printf("lisarun: %.1f s: something new at %d,%d\n", t, x, y);
            aim(s, m, x, y);
            s->phase = 1;
        }
        return pointerStep(s, m);
    }
    case MENU:
    case DRAG:
        switch (s->phase) {
        case 0:
            aim(s, m, line->num[0], line->num[1]);
            s->phase = 1;
            return 0;
        case 1:
            if (pointerStep(s, m)) {
                lisaCopsMouseButton(&m->cops, 1);
                s->phase = 2;
                s->until = t + 0.4;
            }
            return 0;
        case 2:
            if (t >= s->until) {
                aim(s, m, line->num[2], line->num[3]);
                s->phase = 3;
            }
            return 0;
        case 3:
            if (pointerStep(s, m)) {
                s->phase = 4;
                s->until = t + 0.3;
            }
            return 0;
        case 4:
            if (t >= s->until) {
                lisaCopsMouseButton(&m->cops, 0);
                s->phase = 5;
                s->until = t + 0.3;
            }
            return 0;
        default:
            return t >= s->until;
        }
    case KEY: {
        char *p = line->argv[0];
        uint8_t codes[8];
        int n = 0;

        while (*p && n < 8) {
            codes[n++] = (uint8_t)strtoul(p, &p, 16);
            if (*p == '+') {
                p++;
            }
        }
        if (s->phase == 0) {
            for (int i = 0; i < n; i++) {
                lisaCopsKey(&m->cops, codes[i], 1);
            }
            s->phase = 1;
            s->until = t + 0.2;
        } else if (s->phase == 1 && t >= s->until) {
            for (int i = n - 1; i >= 0; i--) {
                lisaCopsKey(&m->cops, codes[i], 0);
            }
            s->phase = 2;
            s->until = t + 0.2;
        } else if (s->phase == 2) {
            return t >= s->until;
        }
        return 0;
    }
    case TYPE: {
        const char *text = line->rest;

        if (t < s->until) {
            return 0;
        }
        if (s->phase == 1) {                    /* a key is down: let it go */
            int c = text[s->pos] == '\\' && text[s->pos + 1] == 'n' ? '\n' : text[s->pos];

            code = asciiKey(c, &shift);
            lisaCopsKey(&m->cops, (uint8_t)code, 0);
            if (s->shifted) {
                lisaCopsKey(&m->cops, 0x7e, 0);
                s->shifted = 0;
            }
            s->pos += c == '\n' && text[s->pos] == '\\' ? 2 : 1;
            s->phase = 0;
            s->until = t + 0.08;
            return 0;
        }
        if (text[s->pos] == 0) {
            return 1;
        }
        code = asciiKey(text[s->pos] == '\\' && text[s->pos + 1] == 'n' ? '\n' : text[s->pos], &shift);
        if (code < 0) {
            return fail(line, "a character with no key", t);
        }
        if (shift) {
            lisaCopsKey(&m->cops, 0x7e, 1);
            s->shifted = 1;
        }
        lisaCopsKey(&m->cops, (uint8_t)code, 1);
        s->phase = 1;
        s->until = t + 0.08;
        return 0;
    }
    case INSERT: {
        if (m->fdc.drive.inserted) {
            return fail(line, "a disk is in the drive (wait for it with ejected)", t);
        }
        if (!diskIn(s, m, line->argv[0], line->argc == 3 ? line->argv[2] : 0)) {
            return fail(line, "not a 400 or 800 KB disk image", t);
        }
        return 1;
    }
    case HOME:
        s->known = 0;
        s->home_x = 0;
        s->home_y = 0;
        return 1;
    case NEXT:
        free(s->next);
        s->next = line->argc ? strdup(line->argv[0]) : 0;
        s->next_at = 0;
        return 1;
    case EJECTED:
        if (!m->fdc.drive.inserted) {
            return 1;
        }
        return since > line->num[0] ? fail(line, "the disk stayed in", t) : 0;
    case SHOT: {
        int w, h;
        const uint8_t *p = lisaScreen(m, &w, &h);
        FILE *f = fopen(line->argv[0], "wb");

        if (!f) {
            return fail(line, "cannot write the picture", t);
        }
        fprintf(f, "P4\n%d %d\n", w, h);
        fwrite(p, 1, (size_t)(w / 8 * h), f);
        fclose(f);
        return 1;
    }
    case CSHOT: {
        int w, h;
        const uint8_t *p = lisaScreen(m, &w, &h);
        const uint16_t *plane = lisaColourPlane(m, w, h);
        const uint32_t *palette = lisaColourPalette(m);
        FILE *f = fopen(line->argv[0], "wb");

        if (!f) {
            return fail(line, "cannot write the picture", t);
        }
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int bit = (p[y * (w / 8) + x / 8] >> (7 - (x & 7))) & 1;
                uint32_t rgb = plane != 0 ? lisaColourOf(palette, plane[y * w + x], bit) : bit ? 0 : 0xffffff;

                fputc((int)(rgb >> 16), f);
                fputc((int)(rgb >> 8) & 0xff, f);
                fputc((int)rgb & 0xff, f);
            }
        }
        fclose(f);
        return 1;
    }
    case LOG:
        printf("lisarun: %.1f s: %s\n", t, line->rest);
        return 1;
    case POWER:
        lisaCopsPowerButton(&m->cops);
        return 1;
    case OFF:
        if (!m->cops.power) {
            printf("lisarun: %.1f s: the Lisa has turned itself off\n", t);
            return 1;
        }
        return since > line->num[0] ? fail(line, "the Lisa stayed on", t) : 0;
    case END:
        return 1;
    }
    return 1;
}

int lisaScriptStep(struct LisaScript *s, struct LisaMachine *m)
{
    watch(s, m);
    while (s->at < s->count) {
        struct Line *line = &s->lines[s->at];
        int r;

        if (line->verb == END) {
            printf("lisarun: %.1f s: the script ends at line %d\n", now(m), line->number);
            s->at = s->count;
            return 1;
        }
        r = lineStep(s, m, line);
        if (r < 0) {
            return -1;
        }
        if (r == 0) {
            return 0;
        }
        s->at++;
        s->phase = 0;
        s->pos = 0;
        s->started = now(m);
        s->until = 0;
        /* commands that take no time run in the same step; the rest start on the next */
        if (line->verb != DOWN && line->verb != UP && line->verb != LOG && line->verb != SHOT && line->verb != CSHOT &&
                line->verb != INSERT && line->verb != NEXT && line->verb != MARK && line->verb != HOME) {
            return 0;
        }
    }
    printf("lisarun: %.1f s: the script has ended\n", now(m));
    return 1;
}

void lisaScriptFinish(struct LisaScript *s, struct LisaMachine *m)
{
    lisaSonyFlush(&m->fdc.drive);
    if (s->in_drive >= 0 && m->fdc.drive.changed) {
        s->disks[s->in_drive].dirty = 1;
    }
    for (int i = 0; i < s->ndisks; i++) {
        diskSave(&s->disks[i]);
    }
}
