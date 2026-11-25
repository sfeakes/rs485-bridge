#pragma once
/* Bridge configuration types. Pure C, no ESP-IDF dependencies (host-testable). */
#include <stdint.h>
#include <stdbool.h>

#define BR_BAUD     9600
#define BR_BYTE_US  1042          /* 10 bits per byte at 9600 baud */

typedef enum { PROTO_JANDY = 0, PROTO_PENTAIR = 1 } br_proto_t;
typedef enum { MODE_BRIDGE = 0, MODE_SNIFF = 1 } br_mode_t;

/* Reply policy, one per protocol */
typedef struct {
    uint8_t  drop_late;          /* 1 = strict: drop replies the master has already given up on */
    uint16_t cutoff_ms;          /* strict: max time from request end to start of reply TX on bus 1 */
    uint16_t reply_timeout_ms;   /* stop waiting for the VSP after this long */
} br_policy_t;

typedef struct {
    uint8_t  proto;              /* br_proto_t */
    uint8_t  id;                 /* the one device ID allowed through to the VSP */
    uint8_t  mode;               /* br_mode_t */
    uint8_t  log_all;            /* 1 = also log frames that are not for our ID */
    br_policy_t pol[2];          /* indexed by br_proto_t */
    uint16_t bus2_idle_gap_ms;   /* quiet time on the VSP bus that ends a reply / allows a new request */
    uint8_t  reply_lead_bytes;   /* bytes buffered before starting reply TX (keeps TX gap-free) */
    uint16_t reply_delay_ms;     /* DIAGNOSTIC: hold replies this long before relaying */
} br_cfg_t;

void        br_cfg_defaults(br_cfg_t *c);
bool        br_id_valid(uint8_t proto, uint8_t id);
/* Returns NULL if the config is valid, otherwise a short error string. */
const char *br_cfg_validate(const br_cfg_t *c);
