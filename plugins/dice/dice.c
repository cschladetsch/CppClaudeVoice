/* A sample skill plugin in plain C: "roll a die", "roll two dice",
 * "flip a coin". Build it with the project (it lands in bin/plugins) and
 * check it with `hey-computer --list-skills`.
 *
 * Copy this directory to start your own plugin; HeyPlugin.h is the whole API. */
#include "HeyPlugin.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct Dice {
    const HeyHost* host;
    unsigned state;
} Dice;

static unsigned next_random(Dice* d) {
    d->state = d->state * 1103515245u + 12345u;
    return (d->state >> 16) & 0x7fff;
}

static void* create(const HeyHost* host) {
    Dice* d = (Dice*)calloc(1, sizeof(Dice));
    if (d == NULL) return NULL;
    d->host = host;
    d->state = (unsigned)time(NULL);
    if (host->log != NULL) host->log(host->host_ctx, HEY_LOG_DEBUG, "dice plugin ready");
    return d;
}

static void destroy(void* instance) { free(instance); }

/* Lower-cased copy, letters/digits/spaces only. */
static void normalize(const char* in, char* out, size_t cap) {
    size_t n = 0;
    for (; *in != '\0' && n + 1 < cap; ++in) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == ' ') out[n++] = (char)tolower(c);
    }
    out[n] = '\0';
}

static int handle(void* instance, const char* request, HeyEmitFn emit, void* emit_ctx) {
    Dice* d = (Dice*)instance;
    char text[256];
    char reply[128];
    normalize(request, text, sizeof text);

    if (strstr(text, "flip a coin") != NULL || strstr(text, "toss a coin") != NULL) {
        emit(emit_ctx, next_random(d) % 2 ? "It's heads." : "It's tails.");
        return 1;
    }
    if (strstr(text, "roll") != NULL && (strstr(text, "die") != NULL || strstr(text, "dice") != NULL)) {
        int count = strstr(text, "two") != NULL || strstr(text, "2 dice") != NULL ? 2 : 1;
        int a = (int)(next_random(d) % 6) + 1;
        if (count == 1) {
            snprintf(reply, sizeof reply, "You rolled a %d.", a);
        } else {
            int b = (int)(next_random(d) % 6) + 1;
            snprintf(reply, sizeof reply, "You rolled a %d and a %d, %d in total.", a, b, a + b);
        }
        emit(emit_ctx, reply);
        return 1;
    }
    return 0;
}

static const HeyPlugin kPlugin = {
    HEY_PLUGIN_ABI_VERSION,
    "dice",
    "sample C plugin: \"roll a die\", \"roll two dice\", \"flip a coin\"",
    70,
    create,
    destroy,
    handle,
    NULL, /* no poll */
};

HEY_PLUGIN_EXPORT const HeyPlugin* hey_plugin_entry(void) { return &kPlugin; }
