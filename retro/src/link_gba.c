/* pixelado-core-gpsp's px_link_mode (--link-query, common/README.md): gpSP's gamepak_code_serial_mode (our patch
 * 0001, cores/gba/gpsp/patches), which is the mode its gpsp_serial=auto gives a cartridge with the game code. The
 * Makefile builds this file for SYS=gba only.
 *
 * On top of gpSP's own modes (which always win: the Wireless Adapter, the Pokemon and Advance Wars cables), a short
 * list of games goes on the real-time link cable (patch 0002, gpsp_serial=cable, chosen by hand in the core; auto
 * does not pick it). Every game here is in testing on the cable (2026-12-26), by its 3-letter code in every region:
 * Nintendo's own cable checks use the first three letters too, and another region of the same game is the same game
 * for a room. "cable2" takes 2 consoles, "cable4" up to 4. Only used when gpSP's auto mode for the code is none
 * (disabled, or the GBA Player entry gamepak_code_serial_mode reads as none). */
#include "px.h"

#include <string.h>

int gamepak_code_serial_mode(const char *code);   /* gpSP, gba_memory.c: a SERIAL_MODE_* (gpSP's serial.h) */

static const struct { const char *code; const char *game; int players; } cable_games[] = {
    { "A7K", "Kirby: Nightmare in Dream Land", 4 },
    { "AZL", "The Legend of Zelda: A Link to the Past & Four Swords", 4 },
    { "AMK", "Mario Kart: Super Circuit", 4 },
    { "AFZ", "F-Zero: Maximum Velocity", 4 },
    { "ASO", "Sonic Advance", 4 },
    { "A2N", "Sonic Advance 2", 4 },
    { "B3S", "Sonic Advance 3", 4 },
    { "BSB", "Sonic Battle", 4 },
    { "AKR", "Kuru Kuru Kururin", 4 },
    { "AYZ", "Rayman 3: Hoodlum Havoc", 4 },
    { "AE7", "Fire Emblem", 4 },
    { "BE8", "Fire Emblem: The Sacred Stones", 4 },
    { "A88", "Mario & Luigi: Superstar Saga", 4 },
    { "AHU", "Shining Soul", 4 },
    { "AU2", "Shining Soul II", 4 },
    { "AZU", "Street Fighter Alpha 3", 2 },
    { "AXR", "Super Street Fighter II Turbo: Revival", 2 },
    { "AFX", "Final Fantasy Tactics Advance", 2 },
    { "AGS", "Golden Sun", 2 },
    { "AGF", "Golden Sun: The Lost Age", 2 },
    { "BDV", "Dragon Ball: Advanced Adventure", 2 },
    { "AZJ", "Dragon Ball Z: Supersonic Warriors", 2 },
    { "AVS", "Sword of Mana", 2 },
};

static int cable_players(const char *code)
{
    unsigned i;
    for (i = 0; i < sizeof cable_games / sizeof cable_games[0]; i++)
        if (!strncmp(code, cable_games[i].code, 3))
            return cable_games[i].players;
    return 0;
}

const char *px_link_mode(const char *code)
{
    switch (gamepak_code_serial_mode(code)) {
    case 2: return "rfu";        /* SERIAL_MODE_RFU: the Wireless Adapter */
    case 3: return "mul_poke";   /* SERIAL_MODE_SERIAL_POKE: the Pokemon cable */
    case 4: return "mul_aw1";    /* SERIAL_MODE_SERIAL_AW1 */
    case 5: return "mul_aw2";    /* SERIAL_MODE_SERIAL_AW2 */
    default: break;              /* SERIAL_MODE_DISABLED, and the GBA Player (1): gpSP has no mode of its own */
    }
    switch (cable_players(code)) {
    case 2: return "cable2";     /* the real-time cable (patch 0002), 2 consoles */
    case 4: return "cable4";     /* the real-time cable (patch 0002), up to 4 consoles */
    default: return "none";
    }
}
