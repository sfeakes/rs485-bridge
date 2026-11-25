#include "tracker.h"
#include <string.h>

#define DLE 0x10
#define STX 0x02
#define ETX 0x03
#define JANDY_MAX_LEN   300

void tracker_reset(tracker_t *t) { memset(t, 0, sizeof *t); }

static void start_jandy(tracker_t *t)
{
    t->proto = TP_JANDY; t->idx = 2; t->last_dle = false;
    t->dest_seen = false; t->jhunt = 0; t->phunt = 0;
}

static void start_pentair(tracker_t *t)
{
    t->proto = TP_PENTAIR; t->idx = 4; t->plen = 0;
    t->dest_seen = false; t->jhunt = 0; t->phunt = 0;
}

static void to_hunting(tracker_t *t)
{
    t->proto = TP_NONE; t->jhunt = 0; t->phunt = 0; t->last_dle = false; t->idx = 0; t->plen = 0;
}

int tracker_feed(tracker_t *t, uint8_t b, tev_t ev[2])
{
    int n = 0;

    if (t->proto == TP_JANDY) {
        uint16_t i = t->idx++;
        if (t->last_dle) {
            t->last_dle = false;
            if (b == 0x00) {
                /* DLE NUL = literal DLE */
            } else if (b == ETX) {
                ev[n++] = TEV_END;
                to_hunting(t);
                return n;
            } else if (b == STX) {
                /* new frame started before the old one ended */
                ev[n++] = TEV_ABORT;
                start_jandy(t);
                ev[n++] = TEV_START;
                return n;
            } else if (b == DLE) {
                t->last_dle = true;
            }
        } else if (b == DLE) {
            t->last_dle = true;
        }
        if (i == 2 && !t->dest_seen) {
            t->dest = b; t->dest_seen = true;
            ev[n++] = TEV_DEST;
        }
        if (t->idx >= JANDY_MAX_LEN) {
            ev[n++] = TEV_ABORT;
            to_hunting(t);
        }
        return n;
    }

    if (t->proto == TP_PENTAIR) {
        uint16_t i = t->idx++;
        if (i == 5) {                       /* FF 00 FF A5 ver DEST SRC CMD LEN ... */
            t->dest = b; t->dest_seen = true;
            ev[n++] = TEV_DEST;
        }
        if (i == 8) t->plen = (uint16_t)(9 + b + 2);
        if (t->plen && t->idx >= t->plen) {
            ev[n++] = TEV_END;
            to_hunting(t);
        }
        return n;
    }

    /* Hunting for a start sequence (Jandy and Pentair in parallel) */
    if (t->jhunt == 1) {
        if (b == STX) {
            start_jandy(t);
            ev[n++] = TEV_START;
            return n;
        }
        t->jhunt = (b == DLE) ? 1 : 0;
    } else if (b == DLE) {
        t->jhunt = 1;
    }

    switch (t->phunt) {
    case 0: if (b == 0xFF) t->phunt = 1; break;
    case 1: if (b == 0x00) t->phunt = 2; else if (b != 0xFF) t->phunt = 0; break;
    case 2: t->phunt = (b == 0xFF) ? 3 : 0; break;
    case 3:
        if (b == 0xA5) { start_pentair(t); ev[n++] = TEV_START; return n; }
        t->phunt = (b == 0xFF) ? 1 : 0;
        break;
    }
    return n;
}
