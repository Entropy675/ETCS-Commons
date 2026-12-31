#ifndef PAINTPROVIDER_PAGEFILES_H__
#define PAINTPROVIDER_PAGEFILES_H__
#if defined(__EMSCRIPTEN__)
#include "../../ontology.h"
#include <emscripten.h>
#include <string>

/*
 * page_files -- a file the visitor can see, and a file the runtime can open.
 *
 * The runtime's files are names in memory. These two move one across: save()
 * hands a file here to the browser as a download, open() asks for one with the
 * browser's own dialog and writes it under /uploads. What a file is for is the
 * caller's.
 *
 * Both reach the page's thread from whichever thread calls them.
 */
namespace page_files {

inline void save(const std::string& path, const std::string& as)
{
    MAIN_THREAD_EM_ASM({
        // Kept until the next one: the browser may still be reading it.
        if (Module['etcsSaved']) URL.revokeObjectURL(Module['etcsSaved']);
        Module['etcsSaved'] = URL.createObjectURL(new Blob([FS.readFile(UTF8ToString($0))]));
        const a = document.createElement('a');
        a.href = Module['etcsSaved'];
        a.download = UTF8ToString($1);
        a.click();
    }, path.c_str(), as.c_str());
}

/*
 * arrived(who, path) once a file is chosen and here, on the page's thread; not
 * at all when the dialog is dismissed. By RID, because the entity that asked
 * may be gone by then.
 *
 * A browser opens the dialog only for a press that just happened. One on the
 * canvas comes here through a worker and back, which the browsers' few seconds
 * of grace allow for.
 */
inline void open(const char* accept, ETCS::RID who, void (*arrived)(ETCS::RID, const char*))
{
    MAIN_THREAD_ASYNC_EM_ASM({
        const who = $1;
        const arrived = $2;
        const input = document.createElement('input');
        input.type = 'file';
        input.accept = UTF8ToString($0);
        input.onchange = function () {
            const file = input.files[0];
            if (!file) return;
            file.arrayBuffer().then(function (bytes) {
                const path = '/uploads/' + file.name.split('/').join('_');
                FS.mkdirTree('/uploads');
                FS.writeFile(path, new Uint8Array(bytes));
                const at = stringToNewUTF8(path);
                getWasmTableEntry(arrived)(who, at);
                _free(at);
            });
        };
        input.click();
    }, accept, who, arrived);
}

} // namespace page_files

#endif // __EMSCRIPTEN__
#endif // PAINTPROVIDER_PAGEFILES_H__
