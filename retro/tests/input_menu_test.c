/* PA-GAME-030: the menu key's short press, its hold and its combinations (retro/src/input.c), without a pad. */
#include <stdio.h>
#include <linux/input.h>
static long long t_now;
static long long test_now(void) { return t_now; }
#define px_now_ms test_now
#include "../src/input.c"
#undef px_now_ms
void px_log(const char *f, ...) { (void)f; }
static int fails;
static void ok(int c, const char *n) { printf("%s %s\n", c ? "ok  " : "FAIL", n); fails += !c; }
#ifdef PX_MUOS
#define A_KEY BTN_SOUTH
#else
#define A_KEY BTN_EAST
#endif
int main(void)
{
    static const int M[] = {BTN_MODE, BTN_Z};
    unsigned i;
    g_kind = 1;
    t_now = 10000;
    for (i = 0; i < 2; i++) {
        const int m = M[i];
        key(m, 1); t_now += 120; key(m, 0); ok(px_input_menu() == 1, "a short press opens the menu");
        key(m, 1); t_now += 700; key(m, 0); ok(px_input_menu() == 0, "held 0.7 s: nothing on release");
        key(m, 1); t_now += 50; key(A_KEY, 1); evdev_poll(); ok(px_input_pad() == 0, "menu + A: A is not the game's");
        t_now += 50; key(m, 0); evdev_poll();
        ok(px_input_menu() == 0, "menu + A: no menu on release");
        ok(px_input_pad() == 0, "A still down after the menu key: not the game's");
        key(A_KEY, 0); key(A_KEY, 1); evdev_poll(); ok(px_input_pad() == J(A), "A pressed again: the game's");
        key(A_KEY, 0); evdev_poll();
        key(m, 1); t_now += 50; key(BTN_START, 1); ok(px_input_quit() == 1, "menu + START: quit");
        key(BTN_START, 0); key(m, 0); ok(px_input_menu() == 0, "menu + START: no menu");
        key(m, 1); t_now += 40; key(i ? BTN_MODE : BTN_Z, 1); t_now += 40; key(i ? BTN_MODE : BTN_Z, 0); t_now += 40; key(m, 0);
        ok(px_input_menu() == 0, "two menu keys at once: no menu");
        g_ndev = 1; g_dev[0].fd = -1; g_dev[0].hat[1] = 0; evdev_poll();
        key(m, 1); evdev_poll(); g_dev[0].hat[1] = -1; evdev_poll(); t_now += 100; key(m, 0); evdev_poll();
        ok(px_input_menu() == 0 && px_input_pad() == 0, "menu + the d-pad (a hat): nothing, until it is let go");
        g_dev[0].hat[1] = 0; evdev_poll(); g_dev[0].hat[1] = -1; evdev_poll(); ok(px_input_pad() == J(UP), "the d-pad again: the game's");
        g_dev[0].hat[1] = 0; evdev_poll(); g_ndev = 0;
    }
    return fails != 0;
}
