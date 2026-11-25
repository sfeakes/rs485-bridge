#pragma once
/* Byte-at-a-time frame tracker for Jandy (DLE STX .. DLE ETX, DLE NUL escape)
 * and Pentair (FF 00 FF A5 hdr, length byte at index 8) frames.
 * Based on the framing rules in AqualinkD's aq_serial.c get_packet().
 * The tracker never validates checksums (real buses contain known bad ones). */
#include <stdint.h>
#include <stdbool.h>

typedef enum { TP_NONE = 0, TP_JANDY, TP_PENTAIR } tproto_t;
typedef enum { TEV_NONE = 0, TEV_START, TEV_DEST, TEV_END, TEV_ABORT } tev_t;

typedef struct {
    tproto_t proto;      /* TP_NONE while hunting for a start sequence */
    uint8_t  jhunt;      /* 1 = previous byte was DLE */
    uint8_t  phunt;      /* Pentair preamble match count 0..3 */
    bool     last_dle;   /* Jandy: previous in-frame byte was an unescaped DLE */
    bool     dest_seen;
    uint8_t  dest;
    uint16_t idx;        /* bytes of the current frame consumed so far */
    uint16_t plen;       /* Pentair: total frame length once known */
} tracker_t;

void tracker_reset(tracker_t *t);
/* Feeds one byte. Writes up to 2 events (in order) into ev[], returns the count.
 *  TEV_START : this byte completed the start sequence (Jandy DLE STX, Pentair FF 00 FF A5)
 *  TEV_DEST  : this byte is the destination ID (t->dest)
 *  TEV_END   : this byte was the last byte of the frame
 *  TEV_ABORT : the frame in progress was abandoned (restart or overlong) */
int  tracker_feed(tracker_t *t, uint8_t b, tev_t ev[2]);
static inline bool tracker_in_frame(const tracker_t *t) { return t->proto != TP_NONE; }
