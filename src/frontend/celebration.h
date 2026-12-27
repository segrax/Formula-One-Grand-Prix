#ifndef F1GP_CELEBRATION_H
#define F1GP_CELEBRATION_H
#include <stdbool.h>
#include <stdint.h>

typedef struct Celebration Celebration;
// $3b20c and $75e5a. Check the car selected at $29494, even if the
// camera or player has since moved on to another driver.
static inline unsigned crash_scene(uint8_t flags, uint8_t status, uint8_t damage) {
    if (!(flags & 128) || !(status & 32))
        return 0;
    if (!(damage & 128))
        return 27;
    return (damage & 224) == 224 ? 29 : 28;
}

// The disk 2 program must remain available until the last frame.
Celebration *celebration_open(const char *directory, const uint8_t *program, unsigned scene);
unsigned celebration_rate(const Celebration *a);
bool celebration_tick(Celebration *a, bool click, uint32_t pixels[320 * 200]);
// One video field of stereo samples, 882 pairs at 50 Hz or 735 at 60 Hz.
bool celebration_audio(Celebration *a, int16_t stereo[882 * 2]);
void celebration_close(Celebration *a);
#endif
