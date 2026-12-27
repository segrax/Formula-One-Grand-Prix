#include <string.h>
#include "wave.h"

HWAVEOUT output;
WAVEHDR blocks[BUFFERS];
static int16_t samples[BUFFERS][SAMPLES * 2];
static unsigned current;
static bool priming;
void stop_sound(void) {
    if (!output)
        return;
    waveOutReset(output);
    for (int i = 0; i < BUFFERS; i++)
        if (blocks[i].dwFlags & WHDR_PREPARED)
            waveOutUnprepareHeader(output, &blocks[i], sizeof(WAVEHDR));
    waveOutClose(output);
    output = NULL;
    priming = false;
}
void start_sound(void) {
    if (output)
        return;
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};
    if (waveOutOpen(&output, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        output = NULL;
        return;
    }
    current = 0;
    memset(blocks, 0, sizeof blocks);
    for (int i = 0; i < BUFFERS; i++) {
        blocks[i].lpData = (LPSTR)samples[i];
        blocks[i].dwBufferLength = sizeof samples[i];
        if (waveOutPrepareHeader(output, &blocks[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            stop_sound();
            return;
        }
    }
}
bool queue_audio(const int16_t *block, unsigned frames) {
    if (!output || !frames || frames > SAMPLES || (blocks[current].dwFlags & WHDR_INQUEUE))
        return false;
    /* WM_TIMER can arrive later than a 50 or 60 Hz tick. Keep one
       extra block ready on startup and after a drained queue. */
    unsigned previous = (current + BUFFERS - 1) % BUFFERS;
    bool restart = priming;
    if (!priming && !(blocks[previous].dwFlags & WHDR_INQUEUE))
        priming = waveOutPause(output) == MMSYSERR_NOERROR;
    blocks[current].dwBufferLength = frames * 2 * sizeof(int16_t);
    memcpy(samples[current], block, blocks[current].dwBufferLength);
    if (waveOutWrite(output, &blocks[current], sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
        (restart && waveOutRestart(output) != MMSYSERR_NOERROR)) {
        stop_sound();
        return false;
    }
    if (restart)
        priming = false;
    current = (current + 1) % BUFFERS;
    return true;
}

void play_sound(Frontend *intro) {
    int16_t block[SAMPLES * 2];
    if (frontend_audio(intro, block))
        queue_audio(block, SAMPLES);
    else
        stop_sound();
}

void play_race_sound(GrandPrix *game) {
    int16_t block[SAMPLES * 2];
    unsigned frames = 44100 / game->refresh_rate;
    race_audio(&game->sound, block, frames);
    queue_audio(block, frames);
}
