# Plugins

A plugin is a skill built separately from the app: a `.dll` (Windows),
`.dylib` (macOS) or `.so` (Linux) dropped into `bin/plugins` (or
`--plugins DIR`). It speaks a small C ABI,
[`include/HeyPlugin.h`](../include/HeyPlugin.h), so it can be written in C,
C++ with any compiler or runtime, Rust or Zig, and never has to match the
app's STL or CRT.

Use a plugin when a skill shouldn't live in this repository (private,
experimental, another language). Otherwise a built-in skill is less work:
see [skills.md](skills.md#adding-a-skill).

## The ABI

The library exports one function, `hey_plugin_entry`, returning a static
`HeyPlugin` table:

| Field | Meaning |
|---|---|
| `abi_version` | `HEY_PLUGIN_ABI_VERSION` (1) it was built against. The host accepts 1 up to its own version |
| `name` | Short id for `--skills` / `--disable-skills` |
| `description` | One line for `--list-skills` |
| `priority` | Lower runs first. Built-ins use 10 to 90; 70 is a good default ([where that sits](skills.md#how-a-request-finds-its-skill)) |
| `create(host)` | Returns any non-NULL instance pointer, or NULL to decline loading |
| `destroy(instance)` | Frees it |
| `handle(instance, request, emit, ctx)` | If it handles the request: call `emit(ctx, reply)` once and return 1. Otherwise return 0 without calling `emit` |
| `poll(instance, emit, ctx)` | Optional (NULL is fine). Called a few times a second; `emit` once per announcement due, like a timer going off |

The `HeyHost` passed to `create` offers a `log(host_ctx, level, text)`
callback and `config_json`: `{"wake_word": ..., "location": ..., "units":
...}`. Both stay valid until `destroy` returns.

Rules that keep it ABI-safe:

- Strings are UTF-8 and only **borrowed** for the length of the call. Copy
  what you keep.
- Replies go back through `emit`, never as returned memory, so neither side
  frees the other's allocations.
- The ABI only grows by appending fields, and `abi_version` says which
  fields exist.

```mermaid
sequenceDiagram
    participant H as hey-computer
    participant D as dice.dll
    H->>D: LoadLibrary / dlopen (each file in bin/plugins)
    H->>D: hey_plugin_entry()
    D-->>H: const HeyPlugin* (abi_version, name, priority, callbacks)
    H->>H: abi_version supported? name enabled?
    H->>D: create(&host)
    D-->>H: instance
    loop each request no earlier skill claimed
        H->>D: handle(instance, "roll two dice", emit, ctx)
        D-->>H: emit(ctx, "You rolled a 3 and a 5, 8 in total.") and return 1
    end
    loop a few times a second
        H->>D: poll(instance, emit, ctx) (if not NULL)
    end
    H->>D: destroy(instance), then FreeLibrary / dlclose
```

A plugin that fails to load (missing export, wrong ABI version, `create`
returns NULL) is skipped with a warning; the app carries on without it.

## In C

[`plugins/dice/dice.c`](../plugins/dice/dice.c) is a complete plugin in
about 90 lines ("roll a die", "roll two dice", "flip a coin"). Copy the
directory to start your own, then add it to `plugins/CMakeLists.txt`:

```cmake
hc_add_plugin(joke joke/joke.c)
```

`hc_add_plugin` builds a `MODULE` library with hidden visibility and no
`lib` prefix, straight into `bin/plugins`, so the next run picks it up.
`hey-computer --list-skills` shows whether it loaded.

## In Rust

The same table, declared with `#[repr(C)]`. Build with `cargo build
--release` and copy `target/release/joke.dll` (or `libjoke.so`) into
`bin/plugins`.

```toml
# Cargo.toml
[package]
name = "joke"
version = "0.1.0"
edition = "2021"

[lib]
crate-type = ["cdylib"]
```

```rust
// src/lib.rs: a sketch of the ABI in Rust (1.77+ for c"..." literals)
use std::ffi::{c_char, c_int, c_void, CStr};

type EmitFn = extern "C" fn(*mut c_void, *const c_char);

#[repr(C)]
pub struct HeyHost {
    abi_version: c_int,
    host_ctx: *mut c_void,
    log: Option<extern "C" fn(*mut c_void, c_int, *const c_char)>,
    config_json: *const c_char,
}

#[repr(C)]
pub struct HeyPlugin {
    abi_version: c_int,
    name: *const c_char,
    description: *const c_char,
    priority: c_int,
    create: extern "C" fn(*const HeyHost) -> *mut c_void,
    destroy: extern "C" fn(*mut c_void),
    handle: extern "C" fn(*mut c_void, *const c_char, EmitFn, *mut c_void) -> c_int,
    poll: Option<extern "C" fn(*mut c_void, EmitFn, *mut c_void)>,
}
unsafe impl Sync for HeyPlugin {} // only static, read-only pointers inside

extern "C" fn create(_host: *const HeyHost) -> *mut c_void {
    std::ptr::NonNull::<c_void>::dangling().as_ptr() // no state: any non-null pointer
}
extern "C" fn destroy(_instance: *mut c_void) {}

extern "C" fn handle(_: *mut c_void, request: *const c_char, emit: EmitFn, ctx: *mut c_void) -> c_int {
    let request = unsafe { CStr::from_ptr(request) }.to_string_lossy().to_lowercase();
    if !request.contains("tell me a joke") {
        return 0;
    }
    emit(ctx, c"I'm reading a book on anti-gravity. It's impossible to put down.".as_ptr());
    1
}

static PLUGIN: HeyPlugin = HeyPlugin {
    abi_version: 1,
    name: c"joke".as_ptr(),
    description: c"\"tell me a joke\" (Rust plugin)".as_ptr(),
    priority: 70,
    create,
    destroy,
    handle,
    poll: None,
};

#[no_mangle]
pub extern "C" fn hey_plugin_entry() -> *const HeyPlugin {
    &PLUGIN
}
```

`Option<extern "C" fn ...>` has the same layout as a nullable C function
pointer, so `poll: None` is the NULL the header allows.
