#include "spi_link.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define SPI_LINK_HOST SPI2_HOST

static bool s_initialized = false;
static spi_device_handle_t s_spi_dev = nullptr;

/* DMA-capable 256-byte internal buffers allocated once in SpiLink_Init() */
static uint8_t *s_dma_tx_buf = nullptr;
static uint8_t *s_dma_rx_buf = nullptr;
static uint8_t *s_dma_nop_buf = nullptr;

/* Static FreeRTOS synchronization primitives (no heap churn per transaction) */
static StaticSemaphore_t s_rdy_sem_buf;
static SemaphoreHandle_t s_rdy_sem = nullptr;

static StaticSemaphore_t s_bus_mutex_buf;
static SemaphoreHandle_t s_bus_mutex = nullptr;

/* Latched MCU_RDY edge counters updated in ISR so short pulses are never missed */
static volatile uint32_t s_rdy_rise_count = 0U;
static volatile uint32_t s_rdy_fall_count = 0U;

static int64_t s_last_req_low_us = 0;
static SpiLinkStats_t s_stats = {};
static portMUX_TYPE s_stats_mux = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR SpiLink_McuRdyIsr(void *arg)
{
    (void)arg;
    BaseType_t higher_prio_woken = pdFALSE;
    int level = gpio_get_level((gpio_num_t)ESP_PIN_MCU_RDY);

    if (level != 0)
    {
        s_rdy_rise_count++;
    }
    else
    {
        s_rdy_fall_count++;
    }

    if (s_rdy_sem != nullptr)
    {
        xSemaphoreGiveFromISR(s_rdy_sem, &higher_prio_woken);
    }

    if (higher_prio_woken == pdTRUE)
    {
        portYIELD_FROM_ISR();
    }
}

static esp_err_t SpiLink_ConfigureBus(void)
{
    spi_bus_config_t bus_cfg = {};
    bus_cfg.mosi_io_num = ESP_PIN_MOSI;
    bus_cfg.miso_io_num = ESP_PIN_MISO;
    bus_cfg.sclk_io_num = ESP_PIN_SCK;
    bus_cfg.quadwp_io_num = -1;
    bus_cfg.quadhd_io_num = -1;
    bus_cfg.max_transfer_sz = ESP_LINK_FRAME_SIZE;

    esp_err_t err = spi_bus_initialize(SPI_LINK_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK)
    {
        return err;
    }

    spi_device_interface_config_t dev_cfg = {};
    dev_cfg.command_bits = 0;
    dev_cfg.address_bits = 0;
    dev_cfg.dummy_bits = 0;
    dev_cfg.mode = 0; /* CPOL=0, CPHA=0 */
    dev_cfg.clock_speed_hz = ESP_LINK_SPI_HZ;
    dev_cfg.spics_io_num = ESP_PIN_CS;
    dev_cfg.flags = 0; /* 8-bit MSB-first */
    dev_cfg.queue_size = 1;

    err = spi_bus_add_device(SPI_LINK_HOST, &dev_cfg, &s_spi_dev);
    if (err != ESP_OK)
    {
        spi_bus_free(SPI_LINK_HOST);
        s_spi_dev = nullptr;
        return err;
    }

    return ESP_OK;
}

static void SpiLink_EnforceReqGuard(void)
{
    if (s_last_req_low_us <= 0)
    {
        return;
    }

    int64_t elapsed_us = esp_timer_get_time() - s_last_req_low_us;
    if (elapsed_us < (int64_t)ESP_LINK_REQ_GUARD_US)
    {
        esp_rom_delay_us((uint32_t)((int64_t)ESP_LINK_REQ_GUARD_US - elapsed_us));
    }
}

static void SpiLink_DropReqAndRecover(void)
{
    gpio_set_level((gpio_num_t)ESP_PIN_REQ, 0);
    s_last_req_low_us = esp_timer_get_time();
    /* Wait > STM32 ESP_LINK_TIMEOUT_MS (250 ms) so MCU returns to ARMED_IDLE */
    vTaskDelay(pdMS_TO_TICKS(ESP_LINK_RECOVERY_WAIT_MS));
    s_last_req_low_us = esp_timer_get_time();
}

static bool SpiLink_WaitForRise(uint32_t baseline_rise, uint32_t timeout_ms)
{
    int64_t deadline_us = esp_timer_get_time() + ((int64_t)timeout_ms * 1000LL);

    while (s_rdy_rise_count == baseline_rise)
    {
        int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0)
        {
            return (s_rdy_rise_count != baseline_rise);
        }

        uint32_t wait_ms = (uint32_t)((remaining_us + 999LL) / 1000LL);
        TickType_t wait_ticks = pdMS_TO_TICKS(wait_ms);
        if (wait_ticks == 0)
        {
            wait_ticks = 1;
        }
        (void)xSemaphoreTake(s_rdy_sem, wait_ticks);
    }

    return true;
}

static bool SpiLink_WaitForFallOrNextRise(uint32_t baseline_fall,
                                          uint32_t cmd_rise_count,
                                          uint32_t timeout_ms)
{
    int64_t deadline_us = esp_timer_get_time() + ((int64_t)timeout_ms * 1000LL);

    while ((s_rdy_fall_count == baseline_fall) && (s_rdy_rise_count == cmd_rise_count))
    {
        int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0)
        {
            return (s_rdy_fall_count != baseline_fall) ||
                   (s_rdy_rise_count != cmd_rise_count);
        }

        uint32_t wait_ms = (uint32_t)((remaining_us + 999LL) / 1000LL);
        TickType_t wait_ticks = pdMS_TO_TICKS(wait_ms);
        if (wait_ticks == 0)
        {
            wait_ticks = 1;
        }
        (void)xSemaphoreTake(s_rdy_sem, wait_ticks);
    }

    return true;
}

static esp_err_t SpiLink_Transfer256(const uint8_t *tx_dma, uint8_t *rx_dma)
{
    spi_transaction_t trans = {};
    trans.length = ESP_LINK_FRAME_SIZE * 8U;
    trans.tx_buffer = tx_dma;
    trans.rx_buffer = rx_dma;

    return spi_device_transmit(s_spi_dev, &trans);
}

esp_err_t SpiLink_Init(void)
{
    if (s_initialized)
    {
        return ESP_OK;
    }

    /* Allocate DMA-capable 256-byte buffers once */
    if (s_dma_tx_buf == nullptr)
    {
        s_dma_tx_buf = (uint8_t *)heap_caps_malloc(ESP_LINK_FRAME_SIZE,
                                                   MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }
    if (s_dma_rx_buf == nullptr)
    {
        s_dma_rx_buf = (uint8_t *)heap_caps_malloc(ESP_LINK_FRAME_SIZE,
                                                   MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }
    if (s_dma_nop_buf == nullptr)
    {
        s_dma_nop_buf = (uint8_t *)heap_caps_malloc(ESP_LINK_FRAME_SIZE,
                                                    MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }

    if ((s_dma_tx_buf == nullptr) || (s_dma_rx_buf == nullptr) || (s_dma_nop_buf == nullptr))
    {
        return ESP_ERR_NO_MEM;
    }

    memset(s_dma_tx_buf, 0, ESP_LINK_FRAME_SIZE);
    memset(s_dma_rx_buf, 0, ESP_LINK_FRAME_SIZE);
    memset(s_dma_nop_buf, 0, ESP_LINK_FRAME_SIZE);

    if (s_rdy_sem == nullptr)
    {
        s_rdy_sem = xSemaphoreCreateBinaryStatic(&s_rdy_sem_buf);
    }
    if (s_bus_mutex == nullptr)
    {
        s_bus_mutex = xSemaphoreCreateMutexStatic(&s_bus_mutex_buf);
    }
    if ((s_rdy_sem == nullptr) || (s_bus_mutex == nullptr))
    {
        return ESP_ERR_NO_MEM;
    }

    /* ESP_REQ (GPIO14): output, initialized LOW */
    gpio_config_t req_cfg = {};
    req_cfg.pin_bit_mask = (1ULL << ESP_PIN_REQ);
    req_cfg.mode = GPIO_MODE_OUTPUT;
    req_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    req_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    req_cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_set_level((gpio_num_t)ESP_PIN_REQ, 0);
    esp_err_t err = gpio_config(&req_cfg);
    if (err != ESP_OK)
    {
        return err;
    }

    /* MCU_RDY (GPIO9): input with pull-down, latched ANYEDGE ISR */
    gpio_config_t rdy_cfg = {};
    rdy_cfg.pin_bit_mask = (1ULL << ESP_PIN_MCU_RDY);
    rdy_cfg.mode = GPIO_MODE_INPUT;
    rdy_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    rdy_cfg.pull_down_en = GPIO_PULLDOWN_ENABLE;
    rdy_cfg.intr_type = GPIO_INTR_ANYEDGE;
    err = gpio_config(&rdy_cfg);
    if (err != ESP_OK)
    {
        return err;
    }

    err = gpio_install_isr_service(0);
    if ((err != ESP_OK) && (err != ESP_ERR_INVALID_STATE))
    {
        return err;
    }

    (void)gpio_isr_handler_remove((gpio_num_t)ESP_PIN_MCU_RDY);
    err = gpio_isr_handler_add((gpio_num_t)ESP_PIN_MCU_RDY, SpiLink_McuRdyIsr, nullptr);
    if (err != ESP_OK)
    {
        return err;
    }

    err = SpiLink_ConfigureBus();
    if (err != ESP_OK)
    {
        (void)gpio_isr_handler_remove((gpio_num_t)ESP_PIN_MCU_RDY);
        return err;
    }

    s_rdy_rise_count = 0U;
    s_rdy_fall_count = 0U;
    s_last_req_low_us = esp_timer_get_time();
    s_initialized = true;
    return ESP_OK;
}

esp_err_t SpiLink_Transact(const uint8_t tx_cmd[ESP_LINK_FRAME_SIZE],
                           uint8_t rx_rsp[ESP_LINK_FRAME_SIZE])
{
    if (!s_initialized || (s_spi_dev == nullptr))
    {
        return ESP_ERR_INVALID_STATE;
    }
    if ((tx_cmd == nullptr) || (rx_rsp == nullptr))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(s_bus_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    int64_t start_us = esp_timer_get_time();
    memcpy(s_dma_tx_buf, tx_cmd, ESP_LINK_FRAME_SIZE);
    memset(s_dma_rx_buf, 0, ESP_LINK_FRAME_SIZE);

    /* Ensure >= 200 us guard after previous ESP_REQ falling edge */
    SpiLink_EnforceReqGuard();

    /* Drain stale semaphore token and snapshot latched edge counters */
    (void)xSemaphoreTake(s_rdy_sem, 0);
    uint32_t rise0 = s_rdy_rise_count;
    uint32_t fall0 = s_rdy_fall_count;

    /* Phase 1: Assert ESP_REQ HIGH and wait for MCU_RDY rising edge */
    gpio_set_level((gpio_num_t)ESP_PIN_REQ, 1);

    if (!SpiLink_WaitForRise(rise0, ESP_LINK_TIMEOUT_CMD_RDY_MS))
    {
        SpiLink_DropReqAndRecover();
        portENTER_CRITICAL(&s_stats_mux);
        s_stats.timeouts_cmd_rdy++;
        s_stats.tx_err++;
        portEXIT_CRITICAL(&s_stats_mux);
        xSemaphoreGive(s_bus_mutex);
        return ESP_ERR_TIMEOUT;
    }

    uint32_t cmd_rise_count = rise0 + 1U;

    /* Clock 256-byte CMD frame */
    esp_err_t err = SpiLink_Transfer256(s_dma_tx_buf, s_dma_rx_buf);
    if (err != ESP_OK)
    {
        SpiLink_DropReqAndRecover();
        portENTER_CRITICAL(&s_stats_mux);
        s_stats.spi_errors++;
        s_stats.tx_err++;
        portEXIT_CRITICAL(&s_stats_mux);
        xSemaphoreGive(s_bus_mutex);
        return err;
    }

    /* Phase 2: Wait for MCU_RDY LOW (busy) then LOW->HIGH (RSP ready) */
    if (!SpiLink_WaitForFallOrNextRise(fall0,
                                       cmd_rise_count,
                                       ESP_LINK_TIMEOUT_MCU_BUSY_MS))
    {
        SpiLink_DropReqAndRecover();
        portENTER_CRITICAL(&s_stats_mux);
        s_stats.timeouts_rsp_rdy++;
        s_stats.tx_err++;
        portEXIT_CRITICAL(&s_stats_mux);
        xSemaphoreGive(s_bus_mutex);
        return ESP_ERR_TIMEOUT;
    }

    if (!SpiLink_WaitForRise(cmd_rise_count, ESP_LINK_TIMEOUT_RSP_RDY_MS))
    {
        SpiLink_DropReqAndRecover();
        portENTER_CRITICAL(&s_stats_mux);
        s_stats.timeouts_rsp_rdy++;
        s_stats.tx_err++;
        portEXIT_CRITICAL(&s_stats_mux);
        xSemaphoreGive(s_bus_mutex);
        return ESP_ERR_TIMEOUT;
    }

    /* Clock 256-byte RSP frame while transmitting NOP (all zeros) */
    memset(s_dma_rx_buf, 0, ESP_LINK_FRAME_SIZE);
    err = SpiLink_Transfer256(s_dma_nop_buf, s_dma_rx_buf);

    /* Drop ESP_REQ LOW and record timestamp for the >= 200 us guard */
    gpio_set_level((gpio_num_t)ESP_PIN_REQ, 0);
    s_last_req_low_us = esp_timer_get_time();

    if (err != ESP_OK)
    {
        vTaskDelay(pdMS_TO_TICKS(ESP_LINK_RECOVERY_WAIT_MS));
        s_last_req_low_us = esp_timer_get_time();
        portENTER_CRITICAL(&s_stats_mux);
        s_stats.spi_errors++;
        s_stats.tx_err++;
        portEXIT_CRITICAL(&s_stats_mux);
        xSemaphoreGive(s_bus_mutex);
        return err;
    }

    memcpy(rx_rsp, s_dma_rx_buf, ESP_LINK_FRAME_SIZE);
    uint32_t latency_us = (uint32_t)(s_last_req_low_us - start_us);

    portENTER_CRITICAL(&s_stats_mux);
    s_stats.tx_ok++;
    s_stats.last_latency_us = latency_us;
    portEXIT_CRITICAL(&s_stats_mux);

    xSemaphoreGive(s_bus_mutex);
    return ESP_OK;
}

esp_err_t SpiLink_ResetBus(void)
{
    if (!s_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (xSemaphoreTake(s_bus_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    SpiLink_DropReqAndRecover();

    if (s_spi_dev != nullptr)
    {
        (void)spi_bus_remove_device(s_spi_dev);
        s_spi_dev = nullptr;
    }
    (void)spi_bus_free(SPI_LINK_HOST);

    esp_err_t err = SpiLink_ConfigureBus();

    s_rdy_rise_count = 0U;
    s_rdy_fall_count = 0U;
    (void)xSemaphoreTake(s_rdy_sem, 0);

    portENTER_CRITICAL(&s_stats_mux);
    s_stats.bus_resets++;
    portEXIT_CRITICAL(&s_stats_mux);

    xSemaphoreGive(s_bus_mutex);
    return err;
}

void SpiLink_GetStats(SpiLinkStats_t *out)
{
    if (out == nullptr)
    {
        return;
    }

    portENTER_CRITICAL(&s_stats_mux);
    *out = s_stats;
    portEXIT_CRITICAL(&s_stats_mux);
}
