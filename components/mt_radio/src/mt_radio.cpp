// On-board LoRa module driver for the Tab5 (SX1262 or LR2021) on top of RadioLib. See include/mt_radio.h.
// SPDX-License-Identifier: GPL-3.0-only
#include "mt_radio.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "EspHal.h"
#include "RadioLib.h"

static const char *TAG = "mt_radio";

namespace {
constexpr int8_t kMaxPowerDbm = 22; // SX1262 / LR2021 high-power PA limit; the US region limit (30) is above what the chip can do
constexpr size_t kMaxFrame = 255;
}

struct mt_radio {
    EspHal *hal = nullptr;
    Module *mod = nullptr;
    SX1262 *sx = nullptr;
    LR2021 *lr = nullptr;
    PhysicalLayer *phy = nullptr;
    mt_radio_chip_t chip = MT_RADIO_NONE;
    TaskHandle_t task = nullptr;
    volatile bool irq = false;
    int last_err = 0;
    uint32_t crc_errors = 0;
    mt_radio_pins_t pins = {};
};

static mt_radio *s_active = nullptr; // RadioLib's interrupt hook takes a plain function, so one instance owns it

// Runs in the GPIO ISR (installed with flags 0: handlers may live in flash). Only sets a flag and wakes the radio task.
static void radio_isr(void)
{
    mt_radio *r = s_active;
    if (!r) return;
    r->irq = true;
    if (r->task) {
        BaseType_t woken = pdFALSE;
        vTaskNotifyGiveFromISR(r->task, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

void mt_radio_default_pins(mt_radio_pins_t *p)
{
    if (!p) return;
    p->sck = 5;
    p->miso = 19;
    p->mosi = 18;
    p->nss = 33;
    p->irq = 46;
    p->busy = 6;
    p->spi_host = (int)SPI2_HOST;
    p->spi_hz = 8000000;
}

static int8_t clamp_power(const mt_radio_plan_t &plan)
{
    int p = plan.tx_power_dbm;
    if (p > kMaxPowerDbm) p = kMaxPowerDbm;
    if (p < -9) p = -9;
    return (int8_t)p;
}

static void free_chip(mt_radio *r)
{
    delete r->sx;
    delete r->lr;
    delete r->mod;
    r->sx = nullptr;
    r->lr = nullptr;
    r->mod = nullptr;
    r->phy = nullptr;
}

static bool try_sx1262(mt_radio *r, const mt_radio_plan_t &p, int *status)
{
    // E22-900M22S: 1.8 V TCXO on DIO3. If that fails (but the chip answered), retry without a TCXO.
    const float tcxo[2] = {1.8f, 0.0f};
    for (int i = 0; i < 2; i++) {
        r->mod = new Module(r->hal, r->pins.nss, r->pins.irq, RADIOLIB_NC, r->pins.busy);
        r->sx = new SX1262(r->mod);
        *status = r->sx->begin(p.freq_hz / 1e6f, p.bw_hz / 1000.0f, p.sf, p.cr, p.sync_word, clamp_power(p), p.preamble_symbols,
                               tcxo[i]);
        if (*status == RADIOLIB_ERR_NONE) {
            r->phy = r->sx;
            r->chip = MT_RADIO_SX1262;
            return true;
        }
        free_chip(r);
        if (*status == RADIOLIB_ERR_CHIP_NOT_FOUND) return false;
    }
    return false;
}

static bool try_lr2021(mt_radio *r, const mt_radio_plan_t &p, int *status)
{
    // Core2021-HF: crystal. If that fails (but the chip answered), retry with a 1.6 V TCXO.
    const float tcxo[2] = {0.0f, 1.6f};
    for (int i = 0; i < 2; i++) {
        r->mod = new Module(r->hal, r->pins.nss, r->pins.irq, RADIOLIB_NC, r->pins.busy);
        r->lr = new LR2021(r->mod);
        *status = r->lr->begin(p.freq_hz / 1e6f, p.bw_hz / 1000.0f, p.sf, p.cr, p.sync_word, clamp_power(p), p.preamble_symbols,
                               tcxo[i]);
        if (*status == RADIOLIB_ERR_NONE) {
            r->phy = r->lr;
            r->chip = MT_RADIO_LR2021;
            return true;
        }
        free_chip(r);
        if (*status == RADIOLIB_ERR_CHIP_NOT_FOUND) return false;
    }
    return false;
}

mt_radio_t *mt_radio_open(const mt_radio_pins_t *pins, int *err)
{
    int dummy;
    if (!err) err = &dummy;
    if (s_active) { *err = MT_RADIO_ERR_ARG; return nullptr; }
    mt_radio_pins_t pp;
    if (pins) pp = *pins; else mt_radio_default_pins(&pp);

    mt_radio_plan_t plan;
    if (mt_radio_plan(mt_region_us(), MT_PRESET_LONG_FAST, nullptr, 0, 0, kMaxPowerDbm, false, &plan) != 0) {
        *err = MT_RADIO_ERR_ARG;
        return nullptr;
    }

    // RadioLib's EspHal installs the service with ESP_INTR_FLAG_IRAM; our handler is in flash, so install it first with 0.
    esp_err_t ie = gpio_install_isr_service(0);
    if (ie != ESP_OK && ie != ESP_ERR_INVALID_STATE) ESP_LOGW(TAG, "gpio_install_isr_service: %s", esp_err_to_name(ie));

    mt_radio *r = new mt_radio();
    r->pins = pp;
    r->task = xTaskGetCurrentTaskHandle();
    r->hal = new EspHal(pp.sck, pp.miso, pp.mosi, (spi_host_device_t)pp.spi_host, pp.spi_hz);

    int st_sx = 0, st_lr = 0;
    bool ok = try_sx1262(r, plan, &st_sx);
    if (!ok && st_sx == RADIOLIB_ERR_CHIP_NOT_FOUND) ok = try_lr2021(r, plan, &st_lr);
    if (!ok) {
        *err = (st_sx == RADIOLIB_ERR_CHIP_NOT_FOUND && st_lr == RADIOLIB_ERR_CHIP_NOT_FOUND) ? MT_RADIO_ERR_NOT_FOUND
                                                                                                : MT_RADIO_ERR_INIT;
        ESP_LOGW(TAG, "no LoRa module (SX1262 status %d, LR2021 status %d)", st_sx, st_lr);
        // Release the pins we configured so the M5-Bus users of G5/G18/G19 are not disturbed.
        const int pins_to_free[] = {pp.sck, pp.miso, pp.mosi, pp.nss, pp.irq, pp.busy};
        delete r->hal;
        for (int g : pins_to_free)
            if (g >= 0) gpio_reset_pin((gpio_num_t)g);
        delete r;
        return nullptr;
    }
    if (r->sx) r->sx->setDio2AsRfSwitch(true); // E22 modules wire TXEN/RXEN to DIO2 (harmless where unused)
    s_active = r;
    r->phy->setPacketReceivedAction(radio_isr); // the same interrupt line also reports TX done
    ESP_LOGI(TAG, "LoRa module: %s", mt_radio_chip_name(r->chip));
    return r;
}

void mt_radio_close(mt_radio_t *r)
{
    if (!r) return;
    if (r->phy) {
        r->phy->clearPacketReceivedAction();
        r->phy->sleep();
    }
    if (s_active == r) s_active = nullptr;
    free_chip(r);
    delete r->hal;
    const int pins_to_free[] = {r->pins.sck, r->pins.miso, r->pins.mosi, r->pins.nss, r->pins.irq, r->pins.busy};
    for (int g : pins_to_free)
        if (g >= 0) gpio_reset_pin((gpio_num_t)g);
    delete r;
}

mt_radio_chip_t mt_radio_chip(const mt_radio_t *r) { return r ? r->chip : MT_RADIO_NONE; }

const char *mt_radio_chip_name(mt_radio_chip_t chip)
{
    switch (chip) {
    case MT_RADIO_SX1262: return "SX1262 (E22-900M22S)";
    case MT_RADIO_LR2021: return "LR2021 (Core2021-HF)";
    default: return "none";
    }
}

int mt_radio_last_error(const mt_radio_t *r) { return r ? r->last_err : 0; }
uint32_t mt_radio_crc_errors(const mt_radio_t *r) { return r ? r->crc_errors : 0; }

int mt_radio_configure(mt_radio_t *r, const mt_radio_plan_t *plan)
{
    if (!r || !plan || !r->phy) return MT_RADIO_ERR_ARG;
    float freq = plan->freq_hz / 1e6f, bw = plan->bw_hz / 1000.0f;
    int8_t pw = clamp_power(*plan);
    r->phy->standby();
    int st = RADIOLIB_ERR_NONE;
#define STEP(call) do { int s_ = (call); if (st == RADIOLIB_ERR_NONE) st = s_; } while (0)
    if (r->sx) {
        STEP(r->sx->setBandwidth(bw));
        STEP(r->sx->setSpreadingFactor(plan->sf));
        STEP(r->sx->setCodingRate(plan->cr));
        STEP(r->sx->setFrequency(freq));
        STEP(r->sx->setSyncWord(plan->sync_word));
        STEP(r->sx->setPreambleLength(plan->preamble_symbols));
        STEP(r->sx->setCRC(2));
        STEP(r->sx->explicitHeader());
        STEP(r->sx->setOutputPower(pw));
    } else if (r->lr) {
        STEP(r->lr->setBandwidth(bw));
        STEP(r->lr->setSpreadingFactor(plan->sf));
        STEP(r->lr->setCodingRate(plan->cr));
        STEP(r->lr->setFrequency(freq));
        STEP(r->lr->setSyncWord(plan->sync_word));
        STEP(r->lr->setPreambleLength(plan->preamble_symbols));
        STEP(r->lr->setCRC(2));
        STEP(r->lr->explicitHeader());
        STEP(r->lr->setOutputPower(pw));
    }
#undef STEP
    r->last_err = st;
    if (st != RADIOLIB_ERR_NONE) ESP_LOGW(TAG, "configure failed: %d", st);
    return st == RADIOLIB_ERR_NONE ? MT_RADIO_OK : MT_RADIO_ERR_CONFIG;
}

int mt_radio_start_receive(mt_radio_t *r)
{
    if (!r || !r->phy) return MT_RADIO_ERR_ARG;
    r->irq = false;
    int st = r->phy->startReceive();
    r->last_err = st;
    return st == RADIOLIB_ERR_NONE ? MT_RADIO_OK : MT_RADIO_ERR_RX;
}

int mt_radio_wait(mt_radio_t *r, uint32_t timeout_ms)
{
    if (!r) return 0;
    if (r->irq) return 1;
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms));
    return r->irq ? 1 : 0;
}

int mt_radio_read_frame(mt_radio_t *r, uint8_t *buf, size_t cap, size_t *len, float *snr_db, int *rssi_dbm)
{
    if (!r || !r->phy || !buf || !len) return MT_RADIO_ERR_ARG;
    if (!r->irq) return 0;
    r->irq = false;
    int result = 0;
    size_t n = r->phy->getPacketLength();
    if (n == 0) {
        // spurious interrupt (no packet): just keep listening
    } else if (n > kMaxFrame || n > cap) {
        result = MT_RADIO_ERR_RX;
    } else {
        int st = r->phy->readData(buf, n);
        r->last_err = st;
        if (st == RADIOLIB_ERR_NONE) {
            *len = n;
            if (snr_db) *snr_db = r->phy->getSNR();
            if (rssi_dbm) *rssi_dbm = (int)r->phy->getRSSI();
            result = 1;
        } else if (st == RADIOLIB_ERR_CRC_MISMATCH) {
            r->crc_errors++;
        } else {
            result = MT_RADIO_ERR_RX;
        }
    }
    r->phy->startReceive();
    return result;
}

int mt_radio_transmit(mt_radio_t *r, const uint8_t *data, size_t len, uint32_t timeout_ms)
{
    if (!r || !r->phy || !data || len == 0 || len > kMaxFrame) return MT_RADIO_ERR_ARG;
    r->phy->standby();
    r->irq = false;
    int st = r->phy->startTransmit(data, len);
    r->last_err = st;
    if (st != RADIOLIB_ERR_NONE) {
        r->phy->startReceive();
        return MT_RADIO_ERR_TX;
    }
    TickType_t start = xTaskGetTickCount();
    TickType_t limit = pdMS_TO_TICKS(timeout_ms);
    bool done = false;
    while (!(done = r->irq)) {
        TickType_t used = xTaskGetTickCount() - start;
        if (used >= limit) break;
        ulTaskNotifyTake(pdTRUE, limit - used);
    }
    r->phy->finishTransmit();
    r->irq = false;
    r->phy->startReceive();
    return done ? MT_RADIO_OK : MT_RADIO_ERR_TIMEOUT;
}

int mt_radio_channel_busy(mt_radio_t *r)
{
    if (!r || !r->phy) return MT_RADIO_ERR_ARG;
    r->phy->standby();
    int st = r->phy->scanChannel();
    r->last_err = st;
    r->phy->startReceive();
    if (st == RADIOLIB_LORA_DETECTED) return 1;
    if (st == RADIOLIB_CHANNEL_FREE) return 0;
    return MT_RADIO_ERR_RX;
}
