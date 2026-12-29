/*
 * nakano,battery-voltage-divider
 *
 * ZMK本体の zmk,battery-voltage-divider ドライバ（ZMK 0b5a103 時点）をもとに、
 * 電池残量（%）の計算式だけを差し替えたドライバ。
 * 以前は na-ka-no/zmk フォークの battery_common.c を直接書き換えていた処理を、
 * ZMK本体に手を入れずに済むよう外部モジュールへ移したもの。
 *
 * Copyright (c) 2020 The ZMK Contributors (original voltage divider driver)
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_battery_voltage_divider

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "nakano_battery.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

struct nakano_battery_value {
    uint16_t adc_raw;
    uint16_t millivolts;
    uint8_t state_of_charge;
};

/*
 * 電池電圧(mV) → 残量(%)
 *
 * 計算のしかたは設定アプリから選べる（nakano_battery_cfg_*。設定モジュールがないときは既定値）：
 *   0: これまでの式（直近の平均で、1950〜2350mV を 0〜100%）。旧フォークの lithium_ion_mv_to_pct() と
 *      同じ結果になるよう、式の形（整数除算のあとに 487.5 を引く）も含めてそのまま残している
 *   1: 直線（自分で決めた「空」と「満タン」の電圧の間を 0〜100%）
 *   2: ZMK 本体の標準（リチウムイオン：3450〜4200mV、app/src/battery.c の lithium_ion_mv_to_pct と同じ式）
 * 平均する回数（1〜10。既定 5）も選べる。0 のときの既定（5回）はこれまでと同じ。
 */
#define HISTORY_MAX 10

/* 左右とも src/split_cfg.c が定義する（設定アプリの値）。ここに弱い定義（__weak）を置くと、そちらが
 * 抜けてもビルドが通り、選んだ計算のしかたが効かないことに気づけない（実際にあった）。
 * 設定モジュールのない構成のときだけ、ここで既定値を決める */
#if !IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_NAKANO_SETTINGS)
int nakano_battery_cfg_mode(void) { return 0; }
int nakano_battery_cfg_min_mv(void) { return 1950; }
int nakano_battery_cfg_max_mv(void) { return 2350; }
int nakano_battery_cfg_avg(void) { return 5; }
#endif

/* ZMK（PC への Bluetooth の電池残量）に渡す値。既定はこの半分の残量そのまま。
 * 右手では設定モジュールが「左右の少ないほう」「平均」などに置き換える */
__weak uint8_t nakano_battery_report_pct(uint8_t own_pct) { return own_pct; }

static int16_t mv_history[HISTORY_MAX];
static uint8_t history_next;  /* 次に書く場所 */
static uint8_t history_count; /* 入っている数（最大 HISTORY_MAX） */
static int16_t last_avg_mv;
static int16_t last_mv;

static int16_t average_recent(void) {
    int n = CLAMP(nakano_battery_cfg_avg(), 1, HISTORY_MAX);
    if (n > history_count) {
        n = history_count;
    }
    if (n == 0) {
        return 0;
    }
    int32_t sum = 0;
    for (int i = 1; i <= n; i++) {
        sum += mv_history[(history_next + HISTORY_MAX - i) % HISTORY_MAX];
    }
    return sum / n;
}

static uint8_t pct_from_avg(int16_t avg_mv) {
    switch (nakano_battery_cfg_mode()) {
    case 1: {
        int lo = nakano_battery_cfg_min_mv(), hi = nakano_battery_cfg_max_mv();
        if (hi <= lo) {
            return 0;
        }
        if (avg_mv >= hi) {
            return 100;
        }
        if (avg_mv <= lo) {
            return 0;
        }
        return (avg_mv - lo) * 100 / (hi - lo);
    }
    case 2:
        if (avg_mv >= 4200) {
            return 100;
        } else if (avg_mv <= 3450) {
            return 0;
        }
        return avg_mv * 2 / 15 - 459;
    default:
        if (avg_mv >= 2350) {
            return 100;
        } else if (avg_mv <= 1950) {
            return 0;
        }
        return avg_mv / 4 - 487.5;
    }
}

static uint8_t nakano_mv_to_pct(int16_t bat_mv) {
    mv_history[history_next] = bat_mv;
    history_next = (history_next + 1) % HISTORY_MAX;
    if (history_count < HISTORY_MAX) {
        history_count++;
    }
    last_mv = bat_mv;
    last_avg_mv = average_recent();
    return pct_from_avg(last_avg_mv);
}

static int nakano_battery_channel_get(const struct nakano_battery_value *value,
                                      enum sensor_channel chan, struct sensor_value *val_out) {
    switch (chan) {
    case SENSOR_CHAN_GAUGE_VOLTAGE:
        val_out->val1 = value->millivolts / 1000;
        val_out->val2 = (value->millivolts % 1000) * 1000U;
        break;

    case SENSOR_CHAN_GAUGE_STATE_OF_CHARGE:
        val_out->val1 = nakano_battery_report_pct(value->state_of_charge);
        val_out->val2 = 0;
        break;

    default:
        return -ENOTSUP;
    }

    return 0;
}

struct io_channel_config {
    uint8_t channel;
};

struct bvd_config {
    struct io_channel_config io_channel;
    struct gpio_dt_spec power;
    uint32_t output_ohm;
    uint32_t full_ohm;
};

struct bvd_data {
    const struct device *adc;
    struct adc_channel_cfg acc;
    struct adc_sequence as;
    struct nakano_battery_value value;
};

static int bvd_sample_fetch(const struct device *dev, enum sensor_channel chan) {
    struct bvd_data *drv_data = dev->data;
    const struct bvd_config *drv_cfg = dev->config;
    struct adc_sequence *as = &drv_data->as;

    if (chan != SENSOR_CHAN_GAUGE_VOLTAGE && chan != SENSOR_CHAN_GAUGE_STATE_OF_CHARGE &&
        chan != SENSOR_CHAN_ALL) {
        LOG_DBG("Selected channel is not supported: %d.", chan);
        return -ENOTSUP;
    }

    int rc = 0;

#if DT_INST_NODE_HAS_PROP(0, power_gpios)
    rc = gpio_pin_set_dt(&drv_cfg->power, 1);
    if (rc != 0) {
        LOG_DBG("Failed to enable ADC power GPIO: %d", rc);
        return rc;
    }
    k_sleep(K_MSEC(10));
#endif

    rc = adc_read(drv_data->adc, as);
    as->calibrate = false;

    if (rc == 0) {
        int32_t val = drv_data->value.adc_raw;

        adc_raw_to_millivolts(adc_ref_internal(drv_data->adc), drv_data->acc.gain, as->resolution,
                              &val);

        uint16_t millivolts = val * (uint64_t)drv_cfg->full_ohm / drv_cfg->output_ohm;
        LOG_DBG("ADC raw %d ~ %d mV => %d mV", drv_data->value.adc_raw, val, millivolts);

        uint8_t percent = nakano_mv_to_pct(millivolts);
        LOG_DBG("Percent: %d", percent);

        drv_data->value.millivolts = millivolts;
        drv_data->value.state_of_charge = percent;
    } else {
        LOG_DBG("Failed to read ADC: %d", rc);
    }

#if DT_INST_NODE_HAS_PROP(0, power_gpios)
    int rc2 = gpio_pin_set_dt(&drv_cfg->power, 0);
    if (rc2 != 0) {
        LOG_DBG("Failed to disable ADC power GPIO: %d", rc2);
        return rc2;
    }
#endif

    return rc;
}

static int bvd_channel_get(const struct device *dev, enum sensor_channel chan,
                           struct sensor_value *val) {
    struct bvd_data *drv_data = dev->data;
    return nakano_battery_channel_get(&drv_data->value, chan, val);
}

static const struct sensor_driver_api bvd_api = {
    .sample_fetch = bvd_sample_fetch,
    .channel_get = bvd_channel_get,
};

static int bvd_init(const struct device *dev) {
    struct bvd_data *drv_data = dev->data;
    const struct bvd_config *drv_cfg = dev->config;

    if (drv_data->adc == NULL) {
        LOG_ERR("ADC failed to retrieve ADC driver");
        return -ENODEV;
    }

    int rc = 0;

#if DT_INST_NODE_HAS_PROP(0, power_gpios)
    if (!device_is_ready(drv_cfg->power.port)) {
        LOG_ERR("GPIO port for power control is not ready");
        return -ENODEV;
    }
    rc = gpio_pin_configure_dt(&drv_cfg->power, GPIO_OUTPUT_INACTIVE);
    if (rc != 0) {
        LOG_ERR("Failed to control feed %u: %d", drv_cfg->power.pin, rc);
        return rc;
    }
#endif

    drv_data->as = (struct adc_sequence){
        .channels = BIT(0),
        .buffer = &drv_data->value.adc_raw,
        .buffer_size = sizeof(drv_data->value.adc_raw),
        .oversampling = 4,
        .calibrate = true,
    };

#ifdef CONFIG_ADC_NRFX_SAADC
    drv_data->acc = (struct adc_channel_cfg){
        .gain = ADC_GAIN_1_6,
        .reference = ADC_REF_INTERNAL,
        .acquisition_time = ADC_ACQ_TIME(ADC_ACQ_TIME_MICROSECONDS, 40),
        .input_positive = SAADC_CH_PSELP_PSELP_AnalogInput0 + drv_cfg->io_channel.channel,
    };

    drv_data->as.resolution = 12;
#else
#error Unsupported ADC
#endif

    rc = adc_channel_setup(drv_data->adc, &drv_data->acc);
    LOG_DBG("AIN%u setup returned %d", drv_cfg->io_channel.channel, rc);

    return rc;
}

static struct bvd_data bvd_data = {.adc = DEVICE_DT_GET(DT_IO_CHANNELS_CTLR(DT_DRV_INST(0)))};

static const struct bvd_config bvd_cfg = {
    .io_channel =
        {
            DT_IO_CHANNELS_INPUT(DT_DRV_INST(0)),
        },
#if DT_INST_NODE_HAS_PROP(0, power_gpios)
    .power = GPIO_DT_SPEC_INST_GET(0, power_gpios),
#endif
    .output_ohm = DT_INST_PROP(0, output_ohms),
    .full_ohm = DT_INST_PROP(0, full_ohms),
};

DEVICE_DT_INST_DEFINE(0, &bvd_init, NULL, &bvd_data, &bvd_cfg, POST_KERNEL,
                      CONFIG_SENSOR_INIT_PRIORITY, &bvd_api);

/* ---- 設定アプリ用（drivers/battery/nakano_battery.h） ---- */
int nakano_battery_get(struct nakano_battery_reading *r) {
    const struct device *dev = DEVICE_DT_INST_GET(0);
    struct bvd_data *drv_data = dev->data;
    r->mv = last_mv;
    r->avg_mv = last_avg_mv;
    r->pct = drv_data->value.state_of_charge;
    r->samples = history_count;
    return history_count ? 0 : -ENODATA;
}

void nakano_battery_recompute(void) {
    const struct device *dev = DEVICE_DT_INST_GET(0);
    struct bvd_data *drv_data = dev->data;
    if (history_count) {
        last_avg_mv = average_recent();
        drv_data->value.state_of_charge = pct_from_avg(last_avg_mv);
    }
}
