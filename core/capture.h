/* Capture: every note played without REC is kept for a while, so a take can be made afterwards (like Ableton
 * Note's Capture). Portable C99, no libc, no malloc, nothing of h1's: the caller owns the clock and decides
 * what a take becomes. MIT, as h1.
 *
 * Time is the caller's ticks, rising (h1: 96 a quarter note, running whether anything plays or not). Each event
 * may also carry where a loop was when it was played (pos), so notes played along with a loop can go back where
 * they were heard. */
#pragma once
#include <stdint.h>

#define CAP_N 256                                /* events kept: 128 notes, 3 KB (the FM-1 has little RAM to spare) */
#define CAP_NOPOS 0xFFFFu

typedef struct CapEv {
    uint32_t t;                                  /* the caller's ticks */
    uint16_t pos;                                /* where the loop was, or CAP_NOPOS */
    uint8_t note, on, vel, part, rsv[2];
} CapEv;

typedef struct Cap {
    CapEv ev[CAP_N];
    uint32_t n;                                  /* events ever put; the last CAP_N are kept */
} Cap;

void cap_clear(Cap *c);
/* a note played: pos 0..65534 in a loop, or -1 (none) */
void cap_put(Cap *c, uint32_t t, int note, int on, int vel, int part, int pos);
/* where the last phrase starts: the first note-on after a silence (no note held) of at least gap ticks, or the
 * oldest kept, and no earlier than after. 0: no note-on at or after 'after' */
int cap_phrase(const Cap *c, uint32_t gap, uint32_t after, uint32_t *from);
/* The notes from 'from' on, in order of time, each note-on with its note-off, handed to emit: a note-off whose
 * note-on came before 'from' is left out, a note still held gets a note-off at now (and pos_now). With need_pos,
 * events played with no loop under them are left out the same way. Returns the notes handed out. */
int cap_take(const Cap *c, uint32_t from, uint32_t now, int pos_now, int need_pos,
             void (*emit)(const CapEv *e, void *ctx), void *ctx);
