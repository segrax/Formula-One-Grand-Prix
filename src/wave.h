/* Windows audio output for the host. */
#ifndef WAVE_H
#define WAVE_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include "launcher.h"

/* The original frontend advances audio on the vertical blank. Each call
   supplies one tick to the Windows output queue. No callback thread. */
enum { BUFFERS = 8, SAMPLES = 882 };
extern HWAVEOUT output;
extern WAVEHDR blocks[BUFFERS];
void stop_sound(void);
void start_sound(void);
bool queue_audio(const int16_t *block, unsigned frames);
void play_sound(Frontend *intro);
void play_race_sound(GrandPrix *game);

#endif
