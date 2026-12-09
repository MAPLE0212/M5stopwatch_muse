/*
 * Unit CamS3-5MP → M5Stack StopWatch: Grove ケーブル 1 本で写真を渡すファーム。
 *
 * CamS3-5MP の Grove（HY2.0-4P）は ESP32-S3 の USB D-/D+（G19/G20）に
 * つながっている。起動後に USB の pad を切り、UART1 に付け替える。
 *   黄 G20 = TX  → StopWatch 黄 G10 (RX)
 *   白 G19 = RX  ← StopWatch 白 G11 (TX)
 *   赤 5V / 黒 GND は StopWatch の Grove 5V 出力から。
 *
 * やりとり（2 Mbaud 8N1、1 行 1 コマンド）:
 *   "CAP"   → "JPG0" + 長さ(u32 LE) + CRC32(u32 LE, esp_rom_crc32_le(0,..)) + JPEG
 *             失敗時は "ERR0" + 0 + 0
 *   "PING"  → "PONG"（カメラ準備よし）/ "PONX"（カメラの起動に失敗）
 *   "INFO"  → "TXT0" + 長さ + 0 + 状態の文字列
 *   "LOGS"  → "TXT0" + 長さ + 0 + 起動からのログ（最後の 6 KB）
 *   "CFG n" → カメラを設定 n で初期化し直して "TXT0" で結果（診断用）
 *   "PINS"  → "TXT0" でカメラ信号線の 200 ms あたりの変化回数（診断用）
 *
 * このファームが動いている間 USB は使えない。書き換えは付属の Grove2USB-C で
 * G0 を GND に落として電源を入れ、ダウンロードモードで行う。
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_camera.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/io_mux_reg.h"
#include "soc/gpio_periph.h"
#include "soc/soc.h"
#include "soc/usb_serial_jtag_reg.h"

static const char *TAG = "cams3_grove";

#define LINK_UART UART_NUM_1
#define LINK_TX GPIO_NUM_20
#define LINK_RX GPIO_NUM_19
#define LINK_BAUD 2000000

#define PIN_LED GPIO_NUM_14

/* ---- ログを貯めて LOGS で返す ---- */
#define LOG_CAP 6144
static char s_log[LOG_CAP];
static size_t s_log_head, s_log_len;
static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_orig_vprintf;

static int log_vprintf(const char *fmt, va_list ap)
{
    char line[256];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(line, sizeof(line), fmt, copy);
    va_end(copy);
    if (n > 0) {
        if (n > (int)sizeof(line) - 1) n = sizeof(line) - 1;
        taskENTER_CRITICAL(&s_log_mux);
        for (int i = 0; i < n; i++) {
            s_log[(s_log_head + s_log_len) % LOG_CAP] = line[i];
            if (s_log_len < LOG_CAP) s_log_len++;
            else s_log_head = (s_log_head + 1) % LOG_CAP;
        }
        taskEXIT_CRITICAL(&s_log_mux);
    }
    return s_orig_vprintf ? s_orig_vprintf(fmt, ap) : n;
}

/* ---- カメラ設定 ---- */
typedef struct {
    const char *name;
    framesize_t size;
    int xclk;
    int fb_count;
    camera_grab_mode_t grab;
    bool ledc_xclk;   /* XCLK を LEDC で自前に出す（ドライバーには渡さない） */
} preset_t;

static const preset_t s_presets[] = {
    { "HD/20MHz/fb1/empty", FRAMESIZE_HD, 20000000, 1, CAMERA_GRAB_WHEN_EMPTY, false },
    { "VGA/20MHz/fb1/empty", FRAMESIZE_VGA, 20000000, 1, CAMERA_GRAB_WHEN_EMPTY, false },
    { "HD/20MHz/fb2/latest", FRAMESIZE_HD, 20000000, 2, CAMERA_GRAB_LATEST, false },
    { "HD/10MHz/fb1/empty", FRAMESIZE_HD, 10000000, 1, CAMERA_GRAB_WHEN_EMPTY, false },
    { "QVGA/20MHz/fb1/empty", FRAMESIZE_QVGA, 20000000, 1, CAMERA_GRAB_WHEN_EMPTY, false },
    { "UXGA/20MHz/fb1/empty", FRAMESIZE_UXGA, 20000000, 1, CAMERA_GRAB_WHEN_EMPTY, false },
    { "HD/LEDC20MHz/fb1/empty", FRAMESIZE_HD, 20000000, 1, CAMERA_GRAB_WHEN_EMPTY, true },
    { "VGA/LEDC10MHz/fb1/empty", FRAMESIZE_VGA, 10000000, 1, CAMERA_GRAB_WHEN_EMPTY, true },
};
#define PRESETS (int)(sizeof(s_presets) / sizeof(s_presets[0]))

static bool s_cam_ok;
static int s_preset = -1;
static esp_err_t s_init_err;
static RTC_NOINIT_ATTR uint32_t s_boots;   /* リセットをまたいで数える（電源不足の確認用） */
static char s_last[112] = "none";

static esp_err_t camera_start(int p)
{
    if (s_cam_ok) {
        esp_camera_deinit();
        s_cam_ok = false;
    }
    const preset_t *ps = &s_presets[p];
    if (ps->ledc_xclk) {
        ledc_timer_config_t t = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .duty_resolution = LEDC_TIMER_1_BIT,
            .timer_num = LEDC_TIMER_1,
            .freq_hz = ps->xclk,
            .clk_cfg = LEDC_AUTO_CLK,
        };
        ledc_channel_config_t ch = {
            .gpio_num = 11,
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = LEDC_CHANNEL_1,
            .timer_sel = LEDC_TIMER_1,
            .duty = 1,
        };
        esp_err_t e = ledc_timer_config(&t);
        if (e == ESP_OK) e = ledc_channel_config(&ch);
        ESP_LOGI(TAG, "LEDC XCLK %d Hz: %s", ps->xclk, esp_err_to_name(e));
    }
    /* hal_config.h of m5stack/UnitCamS3-UserDemo (unitcams3-5mp branch) */
    camera_config_t c = {
        .pin_pwdn = -1,
        .pin_reset = 21,
        .pin_xclk = ps->ledc_xclk ? -1 : 11,
        .pin_sccb_sda = 17,
        .pin_sccb_scl = 41,
        .pin_d7 = 13, .pin_d6 = 4, .pin_d5 = 10, .pin_d4 = 5,
        .pin_d3 = 7, .pin_d2 = 16, .pin_d1 = 15, .pin_d0 = 6,
        .pin_vsync = 42,
        .pin_href = 18,
        .pin_pclk = 12,
        .xclk_freq_hz = ps->xclk,
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_JPEG,
        .frame_size = ps->size,
        .jpeg_quality = 12,
        .fb_count = ps->fb_count,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = ps->grab,
    };
    esp_err_t err = esp_camera_init(&c);
    s_init_err = err;
    s_cam_ok = err == ESP_OK;
    s_preset = p;
    if (s_cam_ok) {
        sensor_t *s = esp_camera_sensor_get();
        if (s && s->set_quality) {
            s->set_quality(s, 1);   /* MEGA_CCM: 0 high / 1 default / 2 low */
        }
        ESP_LOGI(TAG, "camera ready: %s (pid 0x%x)", ps->name, s ? s->id.PID : 0);
    } else {
        ESP_LOGE(TAG, "camera init failed (%s): %s", ps->name, esp_err_to_name(err));
    }
    return err;
}

static void led(bool on)
{
    gpio_set_level(PIN_LED, on ? 0 : 1);
}

static void send_header(const char magic[4], uint32_t len, uint32_t crc)
{
    uint8_t h[12];
    memcpy(h, magic, 4);
    memcpy(h + 4, &len, 4);
    memcpy(h + 8, &crc, 4);
    uart_write_bytes(LINK_UART, h, sizeof(h));
}

static void send_text(const char *t, size_t n)
{
    send_header("TXT0", (uint32_t)n, 0);
    uart_write_bytes(LINK_UART, t, n);
}

/* 1 枚撮る。古い絵を 1 枚捨ててから。 */
static camera_fb_t *grab(int64_t *ms)
{
    int64_t t0 = esp_timer_get_time();
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) {
        esp_camera_fb_return(fb);
        fb = esp_camera_fb_get();
    }
    *ms = (esp_timer_get_time() - t0) / 1000;
    return fb;
}

static void capture_and_send(void)
{
    if (!s_cam_ok) {
        send_header("ERR0", 0, 0);
        return;
    }
    led(true);
    int64_t ms;
    camera_fb_t *fb = grab(&ms);
    if (!fb || fb->format != PIXFORMAT_JPEG || fb->len < 4) {
        snprintf(s_last, sizeof(s_last), "fail fb=%d fmt=%d len=%u after %lldms", fb != NULL,
                 fb ? (int)fb->format : -1, fb ? (unsigned)fb->len : 0, (long long)ms);
        ESP_LOGW(TAG, "%s", s_last);
        if (fb) esp_camera_fb_return(fb);
        send_header("ERR0", 0, 0);
        led(false);
        return;
    }
    int64_t t1 = esp_timer_get_time();
    uint32_t crc = esp_rom_crc32_le(0, fb->buf, fb->len);
    send_header("JPG0", (uint32_t)fb->len, crc);
    uart_write_bytes(LINK_UART, fb->buf, fb->len);
    uart_wait_tx_done(LINK_UART, pdMS_TO_TICKS(3000));
    snprintf(s_last, sizeof(s_last), "ok %ux%u %u bytes, grab %lldms send %lldms", fb->width, fb->height,
             (unsigned)fb->len, (long long)ms, (long long)(esp_timer_get_time() - t1) / 1000);
    ESP_LOGI(TAG, "%s", s_last);
    esp_camera_fb_return(fb);
    led(false);
}

static void link_init(void)
{
    /* G19/G20 を USB PHY から切り離して普通の GPIO にする */
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_DP_PULLUP);
    gpio_reset_pin(LINK_TX);
    gpio_reset_pin(LINK_RX);

    const uart_config_t cfg = {
        .baud_rate = LINK_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(LINK_UART, 1024, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LINK_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(LINK_UART, LINK_TX, LINK_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    gpio_set_pull_mode(LINK_RX, GPIO_PULLUP_ONLY);
}

/* 200 ms のあいだ各ピンの変化回数を数える（信号が出ているかの確認） */
static int pins_report(char *t, size_t cap)
{
    static const int pins[] = { 11, 12, 42, 18, 6, 13 };
    static const char *const names[] = { "XCLK11", "PCLK12", "VSYNC42", "HREF18", "D0_6", "D7_13" };
    int counts[6] = { 0 }, last[6];
    for (int i = 0; i < 6; i++) {
        PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[pins[i]]);
        last[i] = gpio_get_level(pins[i]);
    }
    int64_t end = esp_timer_get_time() + 200000;
    while (esp_timer_get_time() < end) {
        for (int i = 0; i < 6; i++) {
            int v = gpio_get_level(pins[i]);
            if (v != last[i]) {
                counts[i]++;
                last[i] = v;
            }
        }
    }
    int n = snprintf(t, cap, "edges/200ms:");
    for (int i = 0; i < 6; i++) n += snprintf(t + n, cap - n, " %s=%d", names[i], counts[i]);
    return n;
}

static bool ends_with(const char *line, const char *word)
{
    size_t a = strlen(line), b = strlen(word);
    return a >= b && !strcmp(line + a - b, word);
}

static void handle(const char *line)
{
    const char *cfg = strstr(line, "CFG ");
    if (ends_with(line, "CAP")) {
        capture_and_send();
    } else if (ends_with(line, "PING")) {
        uart_write_bytes(LINK_UART, s_cam_ok ? "PONG" : "PONX", 4);
    } else if (ends_with(line, "INFO")) {
        sensor_t *s = s_cam_ok ? esp_camera_sensor_get() : NULL;
        char t[320];
        int n = snprintf(t, sizeof(t), "boots=%u reset=%d preset=%d(%s) init=%s pid=0x%x up=%llds last=%s",
                         (unsigned)s_boots, (int)esp_reset_reason(), s_preset,
                         s_preset >= 0 ? s_presets[s_preset].name : "-", esp_err_to_name(s_init_err),
                         s ? s->id.PID : 0, (long long)(esp_timer_get_time() / 1000000), s_last);
        send_text(t, (size_t)n);
    } else if (ends_with(line, "PINS")) {
        char t[200];
        int n = pins_report(t, sizeof(t));
        send_text(t, (size_t)n);
    } else if (ends_with(line, "LOGS")) {
        char *t = malloc(LOG_CAP);
        size_t n = 0;
        if (t) {
            taskENTER_CRITICAL(&s_log_mux);
            for (; n < s_log_len; n++) t[n] = s_log[(s_log_head + n) % LOG_CAP];
            taskEXIT_CRITICAL(&s_log_mux);
            send_text(t, n);
            free(t);
        } else {
            send_text("no memory", 9);
        }
    } else if (cfg) {
        int p = atoi(cfg + 4);
        char t[320];
        int n;
        if (p < 0 || p >= PRESETS) {
            n = snprintf(t, sizeof(t), "presets 0..%d", PRESETS - 1);
        } else {
            esp_err_t err = camera_start(p);
            int64_t ms = 0;
            camera_fb_t *fb = err == ESP_OK ? grab(&ms) : NULL;
            n = snprintf(t, sizeof(t), "cfg %d %s: init=%s grab=%s len=%u %lldms | ", p, s_presets[p].name,
                         esp_err_to_name(err), fb ? "ok" : "fail", fb ? (unsigned)fb->len : 0, (long long)ms);
            if (fb) esp_camera_fb_return(fb);
            n += pins_report(t + n, sizeof(t) - n);
        }
        send_text(t, (size_t)n);
    }
}

void app_main(void)
{
    s_orig_vprintf = esp_log_set_vprintf(log_vprintf);
    if (esp_reset_reason() == ESP_RST_POWERON) {
        s_boots = 0;
    }
    s_boots++;

    gpio_reset_pin(PIN_LED);
    gpio_set_direction(PIN_LED, GPIO_MODE_OUTPUT);
    led(true);
    link_init();
    camera_start(0);
    led(false);

    char line[32];
    size_t n = 0;
    for (;;) {
        uint8_t c;
        if (uart_read_bytes(LINK_UART, &c, 1, portMAX_DELAY) != 1) continue;
        if (c != '\n') {
            if (n < sizeof(line) - 1) line[n++] = (char)c;
            else n = 0;   /* 長すぎる行はゴミとして捨てる */
            continue;
        }
        line[n] = '\0';
        n = 0;
        handle(line);
    }
}
