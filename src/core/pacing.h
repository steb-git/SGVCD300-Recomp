/* pacing.h - when to run NES frames, and keeping the sound in step (Classic, Modern and engine.dll).
 *
 * Picture: frames follow the clock. When the screen refreshes at (nearly) the NES rate, 60.0988 Hz, exactly
 * one frame runs per refresh, so every refresh shows a new picture (no repeated or skipped frames). Other
 * refresh rates use a time accumulator.
 * Sound: the queue for the sound card is kept small (PACE_AUDIO_TARGET, about 40 ms) and steady by
 * making a few more or fewer samples per frame (at most 0.5%, which cannot be heard): nes_set_audio_ratio.
 * The old pacing ran frames whenever the sound queue dropped below 93 ms: frames came in bursts (measured
 * at a 60 Hz screen: only 42% of refreshes showed one new frame, 30% none, 28% two) and the sound was about
 * 100 ms behind the picture.
 */
#ifndef PACING_H
#define PACING_H
#include <stdint.h>

#define PACE_NES_FRAME_SEC (1.0 / 60.0988)
#define PACE_AUDIO_TARGET 1764      /* samples queued after a frame: 40 ms at 44.1 kHz */
#define PACE_AUDIO_DEVICE 512       /* sound card buffer to ask SDL for: 11.6 ms */

typedef struct {
    double emu;        /* time not yet run (accumulator mode) */
    double period;     /* smoothed time between calls (the screen refresh) */
    uint64_t last;
    int locked;        /* 1: one frame per refresh */
    double trim;       /* slow part of the sound rate correction (the sound card's clock error) */
} pace_t;

static void pace_reset(pace_t *p) { p->emu = 0; p->period = 0; p->last = 0; p->locked = 0; p->trim = 0; }

/* how many NES frames to run now. now/freq: performance counter */
static int pace_frames(pace_t *p, uint64_t now, uint64_t freq) {
    if (!p->last) { p->last = now; return 1; }
    double dt = (double)(now - p->last) / (double)freq;
    p->last = now;
    if (dt > 0.25) { p->emu = 0; return 1; }   /* paused, dragged or loading: do not race to catch up */
    p->period = p->period ? p->period * 0.95 + dt * 0.05 : dt;
    double rel = p->period / PACE_NES_FRAME_SEC;
    /* a 59-61 Hz screen: lock (hysteresis so it does not flip) */
    if (!p->locked && rel > 0.985 && rel < 1.015) { p->locked = 1; p->emu = 0; }
    else if (p->locked && (rel < 0.97 || rel > 1.03)) { p->locked = 0; p->emu = 0; }
    if (p->locked) {
        /* one frame per refresh: time is counted in refreshes, so a late refresh followed by an early one
         * still makes two frames in all, and a missed refresh is caught up (at most 4) */
        p->emu += dt;
        int n = (int)(p->emu / p->period + 0.5);
        if (n > 4) n = 4;
        p->emu -= n * p->period;
        if (p->emu < -p->period) p->emu = -p->period;
        if (p->emu > p->period) p->emu = p->period;
        return n;
    }
    p->emu += dt;
    if (p->emu > 4 * PACE_NES_FRAME_SEC) p->emu = 4 * PACE_NES_FRAME_SEC;
    int n = 0;
    while (p->emu >= PACE_NES_FRAME_SEC) { p->emu -= PACE_NES_FRAME_SEC; n++; }
    return n;
}

/* sound rate (1.0 = 44.1 kHz of NES time) for the next frame, from what is queued for the sound card.
 * Locked to a screen that is not exactly 60.0988 Hz, the NES runs at the screen's rate, so each frame must
 * make a screen period's worth of sound; the rest corrects the sound card's clock (proportional + slow
 * integral, so the queue settles at the target instead of beside it). Corrections stay within 0.5% each. */
static double pace_audio_ratio(pace_t *p, unsigned queued_samples) {
    double base = p->locked && p->period > 0 ? p->period / PACE_NES_FRAME_SEC : 1.0;
    double err = ((double)PACE_AUDIO_TARGET - (double)queued_samples) / (double)PACE_AUDIO_TARGET;
    if (err > 1) err = 1; if (err < -1) err = -1;
    p->trim += 0.00002 * err;
    if (p->trim > 0.005) p->trim = 0.005; if (p->trim < -0.005) p->trim = -0.005;
    double c = 0.005 * err + p->trim;
    if (c > 0.008) c = 0.008; if (c < -0.008) c = -0.008;
    return base * (1.0 + c);
}

#endif
