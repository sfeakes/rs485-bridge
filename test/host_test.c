/* Host-side tests: replays real Jandy/Pentair frames (from the AqualinkD logs) through the
 * tracker and bridge core with 9600-baud byte timing. No ESP-IDF needed.
 *   make -C test && ./test/host_test                                                   */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../main/bridge_core.h"
#include "../main/tracker.h"
#include "../main/logbuf.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------------- fake hardware ---------------- */
static uint8_t  txb[2][4096];
static int64_t  txt[2][4096];
static int      txn[2];
static int64_t  now_us;
static void fake_tx(int bus, const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++) { txb[bus][txn[bus]] = d[i]; txt[bus][txn[bus]++] = now_us; }
}
static const bridge_hw_ops_t ops = { fake_tx };

static int64_t tick_t;
static void run_to(int64_t t) { while (tick_t + 1000 <= t) { tick_t += 1000; now_us = tick_t; core_tick(tick_t); } }
static int64_t sim(int bus, const uint8_t *d, size_t n, int64_t t0)
{
    for (size_t i = 0; i < n; i++) {
        int64_t t = t0 + (int64_t)i * BR_BYTE_US;
        run_to(t); now_us = t; core_rx(bus, d[i], t);
    }
    return t0 + (int64_t)(n - 1) * BR_BYTE_US;     /* arrival time of the last byte */
}
static void reset(const br_cfg_t *c)
{
    memset(txn, 0, sizeof txn); logbuf_init(); core_init(&ops, c);
    tick_t = 1000000; now_us = tick_t;
}
#define SIM(bus, arr, t0) sim(bus, arr, sizeof arr, t0)

/* ---------------- real frames from the logs ---------------- */
static const uint8_t pen_get[]    = {0xff,0x00,0xff,0xa5,0x00,0x60,0x10,0x07,0x00,0x01,0x1c};
static const uint8_t pen_status[] = {0xff,0x00,0xff,0xa5,0x00,0x10,0x60,0x07,0x0f,0x0a,0x01,0x02,0x01,0x25,0x06,0xd6,0x13,0x0a,0x00,0x00,0x00,0x00,0x00,0x00,0x02,0x57};
static const uint8_t pen_other[]  = {0xff,0x00,0xff,0xa5,0x00,0x61,0x10,0x07,0x00,0x01,0x1d};
static const uint8_t j_msg[]      = {0x10,0x02,0x09,0x03,0x00,0x20,0x41,0x69,0x72,0x20,0x54,0x65,0x6d,0x70,0x20,0x35,0x35,0xdf,0x46,0x20,0x20,0xff,0x10,0x03};
static const uint8_t j_ack[]      = {0x10,0x02,0x00,0x01,0x00,0x00,0x13,0x10,0x03};
static const uint8_t j_probe78[]  = {0x10,0x02,0x78,0x00,0x8a,0x10,0x03};
static const uint8_t j_probe7a[]  = {0x10,0x02,0x7a,0x00,0x8c,0x10,0x03};
static const uint8_t j_probe3a[]  = {0x10,0x02,0x3a,0x00,0x4c,0x10,0x03};
static const uint8_t j_escaped[]  = {0x10,0x02,0x78,0x01,0x10,0x00,0x5a,0x10,0x03};   /* DLE NUL inside */

static br_cfg_t cfg_pen(void) { br_cfg_t c; br_cfg_defaults(&c); c.mode = MODE_BRIDGE; c.proto = PROTO_PENTAIR; c.id = 0x60; return c; }
static br_cfg_t cfg_jandy(void){ br_cfg_t c; br_cfg_defaults(&c); c.mode = MODE_BRIDGE; c.proto = PROTO_JANDY;   c.id = 0x78; return c; }

/* ---------------- tests ---------------- */
static void test_tracker(void)
{
    printf("tracker\n");
    tracker_t t; tev_t ev[2]; int starts, dests, ends; uint8_t dest;

#define FEED(arr) do { tracker_reset(&t); starts = dests = ends = 0; dest = 0; \
        for (size_t i = 0; i < sizeof arr; i++) { int n = tracker_feed(&t, arr[i], ev); \
          for (int k = 0; k < n; k++) { if (ev[k]==TEV_START) starts++; if (ev[k]==TEV_DEST){dests++; dest=t.dest;} \
            if (ev[k]==TEV_END){ ends++; CHECK(i == sizeof arr - 1, "END at %zu of %zu", i, sizeof arr);} } } } while (0)

    FEED(pen_get);    CHECK(starts==1 && dests==1 && ends==1 && dest==0x60, "pentair get: %d %d %d dest %02x", starts, dests, ends, dest);
    FEED(pen_status); CHECK(starts==1 && dests==1 && ends==1 && dest==0x10, "pentair status");
    FEED(j_msg);      CHECK(starts==1 && dests==1 && ends==1 && dest==0x09, "jandy message");
    FEED(j_ack);      CHECK(starts==1 && dests==1 && ends==1 && dest==0x00, "jandy ack");
    FEED(j_escaped);  CHECK(starts==1 && dests==1 && ends==1 && dest==0x78, "jandy escaped");

    /* Pentair frame whose payload contains DLE ETX must not end early; leading extra FFs tolerated */
    const uint8_t pen_dle[] = {0xff,0xff,0x00,0xff,0xa5,0x00,0x60,0x10,0x05,0x05,0x10,0x03,0x10,0x03,0x00,0x00,0x2a};
    tracker_reset(&t); starts = ends = 0;
    for (size_t i = 0; i < sizeof pen_dle; i++) { int n = tracker_feed(&t, pen_dle[i], ev);
        for (int k = 0; k < n; k++) { if (ev[k]==TEV_START) starts++; if (ev[k]==TEV_END) { ends++; CHECK(i == sizeof pen_dle - 1, "early END at %zu", i); } } }
    CHECK(starts == 1 && ends == 1, "pentair with DLE ETX in payload: %d %d", starts, ends);

    /* Jandy restart: frame cut short by a new DLE STX */
    const uint8_t j_cut[] = {0x10,0x02,0x00,0x0d,0x40,0x00,0x00,0x5f,0x10,0x02,0x84,0x00,0x96,0x10,0x03};
    tracker_reset(&t); int aborts = 0; starts = ends = 0;
    for (size_t i = 0; i < sizeof j_cut; i++) { int n = tracker_feed(&t, j_cut[i], ev);
        for (int k = 0; k < n; k++) { if (ev[k]==TEV_START) starts++; if (ev[k]==TEV_END) ends++; if (ev[k]==TEV_ABORT) aborts++; } }
    CHECK(starts == 2 && aborts == 1 && ends == 1, "jandy restart: %d %d %d", starts, aborts, ends);
}

static void test_pentair_forward_and_relay(void)
{
    printf("pentair forward + relay\n");
    br_cfg_t c = cfg_pen(); reset(&c);
    int64_t t0 = 2000000;
    int64_t end = SIM(BUS_M, pen_get, t0);
    CHECK(txn[BUS_V] == (int)sizeof pen_get && !memcmp(txb[BUS_V], pen_get, sizeof pen_get), "request not forwarded verbatim (%d bytes)", txn[BUS_V]);
    CHECK(txt[BUS_V][0] >= t0 + 5 * BR_BYTE_US && txt[BUS_V][0] < t0 + 6 * BR_BYTE_US + 1000,
          "first forwarded byte sent at %lld us after start (want ~ dest byte)", (long long)(txt[BUS_V][0] - t0));

    int64_t rt = end + 8000;                       /* VSP answers 8 ms later */
    int64_t rend = SIM(BUS_V, pen_status, rt);
    run_to(rend + 20000);
    CHECK(txn[BUS_M] == (int)sizeof pen_status && !memcmp(txb[BUS_M], pen_status, sizeof pen_status), "reply not relayed verbatim (%d bytes)", txn[BUS_M]);
    CHECK(txt[BUS_M][0] <= rt + 3 * BR_BYTE_US, "reply TX started %lld us after first reply byte", (long long)(txt[BUS_M][0] - rt));
    bridge_stats_t s; core_get_stats(&s);
    CHECK(s.req_fwd == 1 && s.replies_relayed == 1 && s.replies_late == 0, "stats fwd=%u relayed=%u late=%u", s.req_fwd, s.replies_relayed, s.replies_late);
    printf("  reply-start lag seen by master: %u us, bridge-measured VSP latency: %u us\n", s.lag_last_us, s.lat_last_us);
}

static void test_filter(void)
{
    printf("filter\n");
    br_cfg_t c = cfg_pen(); reset(&c);
    int64_t t = 2000000;
    t = SIM(BUS_M, pen_other, t) + 30000;           /* other pump ID: blocked */
    t = SIM(BUS_M, j_msg, t) + 30000;               /* Jandy traffic while configured for Pentair */
    t = SIM(BUS_M, j_probe78, t) + 30000;
    run_to(t + 50000);
    CHECK(txn[BUS_V] == 0, "leaked %d bytes to VSP", txn[BUS_V]);
    bridge_stats_t s; core_get_stats(&s);
    CHECK(s.m_frames == 3 && s.m_dropped == 3, "frames=%u dropped=%u", s.m_frames, s.m_dropped);

    /* Jandy configuration: only 0x78 passes */
    c = cfg_jandy(); reset(&c); t = 2000000;
    t = SIM(BUS_M, j_probe7a, t) + 30000;
    t = SIM(BUS_M, j_probe3a, t) + 30000;
    t = SIM(BUS_M, pen_get, t) + 30000;             /* Pentair frame to 0x60 while configured for Jandy */
    CHECK(txn[BUS_V] == 0, "jandy filter leaked %d bytes", txn[BUS_V]);
    t = SIM(BUS_M, j_escaped, t) + 30000;           /* dest 0x78, escaped payload */
    CHECK(txn[BUS_V] == (int)sizeof j_escaped && !memcmp(txb[BUS_V], j_escaped, sizeof j_escaped), "escaped jandy frame not forwarded intact (%d)", txn[BUS_V]);
}

static void test_sniff_never_transmits(void)
{
    printf("sniff mode\n");
    br_cfg_t c = cfg_pen(); c.mode = MODE_SNIFF; reset(&c);
    int64_t e = SIM(BUS_M, pen_get, 2000000);
    SIM(BUS_V, pen_status, e + 8000);
    run_to(e + 100000);
    CHECK(txn[0] == 0 && txn[1] == 0, "sniff mode transmitted %d/%d bytes", txn[0], txn[1]);
    log_rec_t r[8]; uint32_t last; size_t n = logbuf_read(0, r, 8, &last);
    CHECK(n == 2 && r[0].bus == 1 && r[1].bus == 2, "expected one record per bus, got %zu", n);
    if (n == 2) printf("  logged gap before VSP reply: %u us\n", r[1].gap_us);
}

static void test_jandy_timing(void)
{
    printf("jandy reply timing\n");
    br_cfg_t c = cfg_jandy(); reset(&c);
    int64_t e = SIM(BUS_M, j_probe78, 2000000);
    SIM(BUS_V, j_ack, e + 12000);                   /* 12 ms turnaround: fine */
    run_to(e + 80000);
    CHECK(txn[BUS_M] == (int)sizeof j_ack && !memcmp(txb[BUS_M], j_ack, sizeof j_ack), "fast ack not relayed (%d)", txn[BUS_M]);

    /* too slow: reply starts 45 ms after request end (cutoff 30) */
    reset(&c);
    e = SIM(BUS_M, j_probe78, 2000000);
    SIM(BUS_V, j_ack, e + 45000);
    run_to(e + 120000);
    bridge_stats_t s; core_get_stats(&s);
    CHECK(txn[BUS_M] == 0 && s.replies_late == 1, "late ack: tx=%d late=%u", txn[BUS_M], s.replies_late);

    /* master moves on to the next device before the VSP answers */
    reset(&c);
    e = SIM(BUS_M, j_probe78, 2000000);
    int64_t e2 = SIM(BUS_M, j_probe3a, e + 6000);
    SIM(BUS_V, j_ack, e2 + 2000);
    run_to(e2 + 100000);
    core_get_stats(&s);
    CHECK(txn[BUS_M] == 0 && s.replies_late == 1, "moved-on ack relayed anyway: tx=%d late=%u", txn[BUS_M], s.replies_late);

    /* VSP never answers: back to idle, next request still forwarded */
    reset(&c);
    e = SIM(BUS_M, j_probe78, 2000000);
    run_to(e + 100000);
    int before = txn[BUS_V];
    SIM(BUS_M, j_probe78, e + 120000);
    core_get_stats(&s);
    CHECK(s.no_reply == 1 && txn[BUS_V] == before + (int)sizeof j_probe78, "no-reply recovery: no_reply=%u tx=%d", s.no_reply, txn[BUS_V]);
}

static void test_busy_and_policy(void)
{
    printf("busy VSP bus + permissive policy\n");
    br_cfg_t c = cfg_jandy(); reset(&c);
    int64_t e = SIM(BUS_M, j_probe78, 2000000);
    SIM(BUS_V, j_msg, e + 40000);                   /* VSP answers too late (discarded) and keeps talking ... */
    int before = txn[BUS_V];
    SIM(BUS_M, j_probe78, e + 45000);               /* ... while the master asks again 5 ms in */
    CHECK(txn[BUS_V] == before, "request forwarded while VSP bus busy");
    bridge_stats_t s; core_get_stats(&s);
    CHECK(s.req_drop_busy == 1 && s.replies_late == 1, "drop_busy=%u late=%u", s.req_drop_busy, s.replies_late);

    /* permissive: a slow reply is still delivered if the master is idle */
    c = cfg_pen(); reset(&c);
    e = SIM(BUS_M, pen_get, 2000000);
    SIM(BUS_V, pen_status, e + 70000);
    run_to(e + 200000);
    CHECK(txn[BUS_M] == (int)sizeof pen_status, "permissive pentair reply not relayed (%d)", txn[BUS_M]);
}

static void test_log_and_diag(void)
{
    printf("diagnostic reply delay\n");
    br_cfg_t c = cfg_jandy(); c.reply_delay_ms = 25; reset(&c);   /* 12 + 25 = 37 ms > 30 ms cutoff */
    int64_t e = SIM(BUS_M, j_probe78, 2000000);
    SIM(BUS_V, j_ack, e + 12000);
    run_to(e + 120000);
    bridge_stats_t s; core_get_stats(&s);
    CHECK(s.replies_late == 1 && txn[BUS_M] == 0, "delayed reply should miss cutoff");
    c.reply_delay_ms = 10; reset(&c);                              /* 12 + 10 = 22 ms < 30 ms */
    e = SIM(BUS_M, j_probe78, 2000000);
    SIM(BUS_V, j_ack, e + 12000);
    run_to(e + 120000);
    CHECK(txn[BUS_M] == (int)sizeof j_ack, "delayed (10 ms) reply should still be relayed, got %d", txn[BUS_M]);
}

int main(void)
{
    br_cfg_t d; br_cfg_defaults(&d);
    CHECK(br_cfg_validate(&d) == NULL, "default config invalid");
    d.proto = PROTO_PENTAIR; d.id = 0x6F; CHECK(br_cfg_validate(&d) == NULL, "0x6F should be valid");
    d.id = 0x78;             CHECK(br_cfg_validate(&d) != NULL, "0x78 invalid for Pentair");
    d.proto = PROTO_JANDY;   CHECK(br_cfg_validate(&d) == NULL, "0x78 valid for Jandy");
    d.id = 0x7C;             CHECK(br_cfg_validate(&d) != NULL, "0x7C invalid for Jandy");

    test_tracker();
    test_pentair_forward_and_relay();
    test_filter();
    test_sniff_never_transmits();
    test_jandy_timing();
    test_busy_and_policy();
    test_log_and_diag();
    printf(fails ? "\n%d FAILURES\n" : "\nall tests passed\n", fails);
    return fails ? 1 : 0;
}
