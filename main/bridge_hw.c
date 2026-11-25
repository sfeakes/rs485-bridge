/* ESP-IDF glue: two hardware UARTs in RS485 half-duplex mode feeding bridge_core. */
#include "bridge_hw.h"
#include "bridge_core.h"
#include "board.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "soc/soc_caps.h"

static const char *TAG = "bridge_hw";
static const uart_port_t port[2] = { BR_M_UART, BR_V_UART };
static QueueHandle_t q[2];

static br_cfg_t     pend_cfg;
static volatile bool pend_flag;
static portMUX_TYPE  mux = portMUX_INITIALIZER_UNLOCKED;

static void hw_tx(int bus, const uint8_t *d, size_t n)
{
    uart_write_bytes(port[bus], (const char *)d, n);
}
static const bridge_hw_ops_t ops = { .tx = hw_tx };

static void uart_setup(int bus, int tx, int rx, int de)
{
    const uart_config_t c = {
        .baud_rate  = BR_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(port[bus], 1024, 1024, 32, &q[bus], 0));
    ESP_ERROR_CHECK(uart_param_config(port[bus], &c));
    ESP_ERROR_CHECK(uart_set_pin(port[bus], tx, rx, de, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_set_mode(port[bus], UART_MODE_RS485_HALF_DUPLEX));
    ESP_ERROR_CHECK(uart_set_rx_full_threshold(port[bus], 1));   /* interrupt on every byte */
    ESP_ERROR_CHECK(uart_set_rx_timeout(port[bus], 2));
}

static void drain(int bus)
{
    size_t avail = 0;
    uint8_t buf[64];
    int64_t t = esp_timer_get_time();
    while (uart_get_buffered_data_len(port[bus], &avail) == ESP_OK && avail > 0) {
        int n = uart_read_bytes(port[bus], buf, avail > sizeof buf ? sizeof buf : avail, 0);
        if (n <= 0) break;
        /* bytes of one chunk arrived back-to-back; back-date them from 'now' */
        for (int i = 0; i < n; i++)
            core_rx(bus, buf[i], t - (int64_t)(n - 1 - i) * BR_BYTE_US);
    }
}

static void handle_event(int bus, const uart_event_t *ev)
{
    switch (ev->type) {
    case UART_DATA:
        drain(bus);
        break;
    case UART_FIFO_OVF:
    case UART_BUFFER_FULL:
        uart_flush_input(port[bus]);
        xQueueReset(q[bus]);
        core_resync(bus);
        core_note_error();
        break;
    case UART_FRAME_ERR:
    case UART_PARITY_ERR:
    case UART_BREAK:
        core_note_error();
        break;
    default:
        break;
    }
}

static void bridge_task(void *arg)
{
    QueueSetHandle_t set = xQueueCreateSet(64);
    xQueueReset(q[0]); xQueueReset(q[1]);
    if (xQueueAddToSet(q[0], set) != pdPASS || xQueueAddToSet(q[1], set) != pdPASS) {
        ESP_LOGE(TAG, "queue set setup failed");
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "bridge task running");

    for (;;) {
        /* 1 tick = 1 ms (CONFIG_FREERTOS_HZ=1000): timers in core_tick() run at least every ms */
        QueueSetMemberHandle_t m = xQueueSelectFromSet(set, 1);
        while (m) {
            uart_event_t ev;
            if (xQueueReceive(m, &ev, 0) == pdTRUE) handle_event(m == q[0] ? 0 : 1, &ev);
            m = xQueueSelectFromSet(set, 0);
        }
        core_tick(esp_timer_get_time());

        if (pend_flag) {
            br_cfg_t c;
            portENTER_CRITICAL(&mux); c = pend_cfg; pend_flag = false; portEXIT_CRITICAL(&mux);
            core_set_config(&c);
            ESP_LOGI(TAG, "config applied: proto=%u id=0x%02x mode=%u", c.proto, c.id, c.mode);
        }
    }
}

void bridge_hw_apply(const br_cfg_t *c)
{
    portENTER_CRITICAL(&mux); pend_cfg = *c; pend_flag = true; portEXIT_CRITICAL(&mux);
}

void bridge_hw_start(const br_cfg_t *c)
{
    uart_setup(0, BR_M_TX, BR_M_RX, BR_M_DE);
    uart_setup(1, BR_V_TX, BR_V_RX, BR_V_DE);
    core_init(&ops, c);
    int core = SOC_CPU_CORES_NUM > 1 ? 1 : 0;      /* keep WiFi (core 0) away from the bus timing */
    xTaskCreatePinnedToCore(bridge_task, "bridge", 6144, NULL, configMAX_PRIORITIES - 3, NULL, core);
}
