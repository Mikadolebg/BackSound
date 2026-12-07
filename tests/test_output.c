#include <stdint.h>

#include "check.h"
#include "fake.h"
#include "output.h"

/* daemon/output_core.c against fake_custom_music_core.c, the rules of the
   audio server's background port. */

static float g_grain[2 * OUTPUT_GRAIN];

int main(void)
{
    /* One port: a second is refused while the first is open, and it opens
       again once closed (a stop, then a play). */
    struct output* a = NULL;
    struct output* b = NULL;
    CHECK_EQ_INT(output_open(&a), 0);
    CHECK(output_open(&b) < 0);
    output_close(a);
    CHECK_EQ_INT(fake_core_port_open(), 0);
    CHECK_EQ_INT(output_open(&a), 0);

    /* Floats to 16 bits, beyond full scale clipped. */
    const float in[] = {0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 2.0f, -3.0f, 1e-6f};
    const int16_t want[] = {0, 16384, -16384, 32767, -32767, 32767, -32767, 0};
    for(size_t i = 0; i < sizeof(in) / sizeof(in[0]); i++)
        g_grain[i] = in[i];
    CHECK_EQ_INT(output_write(a, g_grain), 0);
    const int16_t* first = NULL;
    const int16_t* got = fake_core_last_grain(&first);
    for(size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++)
        CHECK_EQ_INT(got[i], want[i]);
    /* The next grain is made in the other buffer: the port reads the one
       before while it is made. */
    CHECK_EQ_INT(output_write(a, g_grain), 0);
    const int16_t* second = NULL;
    fake_core_last_grain(&second);
    CHECK(first && second && first != second);

    /* Start and stop at play, pause and stop; at start the port is back at
       full scale (the library sets it to the background volume). */
    CHECK_EQ_INT(output_set_playing(1), 0);
    CHECK_EQ_INT(fake_core_started(), 1);
    CHECK_EQ_INT(fake_core_port_volume(), 25);
    CHECK_EQ_INT(output_set_playing(0), 0);
    CHECK_EQ_INT(fake_core_started(), 0);

    /* The background bus taken by another, then back: no failure. */
    fake_core_set_banned(1);
    output_trace_state(a);
    fake_core_set_banned(0);
    output_trace_state(a);

    /* Closed while playing: stopped first. A stop once closed is no
       error (the player stops after closing at the end of the playback). */
    CHECK_EQ_INT(output_set_playing(1), 0);
    output_close(a);
    CHECK_EQ_INT(fake_core_port_open(), 0);
    CHECK_EQ_INT(fake_core_started(), 0);
    CHECK_EQ_INT(output_set_playing(0), 0);
    /* Start without a port: refused, as on the console. */
    CHECK(output_set_playing(1) < 0);
    return check_report("test_output");
}
