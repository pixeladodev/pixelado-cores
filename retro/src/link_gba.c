/* pixelado-core-gpsp's px_link_mode (--link-query, common/README.md): gpSP's gamepak_code_serial_mode (our patch
 * 0001, cores/gba/gpsp/patches), which is the mode its gpsp_serial=auto gives a cartridge with the game code. The
 * Makefile builds this file for SYS=gba only. */
#include "px.h"

int gamepak_code_serial_mode(const char *code);   /* gpSP, gba_memory.c: a SERIAL_MODE_* (gpSP's serial.h) */

const char *px_link_mode(const char *code)
{
    switch (gamepak_code_serial_mode(code)) {
    case 2: return "rfu";        /* SERIAL_MODE_RFU: the Wireless Adapter */
    case 3: return "mul_poke";   /* SERIAL_MODE_SERIAL_POKE: the Pokemon cable */
    case 4: return "mul_aw1";    /* SERIAL_MODE_SERIAL_AW1 */
    case 5: return "mul_aw2";    /* SERIAL_MODE_SERIAL_AW2 */
    default: return "none";      /* SERIAL_MODE_DISABLED, and the GBA Player (1) */
    }
}
