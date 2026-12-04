/*
 * Audio, camera and motion probe for device tests of tab5_audio, tab5_camera, tab5_imu and sapp_scan.
 *
 * Not an app for people. The display is started (it shares the CSI PHY's supply with the camera)
 * but shows nothing; everything is driven from the console:
 *
 *   ainit [rate]              start the codecs (default 48000 Hz)
 *   astat                     rate, volume, speaker, headphones and the detect line as read
 *   avol <pct> | aspk on|off | again <dB>
 *   aloop <hz> <dBFS> <ms> [l|r|lr]
 *                             play a sine (hz 0 = silence) while capturing; per input channel
 *                             (mic L, echo ref, mic R, headset): rms, the level at hz and at an
 *                             off-tone frequency, all in dBFS; frames read and written
 *   cinit rgb565|uyvy|rgb888  open the camera | cstat | cclose
 *   cgrab [n]                 take n frames: size, stride, luma mean/min/max, frame interval
 *   cscan [div]               read codes in a camera frame scaled down by div (1, 2 or 4)
 *   scantest                  read a QR code drawn in memory (timing on the P4)
 *   iinit                     start the motion sensor (tab5_imu)
 *   iread [n]                 n readings 20 ms apart: mean acceleration (g) and its magnitude,
 *                             mean and largest rotation rate (deg/s), temperature
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "board.h"
#include "sapp.h"
#include "sapp_console.h"
#include "tab5_audio.h"
#include "tab5_camera.h"
#include "tab5_imu.h"
#include "sapp_scan.h"
#include "scan_vectors.h"

static const char *TAG = "avprobe";

#define BLOCK 480       /* 10 ms at 48 kHz */

/* ---------------------------------------------------------------- audio */

typedef struct {
    float hz, amp;
    int ms;
    bool left, right;
    volatile size_t written;
    volatile bool done;
} play_t;

static void play_task(void *arg)
{
    play_t *p = arg;
    int16_t *buf = heap_caps_malloc(BLOCK * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    double ph = 0, step = 2 * M_PI * p->hz / audio_rate();
    int64_t end = esp_timer_get_time() + (int64_t)p->ms * 1000;
    while (buf && esp_timer_get_time() < end) {
        for (int i = 0; i < BLOCK; i++) {
            int16_t v = (int16_t)lrint(p->amp * 32767.0 * sin(ph));
            ph += step;
            if (ph > 2 * M_PI) {
                ph -= 2 * M_PI;
            }
            buf[2 * i] = p->left ? v : 0;
            buf[2 * i + 1] = p->right ? v : 0;
        }
        p->written += audio_write(buf, BLOCK, 200);
    }
    if (buf) {
        memset(buf, 0, BLOCK * 2 * sizeof(int16_t));
        audio_write(buf, BLOCK, 200);
        free(buf);
    }
    p->done = true;
    vTaskDelete(NULL);
}

/* Goertzel power of x[0..n-1] (stride `step`) at frequency f, as the amplitude of a sine. */
static double tone_amp(const int16_t *x, int n, int step, double f, double rate)
{
    double w = 2 * M_PI * f / rate, c = 2 * cos(w), s1 = 0, s2 = 0;
    for (int i = 0; i < n; i++) {
        double s0 = x[i * step] + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    double re = s1 - s2 * cos(w), im = s2 * sin(w);
    return 2 * sqrt(re * re + im * im) / n;
}

static double dbfs(double amp)
{
    return amp > 0 ? 20 * log10(amp / 32768.0) : -200;
}

static void cmd_ainit(int argc, char **argv)
{
    int rate = argc > 1 ? atoi(argv[1]) : 48000;
    esp_err_t err = audio_init(rate);
    if (err != ESP_OK) {
        console_err("audio_init: %s", esp_err_to_name(err));
        return;
    }
    console_ok("audio rate=%u", (unsigned)audio_rate());
}

static void cmd_astat(int argc, char **argv)
{
    console_ok("audio ready=%d rate=%u vol=%d speaker=%d headphones=%d hp_raw=%d gain=%.1f", audio_ready(),
               (unsigned)audio_rate(), audio_volume(), audio_speaker_on(), audio_headphones(),
               audio_hp_detect_raw(), audio_mic_gain());
}

static void cmd_avol(int argc, char **argv)
{
    if (argc < 2) {
        console_err("usage: avol <pct>");
        return;
    }
    esp_err_t err = audio_set_volume(atoi(argv[1]));
    err == ESP_OK ? console_ok("vol=%d", audio_volume()) : console_err("%s", esp_err_to_name(err));
}

static void cmd_aspk(int argc, char **argv)
{
    if (argc < 2) {
        console_err("usage: aspk on|off");
        return;
    }
    esp_err_t err = audio_speaker(!strcmp(argv[1], "on"));
    err == ESP_OK ? console_ok("speaker=%d", audio_speaker_on()) : console_err("%s", esp_err_to_name(err));
}

static void cmd_again(int argc, char **argv)
{
    if (argc < 2) {
        console_err("usage: again <dB>");
        return;
    }
    esp_err_t err = audio_set_mic_gain(strtof(argv[1], NULL));
    err == ESP_OK ? console_ok("gain=%.1f", audio_mic_gain()) : console_err("%s", esp_err_to_name(err));
}

static void cmd_aloop(int argc, char **argv)
{
    if (argc < 4 || !audio_ready()) {
        console_err("%s", audio_ready() ? "usage: aloop <hz> <dBFS> <ms> [l|r|lr]" : "ainit first");
        return;
    }
    static play_t p;
    memset(&p, 0, sizeof(p));
    p.hz = strtof(argv[1], NULL);
    p.amp = p.hz > 0 ? powf(10, strtof(argv[2], NULL) / 20) : 0;
    p.ms = atoi(argv[3]);
    const char *ch = argc > 4 ? argv[4] : "lr";
    p.left = strchr(ch, 'l') != NULL;
    p.right = strchr(ch, 'r') != NULL;
    if (p.ms < 300 || p.ms > 20000) {
        console_err("ms: 300..20000");
        return;
    }
    double rate = audio_rate();
    double f = p.hz > 0 ? p.hz : 1000, off = f * 1.37;
    int16_t *in = heap_caps_malloc(BLOCK * AUDIO_IN_CHANNELS * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!in) {
        console_err("no memory");
        return;
    }
    xTaskCreate(play_task, "aplay", 4096, &p, 6, NULL);
    double sq[4] = {0}, tone[4] = {0}, offt[4] = {0};
    long n = 0, blocks = 0;
    size_t got_total = 0;
    int64_t t0 = esp_timer_get_time();
    while (!p.done) {
        size_t got = audio_read(in, BLOCK, 200);
        got_total += got;
        /* The first 200 ms settle (amplifier, room): left out of the levels. */
        if (got < BLOCK || esp_timer_get_time() - t0 < 200000) {
            continue;
        }
        for (int c = 0; c < 4; c++) {
            for (int i = 0; i < BLOCK; i++) {
                double v = in[i * 4 + c];
                sq[c] += v * v;
            }
            tone[c] += tone_amp(in + c, BLOCK, 4, f, rate);
            offt[c] += tone_amp(in + c, BLOCK, 4, off, rate);
        }
        n += BLOCK;
        blocks++;
    }
    free(in);
    if (!blocks) {
        console_err("no audio captured (read %u frames)", (unsigned)got_total);
        return;
    }
    char r[4][12], t[4][12], o[4][12];
    for (int c = 0; c < 4; c++) {
        snprintf(r[c], sizeof(r[c]), "%.1f", 10 * log10(sq[c] / n / (32768.0 * 32768.0) + 1e-20));
        snprintf(t[c], sizeof(t[c]), "%.1f", dbfs(tone[c] / blocks));
        snprintf(o[c], sizeof(o[c]), "%.1f", dbfs(offt[c] / blocks));
    }
    console_ok("aloop hz=%.0f rms=%s,%s,%s,%s tone=%s,%s,%s,%s off=%s,%s,%s,%s read=%u written=%u", p.hz, r[0], r[1],
               r[2], r[3], t[0], t[1], t[2], t[3], o[0], o[1], o[2], o[3], (unsigned)got_total, (unsigned)p.written);
}

/* ---------------------------------------------------------------- camera */

static const char *fmt_name(camera_pixfmt_t f)
{
    return f == CAMERA_RGB565 ? "rgb565" : f == CAMERA_UYVY ? "uyvy" : "rgb888";
}

static void cmd_intr(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    esp_intr_dump(stdout);
    console_ok("dumped");
}

static void cmd_cinit(int argc, char **argv)
{
    camera_pixfmt_t f = CAMERA_RGB565;
    if (argc > 1 && !strcmp(argv[1], "uyvy")) {
        f = CAMERA_UYVY;
    } else if (argc > 1 && !strcmp(argv[1], "rgb888")) {
        f = CAMERA_RGB888;
    }
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = camera_open(f);
    if (err != ESP_OK) {
        console_err("camera_open: %s", esp_err_to_name(err));
        return;
    }
    camera_status_t st;
    camera_status(&st);
    console_ok("camera sensor=%s size=%dx%d fmt=%s open_ms=%d", st.sensor, st.width, st.height, fmt_name(st.fmt),
               (int)((esp_timer_get_time() - t0) / 1000));
}

static void cmd_cstat(int argc, char **argv)
{
    camera_status_t st;
    camera_status(&st);
    console_ok("camera open=%d sensor=%s size=%dx%d fmt=%s frames=%u skipped=%u fps=%.1f", st.open, st.sensor,
               st.width, st.height, fmt_name(st.fmt), (unsigned)st.frames, (unsigned)st.skipped, st.fps);
}

static void cmd_cclose(int argc, char **argv)
{
    camera_close();
    console_ok("camera closed");
}

static void cmd_cgrab(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 1;
    n = n < 1 ? 1 : n > 100 ? 100 : n;
    if (!camera_is_open()) {
        console_err("cinit first");
        return;
    }
    uint8_t *grey = NULL;
    int64_t first = 0, last = 0;
    uint32_t seq0 = 0, seq1 = 0;
    long sum = 0;
    int mn = 255, mx = 0, gw = 0, gh = 0, w = 0, h = 0, stride = 0;
    size_t len = 0;
    for (int i = 0; i < n; i++) {
        camera_frame_t f;
        if (!camera_get(&f, 1000)) {
            free(grey);
            console_err("no frame within 1 s (frame %d)", i);
            return;
        }
        if (i == 0) {
            first = f.time_us;
            seq0 = f.seq;
        }
        last = f.time_us;
        seq1 = f.seq;
        w = f.width;
        h = f.height;
        stride = f.stride;
        len = f.len;
        if (i == n - 1) {
            gw = f.width / 4;
            gh = f.height / 4;
            grey = heap_caps_malloc((size_t)gw * gh, MALLOC_CAP_SPIRAM);
            if (grey && camera_to_grey(&f, 4, grey)) {
                for (int k = 0; k < gw * gh; k++) {
                    sum += grey[k];
                    mn = grey[k] < mn ? grey[k] : mn;
                    mx = grey[k] > mx ? grey[k] : mx;
                }
            }
        }
        camera_put(&f);
    }
    free(grey);
    double ms = n > 1 ? (last - first) / 1000.0 / (n - 1) : 0;
    console_ok("cgrab n=%d size=%dx%d stride=%d len=%u seq=%u..%u interval_ms=%.1f mean=%ld min=%d max=%d", n, w, h,
               stride, (unsigned)len, (unsigned)seq0, (unsigned)seq1, ms, gw && gh ? sum / (gw * gh) : -1, mn, mx);
}

static scan_result_t s_res[4];

static void report_scan(const char *what, int got, int64_t us)
{
    if (got < 0) {
        console_err("%s: scan failed", what);
        return;
    }
    for (int i = 0; i < got; i++) {
        console_line("code %d format=\"%s\" text=\"%s\"", i, s_res[i].format, s_res[i].text);
    }
    console_ok("%s codes=%d ms=%.1f%s%s", what, got, us / 1000.0, got ? " text=" : "", got ? s_res[0].text : "");
}

static void cmd_cscan(int argc, char **argv)
{
    int div = argc > 1 ? atoi(argv[1]) : 2;
    if (div != 1 && div != 2 && div != 4) {
        console_err("div: 1, 2 or 4");
        return;
    }
    if (!camera_is_open()) {
        console_err("cinit first");
        return;
    }
    camera_frame_t f;
    if (!camera_get(&f, 1000)) {
        console_err("no frame within 1 s");
        return;
    }
    int w = f.width / div, h = f.height / div;
    uint8_t *grey = heap_caps_malloc((size_t)w * h, MALLOC_CAP_SPIRAM);
    bool ok = grey && camera_to_grey(&f, div, grey);
    camera_put(&f);
    if (!ok) {
        free(grey);
        console_err("grey conversion failed");
        return;
    }
    scan_opts_t o = {.try_harder = true, .try_invert = true};
    int64_t t0 = esp_timer_get_time();
    int got = scan_grey(grey, w, h, 0, &o, s_res, 4);
    report_scan("cscan", got, esp_timer_get_time() - t0);
    free(grey);
}

static void cmd_scantest(int argc, char **argv)
{
    /* A 640 x 360 picture (a camera frame halved) with the QR code at 4 px per module. */
    const int w = 640, h = 360, scale = 4;
    uint8_t *px = heap_caps_malloc(w * h, MALLOC_CAP_SPIRAM);
    if (!px) {
        console_err("no memory");
        return;
    }
    memset(px, 200, w * h);
    for (int r = 0; qr_asset[r]; r++) {
        for (int c = 0; qr_asset[r][c]; c++) {
            if (qr_asset[r][c] == '1') {
                for (int y = 0; y < scale; y++) {
                    memset(px + (size_t)(100 + r * scale + y) * w + 200 + c * scale, 30, scale);
                }
            }
        }
    }
    int64_t t0 = esp_timer_get_time();
    int got = scan_grey(px, w, h, 0, NULL, s_res, 4);
    int64_t us = esp_timer_get_time() - t0;
    free(px);
    if (got == 1 && strcmp(s_res[0].text, QR_ASSET_TEXT)) {
        console_err("scantest: read \"%s\"", s_res[0].text);
        return;
    }
    report_scan("scantest", got, us);
}

/* ---------------------------------------------------------------- motion sensor */

static void cmd_iinit(int argc, char **argv)
{
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = imu_init();
    if (err != ESP_OK) {
        console_err("imu_init: %s", esp_err_to_name(err));
        return;
    }
    console_ok("imu ready=1 ms=%.0f", (esp_timer_get_time() - t0) / 1000.0);
}

static void cmd_iread(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 10;
    if (n < 1 || n > 500) {
        console_err("n: 1..500");
        return;
    }
    if (!imu_ready()) {
        console_err("iinit first");
        return;
    }
    double a[3] = {0}, g[3] = {0}, gmax = 0, temp = NAN;
    int got = 0;
    for (int i = 0; i < n; i++) {
        imu_sample_t s;
        if (imu_read(&s)) {
            a[0] += s.ax; a[1] += s.ay; a[2] += s.az;
            g[0] += s.gx; g[1] += s.gy; g[2] += s.gz;
            double m = fmax(fabs(s.gx), fmax(fabs(s.gy), fabs(s.gz)));
            gmax = fmax(gmax, m);
            if (!isnan(s.temp_c)) {
                temp = s.temp_c;
            }
            got++;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!got) {
        console_err("no readings");
        return;
    }
    for (int i = 0; i < 3; i++) {
        a[i] /= got;
        g[i] /= got;
    }
    double mag = sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    console_ok("iread n=%d acc=%.3f,%.3f,%.3f mag=%.3f gyro=%.2f,%.2f,%.2f gyro_max=%.2f temp=%.1f",
               got, a[0], a[1], a[2], mag, g[0], g[1], g[2], gmax, temp);
}

void app_main(void)
{
    static const sapp_info_t info = {.name = "AV probe", .id = "avprobe"};
    sapp_init(&info);
    console_register("ainit", "ainit [rate]: start the codecs", cmd_ainit);
    console_register("astat", "astat: audio state", cmd_astat);
    console_register("avol", "avol <pct>: output volume (0 mutes)", cmd_avol);
    console_register("aspk", "aspk on|off: speaker amplifier", cmd_aspk);
    console_register("again", "again <dB>: microphone gain", cmd_again);
    console_register("aloop", "aloop <hz> <dBFS> <ms> [l|r|lr]: play a tone while capturing", cmd_aloop);
    console_register("intr", "intr: print the interrupt allocation table", cmd_intr);
    console_register("cinit", "cinit rgb565|uyvy|rgb888: open the camera", cmd_cinit);
    console_register("cstat", "cstat: camera state", cmd_cstat);
    console_register("cclose", "cclose: close the camera", cmd_cclose);
    console_register("cgrab", "cgrab [n]: take n frames", cmd_cgrab);
    console_register("cscan", "cscan [div]: read codes in a camera frame", cmd_cscan);
    console_register("scantest", "scantest: read a QR code drawn in memory", cmd_scantest);
    console_register("iinit", "iinit: start the motion sensor", cmd_iinit);
    console_register("iread", "iread [n]: motion sensor readings", cmd_iread);
    esp_err_t err = board_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "board init failed: %s", esp_err_to_name(err));
        return;
    }
    err = board_display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
    }
    board_backlight(30);
    ESP_LOGI(TAG, "ready");
}
