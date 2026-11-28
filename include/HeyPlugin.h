/* HeyPlugin.h - the C ABI for out-of-tree skills.
 *
 * A plugin is a DLL (Windows), .dylib (macOS) or .so (Linux) in the plugin
 * directory (default: <exe dir>/plugins, or --plugins DIR) that exports
 *
 *     HEY_PLUGIN_EXPORT const HeyPlugin* hey_plugin_entry(void);
 *
 * Only plain C types cross the boundary, so a plugin can be written in C,
 * C++ (any compiler or runtime), Rust, Zig, ... Strings are UTF-8 and are
 * only borrowed for the duration of a call: copy what you keep, and reply by
 * calling the emit callback instead of returning memory.
 *
 * The ABI only grows by appending fields; abi_version says which ones exist.
 */
#ifndef HEY_PLUGIN_H
#define HEY_PLUGIN_H

#ifdef __cplusplus
extern "C" {
#endif

#define HEY_PLUGIN_ABI_VERSION 1

#if defined(_WIN32)
#define HEY_PLUGIN_EXPORT __declspec(dllexport)
#else
#define HEY_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

enum HeyLogLevel { HEY_LOG_DEBUG = 0, HEY_LOG_INFO = 1, HEY_LOG_WARN = 2, HEY_LOG_ERROR = 3 };

/* Hands one UTF-8 string back to the host. */
typedef void (*HeyEmitFn)(void* emit_ctx, const char* utf8);

/* What the host offers a plugin. Valid until destroy() returns. */
typedef struct HeyHost {
    int abi_version;
    void* host_ctx;
    void (*log)(void* host_ctx, int level, const char* utf8);
    /* {"wake_word": "...", "location": "...", "units": "auto|metric|imperial"} */
    const char* config_json;
} HeyHost;

typedef struct HeyPlugin {
    int abi_version;         /* HEY_PLUGIN_ABI_VERSION the plugin was built against */
    const char* name;        /* short id for --skills / --disable-skills, e.g. "dice" */
    const char* description; /* one line for --list-skills */
    int priority;            /* lower runs first; built-ins use 10..90, 70 is a good default */

    /* Returns an instance pointer (may be any non-NULL value), or NULL to decline loading. */
    void* (*create)(const HeyHost* host);
    void (*destroy)(void* instance);

    /* request: what the user said after the wake word, as transcribed.
     * If the plugin handles it: call emit(emit_ctx, reply) exactly once and return 1.
     * Otherwise return 0 without calling emit. */
    int (*handle)(void* instance, const char* request, HeyEmitFn emit, void* emit_ctx);

    /* Optional (may be NULL): called a few times a second; call emit once per
     * announcement that is due (for example a timer going off). */
    void (*poll)(void* instance, HeyEmitFn emit, void* emit_ctx);
} HeyPlugin;

typedef const HeyPlugin* (*HeyPluginEntryFn)(void);

#ifdef __cplusplus
}
#endif

#endif /* HEY_PLUGIN_H */
