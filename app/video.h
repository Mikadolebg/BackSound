#ifndef BACKSOUND_VIDEO_H
#define BACKSOUND_VIDEO_H

#include <stdint.h>

#define VIDEO_WIDTH  1920
#define VIDEO_HEIGHT 1080

/* Two framebuffers shown in turn. 0, or a negative error code. */
int video_init(void);

/* The framebuffer to fill for the next frame (not on screen). */
uint32_t* video_buffer(void);

/* Shows that framebuffer at the next vertical blank and waits for it,
   without spinning: the wait is on the flip event, 100 ms at most. */
void video_flip(void);

#endif
