#ifndef DATABASEPROVIDER_PERSISTDIR_H__
#define DATABASEPROVIDER_PERSISTDIR_H__
#include "../../../ontology.h"
#include <string>

#if defined(__EMSCRIPTEN__)
#include <atomic>
#include <cmath>
#include <mutex>
#include <emscripten.h>
#include <emscripten/threading.h>
#endif

/*
 * /persist, the directory that outlives the tab.
 *
 * A file at any other path in the browser is in memory and gone on reload. This
 * one directory is a view of an IndexedDB store, and a database at a path in it
 * is a file like any other: Connect(/persist/run.db). On the desktop nothing
 * here does anything, because the disk already keeps files.
 *
 * READ BEFORE THE FIRST OPEN. The store answers later, on the page's thread,
 * and a database opened before its file is there would be a fresh one written
 * over it. So the thread that opens one waits for the answer. The page's own
 * thread can't wait and is refused.
 *
 * WRITTEN BACK WHEN THE FILE IS SETTLED (SqliteLocalDatabase, RunStore.h), one
 * write at a time: what settles while one is under way goes with the next, and
 * that one starts when this one ends.
 */
namespace persist_dir {

inline bool holds(const std::string& path) { return path.rfind("/persist/", 0) == 0; }

inline bool ready(const std::string& path)
{
#if defined(__EMSCRIPTEN__)
    if (!holds(path)) return true;
    static std::mutex one;
    static std::atomic<uint32_t> state{0};      // 0 not asked, 1 here, 2 this browser has none
    if (emscripten_is_main_runtime_thread() && state.load() == 0)
    {
        ETCS_LOG("persist", path << " can't be opened from the page's own thread first.");
        return false;
    }
    std::lock_guard<std::mutex> lock(one);
    if (state.load() == 0)
    {
        MAIN_THREAD_ASYNC_EM_ASM({
            const answer = function (n) { Atomics.store(HEAP32, $0 >> 2, n); Atomics.notify(HEAP32, $0 >> 2); };
            try {
                FS.mkdirTree('/persist');
                FS.mount(IDBFS, {}, '/persist');
                FS.syncfs(true, function (err) { answer(err ? 2 : 1); });
                if (navigator.storage && navigator.storage.persist) navigator.storage.persist().catch(function () {});
            } catch (e) { answer(2); }
        }, &state);
        while (state.load() == 0) emscripten_futex_wait(&state, 0, INFINITY);
        ETCS_LOG("persist", (state.load() == 1 ? "/persist is this browser's store."
                                               : "this browser keeps nothing: /persist ends with the tab."));
    }
#else
    (void)path;
#endif
    return true;
}

inline void written()
{
#if defined(__EMSCRIPTEN__)
    MAIN_THREAD_ASYNC_EM_ASM({
        const it = Module['etcsPersist'] || (Module['etcsPersist'] = { busy: false, again: false });
        const write = function () {
            it.busy = true;
            it.again = false;
            FS.syncfs(false, function (err) {
                if (err) console.error('/persist was not written: ' + err);
                it.busy = false;
                if (it.again) write();
            });
        };
        if (it.busy) it.again = true; else write();
    });
#endif
}

} // namespace persist_dir

#endif // DATABASEPROVIDER_PERSISTDIR_H__
