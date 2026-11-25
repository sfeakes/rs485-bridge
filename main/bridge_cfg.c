#include "bridge_cfg.h"
#include <string.h>

void br_cfg_defaults(br_cfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->proto = PROTO_JANDY;
    c->id    = 0x78;
    c->mode  = MODE_SNIFF;      /* never transmit until the user deliberately enables bridging */
    c->log_all = 0;
    c->pol[PROTO_JANDY]   = (br_policy_t){ .drop_late = 1, .cutoff_ms = 30,  .reply_timeout_ms = 60  };
    c->pol[PROTO_PENTAIR] = (br_policy_t){ .drop_late = 0, .cutoff_ms = 100, .reply_timeout_ms = 150 };
    c->bus2_idle_gap_ms = 4;
    c->reply_lead_bytes = 2;
    c->reply_delay_ms   = 0;
}

bool br_id_valid(uint8_t proto, uint8_t id)
{
    if (proto == PROTO_PENTAIR) return id >= 0x60 && id <= 0x6F;
    if (proto == PROTO_JANDY)   return id >= 0x78 && id <= 0x7B;
    return false;
}

const char *br_cfg_validate(const br_cfg_t *c)
{
    if (c->proto > PROTO_PENTAIR)          return "protocol must be Jandy or Pentair";
    if (!br_id_valid(c->proto, c->id))     return "ID is not valid for that protocol";
    if (c->mode > MODE_SNIFF)              return "unknown mode";
    for (int i = 0; i < 2; i++) {
        const br_policy_t *p = &c->pol[i];
        if (p->cutoff_ms < 5 || p->cutoff_ms > 200)           return "cutoff must be 5-200 ms";
        if (p->reply_timeout_ms < 20 || p->reply_timeout_ms > 500) return "reply timeout must be 20-500 ms";
        if (p->reply_timeout_ms < p->cutoff_ms)               return "reply timeout must be >= cutoff";
    }
    if (c->bus2_idle_gap_ms < 2 || c->bus2_idle_gap_ms > 50)  return "idle gap must be 2-50 ms";
    if (c->reply_lead_bytes > 8)                              return "reply lead must be 0-8 bytes";
    if (c->reply_delay_ms > 200)                              return "reply delay must be 0-200 ms";
    return NULL;
}
