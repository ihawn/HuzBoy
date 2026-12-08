#include "audio.h"
#include <string.h>
#include <stdio.h>
#include "config.h"
#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/clocks.h"

#define RING        2048u                 // samples (85 ms at 24 kHz)
#define RING_MASK   (RING - 1)
#define LATENCY     1000u                 // target samples queued ahead of the DMA (~42 ms)
#define GUARD       256u                  // silence written past the end of each frame
#define PWM_TOP     255u
#define PWM_MID     128

// Bridge drive: GP20 = slice A at level s, GP21 = slice B at level 256-s, both edge-aligned.
// Equal levels at mid-scale = no voltage across the piezo; full swing = +-3.3 V (2x single-ended).
// Each ring word is written to CC as one 32-bit store: A level low half, B level high half.
static uint32_t ring[RING] __attribute__((aligned(RING * sizeof(uint32_t))));
static int dma_ch = -1;
static int dma_timer = -1;
static uint slice, chan;
static int running;
static uint32_t wpos;
static int8_t volume = 2;
static uint32_t silent_frames;
static int bias;          // current DC level, ramps between 0 and PWM_MID
static int stat_peak, stat_n, stat_min = 255, stat_max;   // debug: input peak, samples/frame, output range

static uint32_t gcd32(uint32_t a, uint32_t b) {
    while (b) { uint32_t t = a % b; a = b; b = t; }
    return a;
}

static void pin_low(void) {
    gpio_init(PIN_AUDIO);
    gpio_set_dir(PIN_AUDIO, GPIO_OUT);
    gpio_put(PIN_AUDIO, 0);
    gpio_init(PIN_AUDIO_B);
    gpio_set_dir(PIN_AUDIO_B, GPIO_OUT);
    gpio_put(PIN_AUDIO_B, 0);
}

static inline uint32_t cc_word(int s) { return (uint32_t)s | ((uint32_t)(PWM_TOP + 1 - s) << 16); }

static uint32_t read_pos(void) {
    uintptr_t ra = (uintptr_t)dma_hw->ch[dma_ch].read_addr;
    return (uint32_t)((ra - (uintptr_t)ring) / sizeof(uint32_t)) & RING_MASK;
}

void audio_init(void) {
    pin_low();
    slice = pwm_gpio_to_slice_num(PIN_AUDIO);
    chan = pwm_gpio_to_channel(PIN_AUDIO);
    uint32_t sys = clock_get_hz(clk_sys);
    pwm_config pc = pwm_get_default_config();
    uint32_t div = (sys + (PWM_TOP + 1) * AUDIO_CARRIER_HZ / 2) / ((PWM_TOP + 1) * AUDIO_CARRIER_HZ);
    if (div < 1) div = 1;
    pwm_config_set_clkdiv_int(&pc, div);
    pwm_config_set_wrap(&pc, PWM_TOP);
    pwm_init(slice, &pc, true);
    pwm_set_both_levels(slice, 0, 0);

    // DMA timer: sys * X / Y = AUDIO_RATE_HZ
    dma_timer = dma_claim_unused_timer(true);
    uint32_t g = gcd32(AUDIO_RATE_HZ, sys);
    uint32_t x = AUDIO_RATE_HZ / g, y = sys / g;
    while (y > 0xFFFF || x > 0xFFFF) { x = (x + 1) / 2; y = (y + 1) / 2; }
    dma_timer_set_fraction((uint)dma_timer, (uint16_t)x, (uint16_t)y);

    dma_ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config((uint)dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_ring(&c, false, 13);   // wrap reads every 8192 bytes = RING samples
    channel_config_set_dreq(&c, dma_get_timer_dreq((uint)dma_timer));
    dma_channel_configure((uint)dma_ch, &c, &pwm_hw->slice[slice].cc, ring,
                          dma_encode_endless_transfer_count(), false);
    running = 0;
}

static void start(void) {
    bias = PWM_MID;    // bridge: mid-scale on both sides is silent, so no DC ramp is needed
    for (uint32_t i = 0; i < RING; i++) ring[i] = cc_word(PWM_MID);
    pwm_set_both_levels(slice, PWM_MID, PWM_MID);
    gpio_set_function(PIN_AUDIO, GPIO_FUNC_PWM);
    gpio_set_function(PIN_AUDIO_B, GPIO_FUNC_PWM);
    dma_channel_set_read_addr((uint)dma_ch, ring, false);
    dma_channel_set_transfer_count((uint)dma_ch, dma_encode_endless_transfer_count(), true);
    wpos = (read_pos() + LATENCY) & RING_MASK;
    silent_frames = 0;
    running = 1;
}

void audio_silence(void) {
    if (dma_ch >= 0 && running) {
        dma_channel_abort((uint)dma_ch);
    }
    if (dma_ch >= 0) pwm_set_both_levels(slice, 0, 0);
    pin_low();
    running = 0;
}

int audio_is_running(void) { return running; }

void audio_set_volume(int8_t vol) {
    volume = vol;
    if (vol < 0) audio_silence();
}

void audio_frame(const int16_t *stereo, int n) {
    if (volume < 0 || dma_ch < 0) return;
    static int16_t mono[1024];
    if (n > 1024) n = 1024;
    int peak = 0;
    for (int i = 0; i < n; i++) {
        int m = (stereo[2 * i] + stereo[2 * i + 1]) / 2;
        mono[i] = (int16_t)m;
        int a = m < 0 ? -m : m;
        if (a > peak) peak = a;
    }
    bool silent = peak < 64;
    if (peak > stat_peak) stat_peak = peak;
    stat_n = n;
    if (!running) {
        if (silent) return;
        start();
    }
    silent_frames = silent ? silent_frames + 1 : 0;
    // After ~1 s of silence park both pins LOW (equal, so no click).
    int target = PWM_MID;
    if (silent && silent_frames > 60) {
        audio_silence();
        return;
    }
    uint32_t r = read_pos();
    uint32_t fill = (wpos - r) & RING_MASK;
    if (fill < 128 || fill > RING - GUARD - (uint32_t)n) wpos = (r + LATENCY) & RING_MASK;  // resync

    int shift = 10 - volume;   // each step 6 dB; level 4 soft-clips the loudest peaks
    for (int i = 0; i < n; i++) {
        if (bias < target) bias++;
        else if (bias > target) bias--;
        int s = bias + (mono[i] >> shift);
        if (s < 0) s = 0;
        if (s > (int)PWM_TOP) s = PWM_TOP;
        if (s < stat_min) stat_min = s;
        if (s > stat_max) stat_max = s;
        ring[(wpos + (uint32_t)i) & RING_MASK] = cc_word(s);
    }
    wpos = (wpos + (uint32_t)n) & RING_MASK;
    // If the next frame is late, the DMA plays this flat level instead of stale samples.
    for (uint32_t i = 0; i < GUARD; i++) ring[(wpos + i) & RING_MASK] = cc_word(bias);
}

void audio_stats(char *buf, int len) {
    snprintf(buf, (size_t)len, "audio %s vol %d, %d samples/frame, peak in %d, pwm %d..%d",
             running ? "on" : "off", volume, stat_n, stat_peak, stat_max >= stat_min ? stat_min : 0, stat_max);
    stat_peak = 0; stat_min = 255; stat_max = 0;
}

// Hardware check: square wave straight on the pin, bypassing PWM/DMA.
void audio_tone(int hz, int ms) {
    audio_silence();
    uint32_t half = 500000u / (uint32_t)hz;
    uint64_t end = time_us_64() + (uint64_t)ms * 1000;
    while (time_us_64() < end) {
        gpio_put(PIN_AUDIO, 1); gpio_put(PIN_AUDIO_B, 0); busy_wait_us_32(half);
        gpio_put(PIN_AUDIO, 0); gpio_put(PIN_AUDIO_B, 1); busy_wait_us_32(half);
    }
    pin_low();
}
