#pragma once
/* Ring buffer of recently seen frames for the web UI / capture mode. */
#include <stdint.h>
#include <stddef.h>

#define LOG_RING      192
#define LOG_DATA_MAX  40

typedef struct {
    uint32_t seq;
    int64_t  t_us;       /* start of frame (esp_timer time since boot) */
    uint32_t dur_us;
    uint32_t gap_us;     /* silence since the previous frame ended (either bus) */
    uint8_t  bus;        /* 1 = master side, 2 = VSP side */
    uint8_t  act;        /* act_t from bridge_core.h */
    uint8_t  len;        /* real length, capped at 255 */
    uint8_t  trunc;
    uint8_t  data[LOG_DATA_MAX];
} log_rec_t;

void   logbuf_init(void);
void   logbuf_add(uint8_t bus, uint8_t act, int64_t start_us, int64_t end_us,
                  const uint8_t *data, uint16_t len, uint32_t gap_us);
/* Copies records with seq > since. *last is the highest seq examined (pass it as 'since' next time). */
size_t logbuf_read(uint32_t since, log_rec_t *out, size_t max, uint32_t *last);
