#pragma once
/* Hardware-independent bridge logic: framing, ID filter, reply-window state machine.
 * Bus 0 (BUS_M) faces the master. Bus 1 (BUS_V) faces the VSP. */
#include <stdint.h>
#include <stddef.h>
#include "bridge_cfg.h"

typedef enum { BUS_M = 0, BUS_V = 1 } bus_id_t;

typedef enum {
    ACT_DROP = 0,    /* frame not for our ID, not forwarded            */
    ACT_FWD,         /* request forwarded to the VSP                   */
    ACT_DROP_BUSY,   /* for our ID but the VSP bus was busy            */
    ACT_FWD_ABORT,   /* forwarded request was cut short                */
    ACT_ABORT,       /* malformed / timed-out frame                    */
    ACT_SNIFF,       /* for our ID, seen in sniff-only mode            */
    ACT_RELAY,       /* VSP reply relayed to the master                */
    ACT_LATE,        /* VSP reply discarded (master had moved on)      */
    ACT_UNSOL        /* VSP bus traffic nobody asked for               */
} act_t;

typedef struct {
    void (*tx)(int bus, const uint8_t *data, size_t len);
} bridge_hw_ops_t;

typedef struct {
    uint32_t m_bytes, v_bytes, echo_ignored, uart_errors;
    uint32_t m_frames, m_dropped;
    uint32_t req_match, req_fwd, req_drop_busy, req_aborted;
    uint32_t replies_relayed, replies_late, no_reply;
    uint32_t relay_bytes, unsol_bytes;
    /* time from end of forwarded request to first reply byte from the VSP (bridge-measured) */
    uint32_t lat_n, lat_last_us, lat_min_us, lat_max_us;
    uint64_t lat_sum_us;
    /* time from end of request to start of reply TX on the master bus (master-visible) */
    uint32_t lag_last_us, lag_max_us;
} bridge_stats_t;

void core_init(const bridge_hw_ops_t *ops, const br_cfg_t *cfg);
void core_set_config(const br_cfg_t *cfg);           /* resets the state machine, keeps stats */
void core_rx(int bus, uint8_t b, int64_t t_us);      /* one received byte, timestamped */
void core_tick(int64_t now_us);                      /* call at least every ~1 ms */
void core_resync(int bus);                           /* after UART overflow */
void core_note_error(void);
void core_get_stats(bridge_stats_t *out);
void core_reset_stats(void);
const char *core_state_name(void);
