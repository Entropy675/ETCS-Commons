/*
 * The memory a page's runtime runs in, taken before the runtime is there.
 *
 *   const memory = await EtcsMemory(script, holds, wait, say);
 *
 * EXACTLY WHAT THE PAGE NEEDS. A browser can't take part of a memory back, so
 * the size is right from the start, and it goes back whole with the document.
 * It is the sum of what each file states of itself (ETCS_WEB_TAKES,
 * core/ETCS_API.h): the loader with its pool, and the modules the page's script
 * names, whose threads each have a stack. A `detach` line is one more thread.
 * `holds` is the page's own part in megabytes: its pictures, and what a visitor
 * adds.
 *
 * TWO PLACES FOR THE WHOLE SITE, whatever the number of tabs: the runtime a
 * visitor is at and the one that comes after it. A place is a lock with the
 * site's name on it, held until its document goes, so a browser that ends a tab
 * frees its place. With both taken this waits for one, or, where `wait` is
 * false, gives up. No place, or no memory from the browser, is a RangeError.
 *
 * A PAGE THAT WANTED MORE THAN IT TOOK begins again with room for it
 * (EtcsMemory.more). The new size is this tab's, for as long as it is open.
 *
 * Nothing when the loader states no size: it was linked with a fixed memory
 * and makes its own.
 */
window.EtcsMemory = (function () {
  const wasm = new URL('../wasm/', document.currentScript.src), MB = 1048576, key = 'etcs-memory ' + location.pathname;
  let took = 0;

  let have = false;
  const ask = function (name, how) {
    return new Promise(function (answer, fail) {
      navigator.locks.request(name, how, function (lock) {
        const mine = lock && !have;
        if (mine) have = true;
        answer(have);
        return mine ? new Promise(function () {}) : undefined;
      }).catch(fail);
    });
  };
  async function place(wait, say) {
    if (!navigator.locks) return;
    const both = ['etcs runtime 1', 'etcs runtime 2'];
    for (const name of both) if (await ask(name, { ifAvailable: true })) return;
    if (!wait) throw new RangeError('two are running');
    say('waits: two are running in other tabs');
    await Promise.race(both.map(function (name) { return ask(name, {}); }));
  }

  // What a file states: `kb=3600`, and more of the loader. A module that
  // states nothing counts as 8 MB.
  async function stated(file) {
    const it = { kb: 8192 }, got = await fetch(new URL(file + '.wasm', wasm));
    if (!got.ok) return it;
    const b = new Uint8Array(await got.arrayBuffer()), text = new TextDecoder();
    let at = 8;
    const number = function () { let n = 0, by = 1, x; do { x = b[at++]; n += (x & 127) * by; by *= 128; } while (x & 128); return n; };
    while (at < b.length) {
      const kind = b[at++], size = number(), end = at + size;
      if (kind === 0) {
        const n = number(), name = text.decode(b.subarray(at, at + n));
        if (name === 'etcs.takes') for (const w of text.decode(b.subarray(at + n, end)).match(/\w+=\d+/g)) it[w.split('=')[0]] = +w.split('=')[1];
      }
      at = end;
    }
    return it;
  }

  // The scripts it starts, each relative to the script that names it, and the
  // modules it takes types from, as WebStart reads them (loaders/WebStart.h).
  async function named(script, modules, seen) {
    if (seen.has(script)) return 0;
    seen.add(script);
    const got = await fetch(script);
    if (!got.ok) return 0;
    const from = script.slice(0, script.lastIndexOf('/') + 1);
    let threads = 0;
    for (const line of (await got.text()).split('\n')) {
      if (/^\s*#/.test(line)) continue;
      const type = line.match(/\bspawn[\s(]+(\w+)::/), next = line.match(/^\s*(run|detach)\s+(\S+)/);
      if (type) modules.add(type[1]);
      if (next && next[1] === 'detach') ++threads;
      if (next) threads += await named(from + next[2], modules, seen);
    }
    return threads;
  }

  const take = async function (script, holds, wait, say) {
    await place(wait, say);
    const loader = await stated('etcs');
    if (!loader.stack) return undefined;
    const modules = new Set(['ShellProvider']);
    const threads = script ? await named(script, modules, new Set()) : 0;
    let kb = loader.kb + (loader.threads + loader.pool + threads) * loader.stack + holds * 1024;
    for (const m of await Promise.all(Array.from(modules, stated))) kb += m.kb + loader.each * loader.stack;
    took = Math.max(kb * 1024, +sessionStorage.getItem(key));
    const pages = Math.ceil(took / 65536);
    try { return new WebAssembly.Memory({ initial: pages, maximum: pages, shared: true }); }
    catch (e) { throw new RangeError(e.message); }
  };

  // `why` is what the runtime stopped with. True when that was its memory, and
  // twice the size is written down for the next start.
  take.more = function (why) {
    if (!took || !/\bOOM\b/.test(why)) return false;
    sessionStorage.setItem(key, Math.min(took * 2, 2047 * MB));
    return true;
  };
  return take;
})();
