#include "internal.h"
#include <math.h>
#include <pthread.h>

enum { TIMES = PHONE_PAST / PHONE_LATE, LOUDEST = 32635 };

#define CUTOFF 3600.

static f32 filter[PHONE_PAST];
static pthread_once_t once = PTHREAD_ONCE_INIT;

/**
 * Work out the filter that lets through what 8000 samples a second can say.
 * @return (void)
 */
static void make_filter(void) {
    f64 sum = 0;
    for (int i = 0; i < PHONE_PAST; i++) {
        const f64 x = i - (PHONE_PAST - 1) / 2., a = 2 * M_PI * CUTOFF / 48000 * x;
        const f64 v = sin(a) / a * (.5 - .5 * cos(2 * M_PI * (i + .5) / PHONE_PAST));
        filter[i]   = (f32)v;
        sum += v;
    }
    for (int i = 0; i < PHONE_PAST; i++)
        filter[i] /= (f32)sum;
}

/**
 * Code a sample.
 * @param v (f32)
 * @param a_law (bool) as in Europe; else mu-law, as in America
 * @return (u8)
 */
static u8 code(f32 v, bool a_law) {
    const int full = (int)lrintf(CLAMP(v, -1.f, 1.f) * 32767);
    int size       = MIN(abs(full), LOUDEST) + (a_law ? 0 : 132);
    int power      = 7;
    while (power > 0 && size < 128 << power)
        power--;
    if (!a_law)
        return (u8) ~((full < 0) << 7 | power << 4 | (size >> (power + 3) & 15));
    const int low = size >> (power ? power + 3 : 4) & 15;
    return (u8)(((full >= 0) << 7 | power << 4 | low) ^ 0x55);
}

/**
 * Read a sample.
 * @param b (u8)
 * @param a_law (bool)
 * @return (f32)
 */
static f32 decode(u8 b, bool a_law) {
    const u8 c      = a_law ? b ^ 0x55 : (u8)~b;
    const int power = c >> 4 & 7, low = c & 15;
    const bool less = a_law ? c < 128 : c > 127;
    const int size  = !a_law ? (((low << 3) + 132) << power) - 132
                             : (power ? ((low << 4) + 264) << (power - 1) : (low << 4) + 8);
    return (f32)(less ? -size : size) / 32768;
}

/**
 * Code a piece of sound.
 * @param past (f32*) PHONE_PAST samples between calls, zeros at first
 * @param pcm (const f32*) one channel, 48000 a second
 * @param n (int) a multiple of 6
 * @param a_law (bool)
 * @param out (u8*) n / 6 bytes
 * @return (int) bytes
 */
int phone_code(f32* past, const f32* pcm, int n, bool a_law, u8* out) {
    pthread_once(&once, make_filter);
    for (int i = 0; i < n; i += TIMES) {
        memmove(past, past + TIMES, (PHONE_PAST - TIMES) * sizeof *past);
        memcpy(past + PHONE_PAST - TIMES, pcm + i, TIMES * sizeof *past);
        f32 v = 0;
        for (int k = 0; k < PHONE_PAST; k++)
            v += past[k] * filter[k];
        *out++ = code(v, a_law);
    }
    return n / TIMES;
}

/**
 * Read a packet.
 * @param past (f32*) PHONE_LATE samples between calls, zeros at first
 * @param bytes (Str)
 * @param a_law (bool)
 * @param out (f32*) two channels, 48000 a second
 * @param max (int) frames that fit
 * @return (int) frames
 */
int phone_decode(f32* past, Str bytes, bool a_law, f32* out, int max) {
    const int n = (int)MIN(bytes.n, (size_t)(max / TIMES));
    pthread_once(&once, make_filter);
    for (int i = 0; i < n; i++) {
        memmove(past + 1, past, (PHONE_LATE - 1) * sizeof *past);
        past[0] = decode((u8)bytes.p[i], a_law);
        for (int at = 0; at < TIMES; at++) {
            f32 v = 0;
            for (int k = 0; k < PHONE_LATE; k++)
                v += past[k] * filter[k * TIMES + at];
            *out++ = v * TIMES;
            *out++ = v * TIMES;
        }
    }
    return n * TIMES;
}

/**
 * Write the next packet of a tone, which stands for all of it so far.
 * @param t (KeyTone*) under way
 * @param time (u32) of the sound at this moment
 * @param clock (int) ticks in a second
 * @param out (u8*) 4 bytes
 * @return (bool) it was the last one: to be sent three times, so that one of them arrives
 */
bool tone_step(KeyTone* t, u32 time, int clock, u8* out) {
    const int step = clock / 50;
    if (!t->begun || t->ticks + step > 65535) {
        t->begun = true;
        t->time  = time;
        t->ticks = 0;
    }
    t->ticks += step;
    t->ms -= 20;
    const bool last = t->ms <= 0;
    out[0]          = (u8)t->key;
    out[1]          = (u8)(last << 7 | 10);
    out[2]          = (u8)(t->ticks >> 8);
    out[3]          = (u8)t->ticks;
    if (last)
        *t = (KeyTone){.time = t->time};
    return last;
}
