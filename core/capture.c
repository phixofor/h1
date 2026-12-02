/* Capture: the ring of what was played, and the notes taken back out of it (capture.h). MIT, as h1. */
#include "capture.h"

void cap_clear(Cap *c) { c->n = 0; }

void cap_put(Cap *c, uint32_t t, int note, int on, int vel, int part, int pos)
{
    CapEv *e = &c->ev[c->n % CAP_N];
    e->t = t;
    e->pos = (uint16_t)(pos >= 0 && pos < (int)CAP_NOPOS ? pos : (int)CAP_NOPOS);
    e->note = (uint8_t)(note & 127);
    e->on = (uint8_t)(on ? 1 : 0);
    e->vel = (uint8_t)(on ? (vel < 1 ? 1 : vel > 127 ? 127 : vel) : 0);
    e->part = (uint8_t)part;
    e->rsv[0] = e->rsv[1] = 0;
    c->n++;
}

static uint32_t first(const Cap *c) { return c->n > CAP_N ? c->n - CAP_N : 0u; }

#define HELD(b, n) ((b)[(n) >> 5] >> ((n) & 31) & 1u)
#define SET(b, n) ((b)[(n) >> 5] |= 1u << ((n) & 31))
#define UNSET(b, n) ((b)[(n) >> 5] &= ~(1u << ((n) & 31)))

int cap_phrase(const Cap *c, uint32_t gap, uint32_t after, uint32_t *from)
{
    uint32_t held[4] = {0, 0, 0, 0}, i, quiet = 0;
    int nheld = 0, found = 0, ever = 0;
    for (i = first(c); i < c->n; i++) {
        const CapEv *e = &c->ev[i % CAP_N];
        if (e->t < after)
            continue;
        if (e->on) {
            if (!nheld && (!ever || e->t - quiet >= gap)) {
                *from = e->t;
                found = 1;
            }
            ever = 1;
            if (!HELD(held, e->note)) {
                SET(held, e->note);
                nheld++;
            }
        } else if (HELD(held, e->note)) {
            UNSET(held, e->note);
            if (--nheld == 0)
                quiet = e->t;
        }
    }
    return found;
}

int cap_take(const Cap *c, uint32_t from, uint32_t now, int pos_now, int need_pos,
             void (*emit)(const CapEv *e, void *ctx), void *ctx)
{
    uint32_t open[4] = {0, 0, 0, 0}, i;
    int n, notes = 0;
    CapEv off;
    for (i = first(c); i < c->n; i++) {
        const CapEv *e = &c->ev[i % CAP_N];
        if (e->t < from || (need_pos && e->pos == CAP_NOPOS))
            continue;
        if (e->on) {
            if (HELD(open, e->note)) {           /* (on again without an off between: the first ends here) */
                off = *e;
                off.on = off.vel = 0;
                emit(&off, ctx);
            }
            notes++;
            SET(open, e->note);
            emit(e, ctx);
        } else if (HELD(open, e->note)) {
            UNSET(open, e->note);
            emit(e, ctx);
        }
    }
    for (n = 0; n < 128; n++)                    /* still held: the note ends now */
        if (HELD(open, n)) {
            off.t = now;
            off.pos = (uint16_t)(pos_now >= 0 && pos_now < (int)CAP_NOPOS ? pos_now : (int)CAP_NOPOS);
            off.note = (uint8_t)n;
            off.on = off.vel = 0;
            off.part = 0;
            off.rsv[0] = off.rsv[1] = 0;
            emit(&off, ctx);
        }
    return notes;
}
