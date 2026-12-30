/* Runtime cable options (patch 0009): parse PIXELADO_CABLE_TUNE="key=value,key=value" once at start and apply
 * each pair through the core's option entry point (pixelado_core_cable_tune / serialcable_tune). The parser
 * never sees the values beyond handing them to the core: it only reports keys -- applied ones by count,
 * rejected ones (unknown key, out-of-range value clamped by the core, or a malformed entry) through the
 * reject callback, by key name only. A missing or malformed variable applies nothing and cannot crash. */
#ifndef PX_CABLE_TUNE_H
#define PX_CABLE_TUNE_H

/* The core's option entry point: 1 = key known and value in range, 0 = unknown key or value clamped. */
typedef int (*px_cable_tune_fn)(const char *key, int value);
/* Called once per rejected entry, with its key (never its value). */
typedef void (*px_cable_tune_reject_fn)(void *ctx, const char *key);

/* Parse s ("key=value,...", spaces around items allowed) and apply each pair. Returns the number of keys
 * the core accepted (tune returned 1). NULL or empty s applies nothing and returns 0. */
int px_cable_tune_apply(const char *s, px_cable_tune_fn tune,
                        px_cable_tune_reject_fn on_reject, void *ctx);

#endif
