# ETCS in the browser: a window on a canvas

    etcs modules/WindowProvider/scripts/serve_web.etcs
    then open https://localhost:8443/

`index.html` is a page with a canvas and one name, the script it starts:

    <canvas id="canvas"></canvas>
    <script src="/shell/terminal.js" data-run="boot_paint.etcs"></script>

The runtime does the rest. It fetches that script, every script it runs or
detaches, and the module of every type those spawn (`loaders/WebStart.h`), then
starts. The terminal is the corner button every page has
(`ShellProvider/scripts/www/README.md`).

| File | What it is |
|---|---|
| `index.html` | the page |
| `stage.css`, `stage_fullscreen.js` | how the canvas is drawn, and the expand button; Paint and the 3D page mount them too |
| `boot_paint.etcs` | a paint session, the one the page starts |
| `boot_canvas.etcs` | an empty canvas to run scenes on |
| `boot.etcs` | a window and its input, nothing drawn |

## The canvas and the runtime are in one document

`GLFWWindow::CreateWindow` calls `emscripten_set_canvas_element_size("#canvas", ...)`
(OS/GLFWWindow.h), and that selector is looked up in the runtime's own document.
A page that puts one of the two in a frame gives the window no canvas.

## A script is served at the name it is called by

`detach paint_pointer.etcs` in the browser is a request for `paint_pointer.etcs`
beside the page. `../window_mounts.etcs` serves each script from where its module
keeps it, one `MountFile` a line, so there is one copy of each and only what is
listed can be fetched. A site gives the page a path of its own by running the same
list under a prefix (`scripts/site_apps.etcs`).

## Threads are fine here -- the constraint is WHEN, not whether

`Window.ProduceEvents` is the OS message pump as well as the event source: a
`while (IsActive())` loop around `PollEvents` (WindowProvider.h). So `boot.etcs`
detaches it, and `window_events.etcs` detaches the pointer channel again.

That works in the browser, and the reason it works is the ordering this boot path
already enforces. A Worker started while the main module is still inside
`loadDynamicLibrary` finds `wasmMemory` undefined -- which is what the deferred
static init (`ETCS_MODULE_STATIC_REACH_LOADER`) and `etcs_boot_runtime_threads`
exist for. `boot.etcs` is argv[1], so it runs after both: every module is loaded
and the pool is armed before its first line. Threads after load are ordinary.

Two things had to be true for the pump to actually pump, and both are in the
patch this page came with:

- `etcs_boot_runtime_threads` now ARMS the ThreadPool workers instead of leaving
  them deferred forever. A `->` edge enqueues its producer onto that pool, so with
  no workers the pump was accepted and dead -- stated, unrefused, and silent.
- The producers' waits are cooperative (`etcs_cooperative_pause_ms`). A
  `std::this_thread::yield()` spin waiting for `IsActive()` can never finish on the
  browser's main thread, because the callback that would set it is delivered by
  the event loop the spin refuses to return to.

Build:

    ace make loader etcs EMSCRIPTEN=1
    ace make module WindowProvider EMSCRIPTEN=1
    ace make module ShellProvider  EMSCRIPTEN=1

They land in `bin/wasm/`, which `ShellProvider/scripts/shell_mounts.etcs` serves at
`/wasm/`. Nothing is copied.

No pool-size flag on that first line. `-sPTHREAD_POOL_SIZE=0` is already in the
generated loader Makefile, and `-DPTHREAD_POOL_SIZE=0` would not set it anyway:
`-D` is a PREPROCESSOR define and this is a linker `-s` option, so it defines a
macro nobody reads and leaves the real setting exactly as it already was.

THE WORKERS AND THE MEMORY FLAG. `growMemViews` is emitted only for
`ALLOW_MEMORY_GROWTH` together with threads, and it opens with
`wasmMemory.buffer` -- so in a pthread worker that has not yet been handed its
`wasmMemory`, that first line is `undefined.buffer`. That is the
`can't access property "buffer", wasmMemory is undefined` storm, one per worker.
The loader therefore links with a FIXED `-sINITIAL_MEMORY` by default: with growth
off the function is never generated and the line cannot throw. Both knobs are
Makefile variables, so comparing the two is one command and no regeneration --
`ETCS_WEB_MEMORY` and `ETCS_WEB_POOL`; the ACE patch spells out the trade. Fixed
means the heap is a budget: the default is 512 MB (it was 256, of which the
runtime's arenas took ~240 after a paint page booted, so a 1216x960 two-layer
canvas was the allocation that hit `Aborted(OOM)`), and anything that allocates by
the picture asks first rather than letting `malloc` abort the tab
(`paint_heap_can_take` in PaintProvider).

A PREWARMED POOL IS WORSE, which is why `ETCS_WEB_POOL` defaults to 0.
`-sPTHREAD_POOL_SIZE=4` creates its workers before the first side module opens, so
emscripten then has to replicate every `dlopen` into all of them through
`__emscripten_dlsync_threads` -- Asyncify, nesting inside a `dlopen` that is
itself unwinding. With an empty pool there is nothing to sync to while modules
load. It is the same rule the deferred arming already encodes, from the other end.

-sASYNCIFY HAS TO BE ON THE MODULES TOO, not only the loader. Asyncify can only
unwind and rewind through frames it INSTRUMENTED, and every cooperative pause in
ETCS is in a module -- `etcs_cooperative_pause_ms`'s call sites are all
WindowProvider, none are in the loader. With the flag on the loader alone, no
sleep in the program is instrumented end to end.

The web output is `etcs.js`, never a bare `etcs`: that is the native binary's name.

## The JavaScript names a module needs

`WindowProvider.wasm` imports 30 `glfw*` functions. It is built with
`-sUSE_GLFW=3`, which gives it the headers, but `-sSIDE_MODULE` emits no
JavaScript, so `library_glfw.js` arrives only if the MAIN link asks for it.

The loader's Web link carries every JS-library `-s` flag that a module's Web
profile declares (`ETCS_WEB_JSLIBS`, generated by ace from the module manifests),
and it exports what the modules in `bin/wasm` import. So the modules are built
first. A name that nothing defines fails that link, and `ace wasm link` compares
the names of files that are already built.

A module that the loader was not linked with, and that needs a name this page
does not have, is refused by name before it is opened (`web_names_missing`,
core/DynamicLoader.h).

## ASYNCIFY is not available to this program, and the REPL lives on a Worker

Asyncify replaces a module's exports with JS closures, and dylink stores those as
the library's exports (`postInstantiation` does
`moduleExports = Asyncify.instrumentWasmExports(moduleExports)` before
`dso.exports = exports`). When a pool thread calls a module function through a
table slot the main thread created, emscripten's own catch-up runs

    addFunction(sym, sym.sig)

on a closure with no `.sig` that `setWasmTableEntry` refuses, falls through to
`convertJsFunctionToWasm(sym, undefined)` and dies on `sig.slice`. The thread's
table is left short, so the next indirect call reports
`table index is out of bounds`. Calling module functions from pool threads is what
`detach` and every `->` edge do, so this is the normal case. ETCS itself never
calls `dlsym` off the main thread -- this is emscripten's table catch-up, not ours.

So the loader and the modules both link without `-sASYNCIFY`, and the two things
that used it are arranged differently:

- `etcs_cooperative_pause_ms` returns false on the browser's main thread instead
  of unwinding, and callers return rather than spin. There is no way to wait
  there: `sleep_for` blocks the thread that delivers the event and `yield` never
  returns to the loop that would deliver it.
- the REPL's line wait runs on a Worker. `drive_main_loop_then_exit` builds the
  session -- Root, Shell, console and loop -- on a detached thread and returns, so
  the main thread stays on the event loop. The canvas needs that too: GLFW delivers
  through the main thread, and the page cannot paint while a REPL sits on it.

Two consequences to know. `ctx`/`root` are `static` in the emscripten build of
`main()` (`loaders/etcs.cc`), because main returns while the REPL thread is still
using them. And what is printed is handed to the page's thread to draw
(`PrintBuf`, loaders/etcs.cc): a Worker has no document.

The navigator also refuses a module it does not already have. The module set is
fixed at boot, so an unknown name cannot be found, and letting it reach
`ResolveEvent` meant `dlopen` failing inside the navigator plus a `RangeError` from
emscripten's failure path.

Verified in headless Chromium against a real build: cross-origin isolated, canvas
1024x768, window created, `key edge open` and `pointer edge open` both reached,
`Root>` live, a line typed in the terminal round-tripping to the navigator
and back, and zero page errors.

## The canvas: what draws, and the five things that stopped it

`boot_paint.etcs` is the worked example -- PaintProvider drawing through
RenderProvider onto `<canvas id="canvas">`, with the pointer painting into it.
It is also byte-for-byte the shape `PaintProvider/scripts/paint_surface.etcs`
has on the desktop, because nothing in it is browser-specific: what differs is
which concrete `Surface` the contract selected
(`RenderProvider/Contract_RenderProvider.h`), and that is invisible from the
script.

Getting there took five fixes, and each one is a case of the same thing: a
single-threaded-or-single-image assumption that the desktop happens to satisfy
and the browser does not.

**1. GLFW's state lives in ONE thread's JS scope.** emscripten implements GLFW
in JavaScript, and its window list, hint table and callback table are properties
of a `GLFW` object in the calling thread's scope. A pthread worker gets its own
copy of the glue, so that object exists and is EMPTY. `glfwInit` on the main
thread does not initialise a worker's, and the worker's calls then read and write
state no canvas is behind:

    glfwWindowHint   -> TypeError: Cannot set properties of null (setting '139265')
    glfwSetKeyCallback, glfwGetFramebufferSize, ...  -> silently onto nothing

139265 is `GLFW_CLIENT_API`. So every GLFW entry point this module reaches is
routed to the main runtime thread through `ETCS_GLFW_MAIN` (`OS/GLFWWindow.h`),
which is a no-op wrapper on the desktop and a synchronous hop in the browser.
The window's whole callback registration is ONE hop rather than eleven.

**2. Two threads driving one ordering loop.** There is no ordering thread in the
browser (`EventStream::start`), so a waiter runs the loop inline -- and more than
one waiter is the normal case, because every `resolve_module`/`changeModule`/
`spawn_entity` waits. The REPL coming up while a boot script runs put two threads
in `emscripten_poll` within milliseconds. Two drivers is not a slow path, it is
corruption: both read the same `in_seq_`, both `markConsumed` the same ring slot,
both launch it -- which is how a sequence walks past the ring and lands as
`memory access out of bounds` inside `enqueue`, several frames from anything that
looks responsible. The quieter half is worse: one driver consumes the event the
other is waiting for the completion of. The loop is now CLAIMED, per thread and
counted: another thread stands down and yields, the owner may re-enter (work the
loop launches blocks on further events, and only the thread already inside can
serve those), and admission publishes `in_seq_` before running anything so a
nested pass and its caller cannot both advance over one event.

**3. A module cannot drive the loader's loop through its own `stream`.** This is
the one that stopped `main.spawn(RenderProvider::Surface view)` dead. The member
offsets agree -- `LoaderStream` and `ModuleProxy` share the same `EventStream`
base -- but the DISPATCH does not: `launch_slot` calls
`static_cast<Derived*>(this)->on_event`, and `Derived` is whatever the CALLER
compiled. So a module driving the loader's events reaches
`ModuleProxy::on_event`, which forwards everything that is not a `TagModify`
straight back onto the same stream. The result is a loop consuming and
re-enqueueing at full speed with nothing completing: `in_seq_` climbing by
hundreds of thousands, every slot Empty, and the waiter blocked forever. The poll
now goes through `EventNode::drive_ordering`, a trampoline the OWNING image
installs -- the only image whose `Derived` is the real one. It sits above the
`#ifdef ETCS_LOADER` fork for the same layout reason `set_log_to_file` does.

The browser also had no stall diagnostics at all, which is why a blocked
admission read as "the script simply stopped". `EventStream::reportReorderState`
is now shared with the ordering loop's own reporting and a web waiter asks for it
after a second of waiting -- `pending`/`running`/`blocked` are three different
faults and printing them together is how you tell them apart.

**4. `dlsym` off the main thread blocks on every other thread.** A receiver-scoped
spawn was the program's only `dlsym` after load, and in the browser that is not a
lookup, it is a rendezvous: when the symbol is not yet in the calling thread's
table, emscripten's `__dlsym` calls `_emscripten_dlsync_threads()` and blocks
until every other live pthread has replayed the new entry. A thread replays it
only on the way out of a futex wait (`_emscripten_yield` ->
`_emscripten_process_dlopen_queue`), and `sched_yield` is a no-op in wasm -- so
one thread spinning on `yield()` anywhere in the process hangs the spawn forever.
Two changes: `<Tag>_MakeChild` is resolved with the rest of the catalog at load
time (`ModuleBundle::makeChildFunc`), so the spawn does no lookup at all; and
`etcs_emscripten_spin` stands down with a short SLEEP rather than a yield, which
is the whole difference between a thread that participates in the runtime's own
proxied work and one that merely burns.

**5. The pump's per-pass hop was the flake.** With all of the above fixed the
canvas painted, and then crashed on roughly one load in three -- always with
input, never idle -- inside emscripten's own proxying queue:

    RuntimeError: null function or function signature mismatch
        at call_with_ctx / em_task_queue_execute / receive_notification

`ShouldClose()` was asking the main thread `glfwWindowShouldClose` EVERY pass of
the pump, and the frame edge was asking `glfwGetFramebufferSize` every frame. In
the browser both are questions only this object knows the answer to: a canvas in
a page has no cross, so the only writer of `shouldClose` is
`CloseWindowConcrete`, and the only thing that can change a canvas's framebuffer
size is `framebuffer_size_callback`, which already records it in `m_size`. Both
now answer locally, and `glfwPollEvents` -- which is literally `() => 0` in
emscripten, because its backend runs callbacks from DOM listeners as the events
arrive and has no queue to drain -- is no longer proxied either. Answering the
two locally is both cheaper and MORE correct; the flake has not recurred.

The input rings needed one more thing. `InputSource`'s coalescing pair is
single-producer by construction -- "record from inside the callback, flush once
the queue is drained", both on the thread that pumps the OS queue. In the browser
those are two DIFFERENT threads, so the flush moved into `noteCursor`, on the
thread the callback arrived on. What that costs is the coalescing; what it buys
is not having two writers on a single-producer ring.

Verified in headless Chromium against a real build: cross-origin isolated, canvas
1024x768, all three edges open (`key edge open`, `pointer edge open`,
`Surface::ProduceFrames clock started at 16ms`), the paper layer composited to
white, and a scripted press-drag-release leaving 12000 pixels of brush colour
(`26,26,31` = the 0.10/0.10/0.12 the script asks for) in the same place on five
consecutive runs, with zero page errors.

## Specialising an empty canvas from the navigator

`boot_canvas.etcs` (`data-run="boot_canvas.etcs"` in `index.html`) is the other
start: device, window, surface, a 2D anchor and a frame pump, and then it stops.
Everything after that is a script run from the prompt -- and the navigator needs no
verb for it, because a target ending in `.etcs` IS the run (see the script-execution
branch of `repl_shell_loop_with`):

    RenderProvider/scripts/scene_bars.etcs   anchor=scene
    RenderProvider/scripts/polygon_draw.etcs scene=scene view=view

Those are RenderProvider's own scene scripts, mounted from where RenderProvider
keeps them (`../window_mounts.etcs`) and fetched when they are run. One file per
scene, read by both substrates.

Preflight works here too, and is the fastest way to find out what a scene needs:

    RenderProvider/scripts/scene3d.etcs anchor=scene
    -> will not run -- 1 unmet requirement(s):
       'anchor' (line 25) does not carry [Drawable3D] -- RID:... carries
       [CompositeDrawable2D, Clippable, Drawable2D, Surface, Drawable, ...]

## What is not solved here

**3D does not draw on this surface, and it is not meant to yet.** `CanvasSurface`
is `PixelsBase`: it owns host bytes and presents them with `putImageData`.
`Scene3D`/`Camera3D` draw through the device path (`RenderableBase`), which on
the desktop is Vulkan and in the browser would be a WebGPU or WebGL context --
and a canvas has exactly ONE context for its lifetime, so that is a different
surface type on a different canvas rather than an addition to this one. The 2D
half is what is finished; `PixelsBase` and `RenderableBase` are mutually
exclusive under `Raster_` for exactly this reason.

**A navigator script that SPAWNS can trap while the frame pump is live.** A
spawn-free script (`polygon_draw.etcs`) runs repeatedly and cleanly against a
presenting canvas. One that spawns (`scene_bars.etcs`) builds all its entities,
logs every work func, and then traps as `table index is out of bounds` inside
emscripten's nested queue execution -- `em_task_queue_execute` ->
`call_with_ctx` -> `receive_notification` -> `em_task_queue_execute` ->
`call_with_ctx`, with a task struct being read as an `em_proxying_ctx`. With the
frame pump off there is no trap and the second command silently never starts, so
there are two symptoms of one cause. The shape is the same as fix 3 above: a
side-module function pointer (`addTagTrampoline<T>`, carried on the AddTag event)
invoked by whichever thread happens to hold the poll claim, rather than by the
thread whose table is known to have it. The next step is to make the driver
identity part of the event rather than a race -- either the enqueuer serves its
own AddTag events, or the trampoline moves into the loader the way
`drive_ordering` did.

**The remaining synchronous main-thread hops are per-frame, not per-pass.**
`PresentConcrete` still blocks its thread on a `MAIN_THREAD_EM_ASM`, holding the
raster mutex across the hop. `MAIN_THREAD_ASYNC_EM_ASM` would decouple the frame
rate from main-thread latency at the cost of a possible tear, which wants a
second raster to be correct rather than merely fast.

**The build cannot do both platforms at once.** `.ace_obj/`, vendored `build/`
directories, `$(DEPFILE)` and `module_hashes.h` are not platform-tagged, so a
native and a web build of the same tree overwrite each other's intermediates. One
consequence is already fixed: a NATIVE `etcs` left in `loaders/` made make
consider the web target up to date (the recipe writes `$@$(WEB_SUFFIX)`, so the
target name and the file differ), and the web link was silently skipped while the
page kept loading the previous `etcs.wasm`. The web path now declares those
targets `.PHONY`.
