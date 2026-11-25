#include "bridge_core.h"
#include "tracker.h"
#include "logbuf.h"
#include <string.h>

#define FRAME_GAP_US  25000     /* abandon a frame if the sender goes quiet this long */
#define FBUF_MAX      320
#define RBUF_MAX      320
#define CAP_MAX       320

typedef enum { S_IDLE, S_FWD_REQ, S_REPLY_WAIT, S_REPLY_HOLD, S_RELAY, S_DISCARD } st_t;
static const char *const st_names[] = {
    "idle", "forwarding request", "waiting for reply", "holding reply", "relaying reply", "draining VSP bus"
};

static const bridge_hw_ops_t *hw;
static br_cfg_t        cfg;
static bridge_stats_t  stats;

static tracker_t trk[2];
static int64_t   last_rx_us[2];
static int64_t   tx_busy_until[2];     /* estimated end of our own transmission (echo guard) */
static st_t      st;
static int64_t   st_since;

/* master-side frame capture + forwarding */
static uint8_t  fbuf[FBUF_MAX];
static uint16_t flen;
static int64_t  fstart_us;
static bool     fwd_active;
static uint8_t  fact;
static tproto_t fproto;

/* request / reply tracking */
static int64_t  req_end_us;
static bool     master_moved_on;
static uint8_t  req_proto;             /* br_proto_t of the forwarded request */
static uint8_t  rbuf[RBUF_MAX];
static uint16_t rlen;
static int64_t  release_us;

/* VSP-side burst capture (for the log) */
static uint8_t  cap2[CAP_MAX];
static uint16_t cap2_len;
static int64_t  cap2_start;
static uint8_t  cap2_act;

static int64_t  last_frame_end_us;

/* ---------------------------------------------------------------- helpers */

static void set_state(st_t s, int64_t now) { st = s; st_since = now; }
static int64_t idle_gap_us(void) { return (int64_t)cfg.bus2_idle_gap_ms * 1000; }

static void tx(int bus, const uint8_t *d, size_t n, int64_t now)
{
    if (cfg.mode != MODE_BRIDGE || n == 0) return;
    int64_t base = tx_busy_until[bus] > now ? tx_busy_until[bus] : now;
    tx_busy_until[bus] = base + (int64_t)n * BR_BYTE_US;
    hw->tx(bus, d, n);
}

static void record(int bus, uint8_t act, int64_t start, int64_t end, const uint8_t *d, uint16_t n)
{
    uint32_t gap = (last_frame_end_us && start > last_frame_end_us) ? (uint32_t)(start - last_frame_end_us) : 0;
    if (end > last_frame_end_us) last_frame_end_us = end;
    logbuf_add((uint8_t)(bus + 1), act, start, end, d, n, gap);
}

static bool vsp_recently_active(int64_t t)
{
    return last_rx_us[BUS_V] && (t - last_rx_us[BUS_V]) < idle_gap_us();
}

static void stat_latency(int64_t lat)
{
    uint32_t l = lat > 0 ? (uint32_t)lat : 0;
    stats.lat_last_us = l;
    if (!stats.lat_n || l < stats.lat_min_us) stats.lat_min_us = l;
    if (l > stats.lat_max_us) stats.lat_max_us = l;
    stats.lat_sum_us += l;
    stats.lat_n++;
}

/* ------------------------------------------------- master side (bus 0) */

static void m_begin(tproto_t p, int64_t t)
{
    static const uint8_t jp[] = { 0x10, 0x02 };
    static const uint8_t pp[] = { 0xFF, 0x00, 0xFF, 0xA5 };
    if (p == TP_JANDY) { memcpy(fbuf, jp, sizeof jp); flen = sizeof jp; }
    else               { memcpy(fbuf, pp, sizeof pp); flen = sizeof pp; }
    fproto     = p;
    fstart_us  = t - (int64_t)(flen - 1) * BR_BYTE_US;
    fwd_active = false;
    fact       = ACT_DROP;
}

static void m_decide(uint8_t dest, int64_t t)
{
    uint8_t p = (fproto == TP_JANDY) ? PROTO_JANDY : PROTO_PENTAIR;
    if (p != cfg.proto || dest != cfg.id) { fact = ACT_DROP; return; }

    stats.req_match++;
    if (cfg.mode == MODE_SNIFF) { fact = ACT_SNIFF; return; }

    if (st == S_RELAY || st == S_DISCARD || st == S_REPLY_HOLD || vsp_recently_active(t)) {
        fact = ACT_DROP_BUSY;
        stats.req_drop_busy++;
        return;
    }
    if (st == S_REPLY_WAIT) stats.no_reply++;     /* previous request never got an answer */

    req_proto  = p;
    fwd_active = true;
    fact       = ACT_FWD;
    set_state(S_FWD_REQ, t);
    tx(BUS_V, fbuf, flen, t);                     /* everything buffered so far, including dest */
}

/* t = arrival time of the last byte of the frame */
static void m_finish(int64_t t, bool aborted)
{
    uint8_t act = fact;
    if (aborted) act = (fact == ACT_FWD) ? ACT_FWD_ABORT : ACT_ABORT;

    stats.m_frames++;
    if (fact == ACT_DROP) stats.m_dropped++;
    if (cfg.log_all || fact != ACT_DROP || aborted)
        record(BUS_M, act, fstart_us, t, fbuf, flen);

    if (fwd_active) {
        if (aborted) {
            stats.req_aborted++;
            set_state(S_DISCARD, t);
        } else {
            stats.req_fwd++;
            req_end_us      = t;
            master_moved_on = false;
            rlen            = 0;
            set_state(S_REPLY_WAIT, t);
        }
    }
    fwd_active = false;
    flen = 0;
}

static void rx_master(uint8_t b, int64_t t)
{
    /* Any non-NUL byte from the master after our forwarded request means it has moved on. */
    if ((st == S_REPLY_WAIT || st == S_REPLY_HOLD) && b != 0x00) master_moved_on = true;

    tev_t ev[2];
    bool was_in = tracker_in_frame(&trk[BUS_M]);
    int n = tracker_feed(&trk[BUS_M], b, ev);

    bool has_start = false, has_abort = false;
    for (int i = 0; i < n; i++) {
        if (ev[i] == TEV_START) has_start = true;
        if (ev[i] == TEV_ABORT) has_abort = true;
    }
    if (has_abort && was_in) m_finish(t, true);
    if (has_start) {
        m_begin(trk[BUS_M].proto, t);
        return;
    }
    if (!was_in || has_abort) return;

    if (flen < FBUF_MAX) fbuf[flen++] = b;

    bool wrote = false;
    for (int i = 0; i < n; i++) {
        if (ev[i] == TEV_DEST) { m_decide(trk[BUS_M].dest, t); wrote = fwd_active; }
    }
    if (fwd_active && !wrote) tx(BUS_V, &b, 1, t);     /* cut-through: pass the byte straight on */
    for (int i = 0; i < n; i++) {
        if (ev[i] == TEV_END) m_finish(t, false);
    }
}

/* -------------------------------------------------- VSP side (bus 1) */

static bool may_relay(int64_t now)
{
    const br_policy_t *p = &cfg.pol[req_proto];
    if (tracker_in_frame(&trk[BUS_M])) return false;          /* master is mid-frame */
    if (p->drop_late) {
        if (master_moved_on) return false;
        if ((now - req_end_us) > (int64_t)p->cutoff_ms * 1000) return false;
    }
    return true;
}

static void try_release(int64_t now, bool force)
{
    if (st != S_REPLY_HOLD) return;
    if (now < release_us) return;
    if (!force && rlen < cfg.reply_lead_bytes) return;

    if (!may_relay(now)) {
        stats.replies_late++;
        cap2_act = ACT_LATE;
        set_state(S_DISCARD, now);
        return;
    }
    uint32_t lag = (uint32_t)(now - req_end_us);
    stats.lag_last_us = lag;
    if (lag > stats.lag_max_us) stats.lag_max_us = lag;

    tx(BUS_M, rbuf, rlen, now);
    stats.relay_bytes += rlen;
    set_state(S_RELAY, now);
}

static void rx_vsp(uint8_t b, int64_t t)
{
    if (cap2_len == 0) {
        cap2_start = t;
        if (cfg.mode == MODE_SNIFF)      cap2_act = ACT_SNIFF;
        else if (st == S_REPLY_WAIT)     cap2_act = ACT_RELAY;
        else if (st == S_DISCARD)        cap2_act = ACT_LATE;
        else                             cap2_act = ACT_UNSOL;
    }
    if (cap2_len < CAP_MAX) cap2[cap2_len++] = b;

    tev_t ev[2];
    tracker_feed(&trk[BUS_V], b, ev);       /* only used to know when a reply frame is complete */

    switch (st) {
    case S_REPLY_WAIT:
        stat_latency(t - req_end_us);
        release_us = t + (int64_t)cfg.reply_delay_ms * 1000;
        rlen = 0;
        rbuf[rlen++] = b;
        set_state(S_REPLY_HOLD, t);
        try_release(t, false);
        break;
    case S_REPLY_HOLD:
        if (rlen < RBUF_MAX) rbuf[rlen++] = b;
        try_release(t, false);
        break;
    case S_RELAY:
        tx(BUS_M, &b, 1, t);
        stats.relay_bytes++;
        break;
    default:
        if (cfg.mode == MODE_BRIDGE) stats.unsol_bytes++;
        break;
    }
}

/* ------------------------------------------------------------ public API */

void core_rx(int bus, uint8_t b, int64_t t)
{
    if (t < tx_busy_until[bus]) { stats.echo_ignored++; return; }   /* our own transmission */
    last_rx_us[bus] = t;
    if (bus == BUS_M) { stats.m_bytes++; rx_master(b, t); }
    else              { stats.v_bytes++; rx_vsp(b, t); }
}

void core_tick(int64_t now)
{
    /* frames that stalled mid-way */
    if (tracker_in_frame(&trk[BUS_M]) && now - last_rx_us[BUS_M] > FRAME_GAP_US) {
        tracker_reset(&trk[BUS_M]);
        m_finish(last_rx_us[BUS_M], true);
    }
    if (tracker_in_frame(&trk[BUS_V]) && now - last_rx_us[BUS_V] > FRAME_GAP_US)
        tracker_reset(&trk[BUS_V]);

    int64_t ref  = last_rx_us[BUS_V] > st_since ? last_rx_us[BUS_V] : st_since;
    bool v_quiet = !tracker_in_frame(&trk[BUS_V]) && (now - ref) > idle_gap_us();

    switch (st) {
    case S_REPLY_WAIT:
        if (now - req_end_us > (int64_t)cfg.pol[req_proto].reply_timeout_ms * 1000) {
            stats.no_reply++;
            set_state(S_IDLE, now);
        }
        break;
    case S_REPLY_HOLD:
        if (v_quiet) try_release(now, true);      /* short reply: send what we have */
        break;
    case S_RELAY:
        if (v_quiet) { stats.replies_relayed++; set_state(S_IDLE, now); }
        break;
    case S_DISCARD:
        if (v_quiet) set_state(S_IDLE, now);
        break;
    default:
        break;
    }

    /* flush the VSP-side burst into the log once the bus has gone quiet */
    if (cap2_len && !tracker_in_frame(&trk[BUS_V]) && (now - last_rx_us[BUS_V]) > idle_gap_us()) {
        record(BUS_V, cap2_act, cap2_start, last_rx_us[BUS_V], cap2, cap2_len);
        cap2_len = 0;
    }
}

void core_resync(int bus)
{
    tracker_reset(&trk[bus]);
    if (bus == BUS_M) { fwd_active = false; flen = 0; }
    st = S_IDLE;
}

void core_note_error(void) { stats.uart_errors++; }

void core_init(const bridge_hw_ops_t *ops, const br_cfg_t *c)
{
    hw = ops;
    memset(&stats, 0, sizeof stats);
    core_set_config(c);
}

void core_set_config(const br_cfg_t *c)
{
    cfg = *c;
    tracker_reset(&trk[0]); tracker_reset(&trk[1]);
    memset(last_rx_us, 0, sizeof last_rx_us);
    memset(tx_busy_until, 0, sizeof tx_busy_until);
    fwd_active = false; flen = 0; rlen = 0; cap2_len = 0;
    master_moved_on = false;
    last_frame_end_us = 0;
    st = S_IDLE; st_since = 0;
}

void core_get_stats(bridge_stats_t *out) { *out = stats; }
void core_reset_stats(void)              { memset(&stats, 0, sizeof stats); }
const char *core_state_name(void)        { return st_names[st]; }
