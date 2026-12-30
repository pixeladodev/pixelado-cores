/* Runtime cable options (patch 0009): the PIXELADO_CABLE_TUNE parser. See cable_tune.h. */
#include "cable_tune.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define PX_TUNE_KEY_MAX 63

static const char *skip_spaces(const char *p, const char *end)
{
    while (p < end && isspace((unsigned char)*p)) p++;
    return p;
}

int px_cable_tune_apply(const char *s, px_cable_tune_fn tune,
                        px_cable_tune_reject_fn on_reject, void *ctx)
{
    int applied = 0;
    const char *p;
    if (!s || !tune)
        return 0;
    p = s;
    while (p && *p) {
        const char *item = skip_spaces(p, p + strlen(p));
        const char *end = strchr(item, ',');
        const char *eq, *vstart, *vend;
        char key[PX_TUNE_KEY_MAX + 1];
        size_t klen, i;
        long v;
        char *numend;
        if (!end || !*end)
            end = item + strlen(item);
        /* one item: [item, end) */
        if (item < end) {
            eq = item;
            while (eq < end && *eq != '=') eq++;
            /* key span: [item-after-spaces, last non-space before '=') */
            {
                const char *ks = item, *ke = eq;
                while (ke > ks && isspace((unsigned char)ke[-1])) ke--;
                klen = (size_t)(ke - ks);
                if (eq >= end || klen == 0 || klen > PX_TUNE_KEY_MAX) {
                    /* malformed or overlong key: reject by its (truncated) text, apply nothing */
                    size_t n = klen > PX_TUNE_KEY_MAX ? PX_TUNE_KEY_MAX : klen;
                    memcpy(key, ks, n);
                    key[n] = 0;
                    if (on_reject) on_reject(ctx, key);
                    goto next;
                }
                memcpy(key, ks, klen);
                key[klen] = 0;
                for (i = 0; i < klen; i++)
                    if (!isalnum((unsigned char)key[i]) && key[i] != '_')
                        break;
                if (i < klen) {
                    if (on_reject) on_reject(ctx, key);
                    goto next;
                }
            }
            vstart = skip_spaces(eq + 1, end);
            vend = end;
            while (vend > vstart && isspace((unsigned char)vend[-1])) vend--;
            if (vstart >= vend) {
                if (on_reject) on_reject(ctx, key);
                goto next;
            }
            errno = 0;
            v = strtol(vstart, &numend, 10);
            if (numend != vend) {
                if (on_reject) on_reject(ctx, key);
                goto next;
            }
            if (errno == ERANGE)
                v = v < 0 ? INT_MIN : INT_MAX;
            if (v < INT_MIN) v = INT_MIN;
            if (v > INT_MAX) v = INT_MAX;
            if (tune(key, (int)v))
                applied++;
            else if (on_reject)
                on_reject(ctx, key);
        }
next:
        p = (*end == ',') ? end + 1 : NULL;
    }
    return applied;
}
