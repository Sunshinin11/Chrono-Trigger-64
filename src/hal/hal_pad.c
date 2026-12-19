#include "hal.h"
#include <libdragon.h>

uint32_t hal_pad_read(int port) {
    if (port != 0) return 0;
    joypad_poll();
    joypad_inputs_t in = joypad_get_inputs(JOYPAD_PORT_1);

    uint32_t mask = 0;
    if (in.btn.d_up    || in.stick_y >  40) mask |= PSX_PAD_UP;
    if (in.btn.d_down  || in.stick_y < -40) mask |= PSX_PAD_DOWN;
    if (in.btn.d_left  || in.stick_x < -40) mask |= PSX_PAD_LEFT;
    if (in.btn.d_right || in.stick_x >  40) mask |= PSX_PAD_RIGHT;
    if (in.btn.a)                           mask |= PSX_PAD_CROSS;
    if (in.btn.b)                           mask |= PSX_PAD_CIRCLE;
    if (in.btn.c_left  || in.btn.z)         mask |= PSX_PAD_SQUARE;
    if (in.btn.c_up)                        mask |= PSX_PAD_TRIANGLE;
    if (in.btn.l)                           mask |= PSX_PAD_L1;
    if (in.btn.r)                           mask |= PSX_PAD_R1;
    if (in.btn.start)                       mask |= PSX_PAD_START;
    if (in.btn.c_down)                      mask |= PSX_PAD_SELECT;
    return mask;
}
