#ifndef F1GP_FRONTEND_H
#define F1GP_FRONTEND_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct Frontend Frontend;
enum { TITLE_WIDTH = 352, TITLE_HEIGHT = 283 };
/* Owned by the frontend until the next tick or close. */
const uint32_t *frontend_title(const Frontend *intro);
Frontend *frontend_open(const char *data_dir);
// Disk 2 also uses the scene interpreter. Release a sample with (NULL, 0).
typedef bool (*SampleCommand)(void *context, const uint8_t *file, size_t size);
Frontend *frontend_scene(const char *data_dir, const uint8_t *table, unsigned first, unsigned end,
                         unsigned rate, SampleCommand sample, void *context);
bool frontend_tick(Frontend *intro, bool click, uint32_t pixels[320 * 200]);
// One 50 Hz block of signed 16-bit, 44.1 kHz left/right interleaved PCM.
bool frontend_audio(Frontend *intro, int16_t stereo[882 * 2]);
void frontend_close(Frontend *intro);
const char *frontend_error(const Frontend *intro);
#endif
