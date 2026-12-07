#ifndef BACKSOUND_PAD_H
#define BACKSOUND_PAD_H

#include "ui.h"

/* The controller of the user who launched the app. 0, or a negative error
   code. */
int pad_init(void);

/* Reads the controller once and stores the key presses since the last
   call into keys (at most max); returns their count. The left stick
   doubles the directional buttons, which repeat while held. The right
   stick pushed sideways gives KEY_MIC_DOWN or KEY_MIC_UP, repeated while
   held, and pushed up or down KEY_ZOOM_IN or KEY_ZOOM_OUT once per push:
   the way it leans most decides. */
int pad_poll(enum ui_key* keys, int max);

/* After pad_poll: how long the key it repeated had been held, in ms; 0
   when it repeated none (a press). */
long long pad_held_ms(void);

#endif
