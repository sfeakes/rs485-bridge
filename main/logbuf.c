#include "logbuf.h"
#include <string.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
static portMUX_TYPE lb_mux = portMUX_INITIALIZER_UNLOCKED;
#define LB_LOCK()   portENTER_CRITICAL(&lb_mux)
#define LB_UNLOCK() portEXIT_CRITICAL(&lb_mux)
#else
#define LB_LOCK()
#define LB_UNLOCK()
#endif

static log_rec_t ring[LOG_RING];
static uint32_t  next_seq = 1;

void logbuf_init(void)
{
    LB_LOCK();
    memset(ring, 0, sizeof ring);
    next_seq = 1;
    LB_UNLOCK();
}

void logbuf_add(uint8_t bus, uint8_t act, int64_t start_us, int64_t end_us,
                const uint8_t *data, uint16_t len, uint32_t gap_us)
{
    LB_LOCK();
    log_rec_t *r = &ring[next_seq % LOG_RING];
    r->seq    = next_seq;
    r->t_us   = start_us;
    r->dur_us = end_us > start_us ? (uint32_t)(end_us - start_us) : 0;
    r->gap_us = gap_us;
    r->bus    = bus;
    r->act    = act;
    r->len    = len > 255 ? 255 : (uint8_t)len;
    r->trunc  = len > LOG_DATA_MAX;
    memcpy(r->data, data, len > LOG_DATA_MAX ? LOG_DATA_MAX : len);
    next_seq++;
    LB_UNLOCK();
}

size_t logbuf_read(uint32_t since, log_rec_t *out, size_t max, uint32_t *last)
{
    uint32_t head;
    LB_LOCK(); head = next_seq; LB_UNLOCK();

    uint32_t first = head > LOG_RING ? head - LOG_RING + 1 : 1;
    uint32_t s = since + 1;
    if (s < first) s = first;

    size_t n = 0;
    for (; s < head && n < max; s++) {
        log_rec_t tmp;
        LB_LOCK(); tmp = ring[s % LOG_RING]; LB_UNLOCK();
        if (tmp.seq != s) continue;      /* overwritten while reading */
        out[n++] = tmp;
    }
    *last = s - 1;
    return n;
}
