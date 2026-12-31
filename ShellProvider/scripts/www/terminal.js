/*
 * The terminal every page carries: a button in the corner, and the runtime
 * behind it.
 *
 *   <script src="/shell/terminal.js" defer></script>
 *       The runtime starts when the button is first pressed. Until then the
 *       page has fetched this file and its stylesheet, nothing else.
 *
 *   <script src="/shell/terminal.js" data-run="boot.etcs" defer></script>
 *       The page is a program: its script starts with it, and the button opens
 *       the terminal of that same runtime. data-resume goes on with the run
 *       this browser kept.
 *
 *   data-holds  how many megabytes the page's own work takes: its pictures and
 *               what a visitor adds (memory.js). 8 when it isn't said.
 *   data-open   the terminal is open from the start.
 *   data-wait   the script waits until something on the page is pressed. The
 *               page's own button for it says data-start. Opened with ?new, the
 *               page begins a new run whatever was kept.
 *
 *   <button data-line="jobs">        types that line at the prompt
 *   <button data-call="menu.Save">   calls that verb of a name the script gave,
 *                                    with what follows a space as its argument
 *       Anywhere in the page. The navigator's own menu comes as the first kind,
 *       over the line (loaders/etcs.cc); data-more says what a line still wants.
 *
 * TWO VIEWS OF THE PROMPT, switched in the terminal's bar and kept by the
 * browser. As buttons, the menu stands in for the line, which shows when there
 * is nothing to press or a button wants words. As typing, there is the line
 * alone. A finger begins with buttons, a keyboard with the line.
 *
 * MARKUP AND START LINES, and no more. What the terminal shows and what a line
 * does are the Shell's (Web/WebTerminal.h); what is loaded is what the script
 * names (loaders/WebStart.h). A page whose browser can't run the runtime keeps
 * everything else it had.
 */
(function () {
  const me = document.currentScript, run = me.dataset.run, frame = window.frameElement;

  const css = document.createElement('link');
  css.rel = 'stylesheet';
  css.href = new URL('terminal.css', me.src);
  document.head.append(css);
  const title = 'native browser ETCS WASM console';

  const box = document.createElement('div');
  box.id = 'etcs';
  box.innerHTML =
    '<button id="etcs-open" type="button" aria-expanded="false" aria-controls="etcs-panel">ETCS <span id="etcs-state"></span></button>' +
    '<section id="etcs-panel" aria-label="ETCS terminal" hidden>' +
      '<header><b>ETCS</b> <span id="etcs-now">' + title + '</span>' +
        '<button id="etcs-view" type="button"></button><button id="etcs-close" type="button" aria-label="close">&times;</button></header>' +
      '<div id="etcs-out" role="log"></div>' +
      '<div id="etcs-keys"></div>' +
      '<form id="etcs-form"><label for="etcs-line">&rsaquo;</label>' +
        '<input id="etcs-line" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false" enterkeyhint="send"></form>' +
    '</section>';
  document.body.append(box);
  const el = function (id) { return document.getElementById('etcs-' + id); };
  const state = function (text) { el('state').textContent = text; el('now').textContent = text || title; };
  const call = function (name, type, types, args) { return up ? Module.ccall(name, type, types, args) : null; };

  /*
   * ON A PHONE AND IN WEBKIT, Apple's engine, IT IS THE WHOLE SCREEN, never a panel
   * over the page: a panel takes the scrolling that was meant for the page. It
   * is laid over all of what is seen, which a phone's keyboard makes smaller,
   * and has its own way back. A finger begins with the menu as buttons, so the
   * keyboard comes when a button wants words and not before.
   */
  const finger = matchMedia('(pointer: coarse)').matches, webkit = /^Apple/.test(navigator.vendor), seen = window.visualViewport;
  if (seen && (finger || webkit)) {
    const fit = function () {
      box.style.setProperty('--etcs-top', seen.offsetTop + 'px');
      box.style.setProperty('--etcs-height', seen.height + 'px');
    };
    box.className = 'etcs-full';
    seen.addEventListener('resize', fit);
    seen.addEventListener('scroll', fit);
    fit();
  }

  let buttons = finger, held = false;
  try { buttons = (localStorage.getItem('etcs-view') || (finger ? 'buttons' : 'type')) === 'buttons'; } catch (e) {}
  function view() {
    el('panel').classList.toggle('etcs-buttons', buttons);
    el('view').textContent = buttons ? 'type instead' : 'buttons instead';
  }
  // To the line, or to the first button where the line isn't shown.
  function focus() {
    const line = el('line');
    (line.offsetParent ? line : el('keys').firstElementChild || line).focus();
  }
  view();
  el('view').onclick = function () {
    buttons = !buttons;
    try { localStorage.setItem('etcs-view', buttons ? 'buttons' : 'type'); } catch (e) {}
    view();
    if (!finger) focus();
  };
  // A press takes its button away. The next menu has the keys again, so that
  // Escape and Ctrl+C stay the terminal's and not the page's.
  new MutationObserver(function () {
    if (!held || !el('keys').firstElementChild) return;
    held = false;
    if (buttons && !finger) focus();
  }).observe(el('keys'), { childList: true });

  let started = false, up = false, early = [];
  function type(line) {
    if (!up) { early.push(line); start(); return; }
    held = el('panel').contains(document.activeElement);
    el('panel').classList.remove('etcs-words');
    call('etcs_web_type_line', null, ['string'], [line]);
    el('keys').replaceChildren();
  }

  const add = function (src) {
    return new Promise(function (here, fail) {
      const s = document.createElement('script');
      s.src = new URL(src, me.src);
      s.onload = here;
      s.onerror = fail;
      document.body.append(s);
    });
  };
  // To the page that has this one in a frame: there is no room for it
  // (etcsfull), or it can't go on (etcsstopped).
  const tell = function (what, why) { if (frame) frame.dispatchEvent(new CustomEvent(what, { detail: why })); };
  // One runtime at a time, in a browser that keeps the memory of an old one too
  // long to have two at once. A line for each browser.
  const single = [
    webkit,                                    // Safari, and all on an iPhone or iPad
    /\bGecko\/\d/.test(navigator.userAgent)    // Firefox
  ].includes(true);
  async function start() {
    if (started) return;
    started = true;
    if (single && frame && frame.dataset.next) {
      tell('etcsfull', 'This browser keeps the memory of old runtimes too long to have two at once. This one ends first, and the next one makes your sheet again.');
      return;
    }
    if (!window.crossOriginIsolated) { state('needs a newer browser'); return; }
    state('loading');
    let memory;
    try {
      await add('memory.js');
      memory = await EtcsMemory(run, +(me.dataset.holds || 8), !frame || !frame.dataset.next, state);
      state('loading');
    } catch (e) {
      state(e instanceof RangeError ? 'no memory for it here' : 'did not load');
      tell(e instanceof RangeError ? 'etcsfull' : 'etcsstopped');
      return;
    }
    window.Module = {
      canvas: document.getElementById('canvas'),
      arguments: run ? (me.hasAttribute('data-resume') && location.search !== '?new' ? ['--resume', run] : [run]) : [],
      setStatus: state,
      onRuntimeInitialized: function () { up = true; early.forEach(type); },
      onAbort: function (why) {
        up = false;
        const more = EtcsMemory.more(why);
        state(more ? 'its memory was full: load the page again' : 'stopped');
        if (more && me.hasAttribute('data-resume')) again();
        else tell(more ? 'etcsfull' : 'etcsstopped');
      }
    };
    if (memory) Module.wasmMemory = memory;
    add('../wasm/etcs.js').catch(function () { state('did not load'); tell('etcsstopped'); });
  }
  /*
   * A run that is kept goes on in a new document, which is how a browser gives
   * a runtime another size. A page that waits for its button doesn't wait again.
   */
  function again() {
    sessionStorage.setItem('etcs-again', location.pathname);
    location.replace(location.pathname);
  }
  const wasAgain = sessionStorage.getItem('etcs-again') === location.pathname;
  sessionStorage.removeItem('etcs-again');

  function show(open) {
    el('panel').hidden = !open;
    el('open').setAttribute('aria-expanded', String(open));
    if (open) start();
    if (!open) el('open').focus();
    else if (!finger) focus();
  }
  el('open').onclick = function () { show(el('panel').hidden); };
  el('close').onclick = function () { show(false); };

  el('form').onsubmit = function (ev) {
    ev.preventDefault();
    type(el('line').value);
    el('line').value = el('line').placeholder = '';
  };
  document.addEventListener('click', function (ev) {
    const b = ev.target.closest('[data-line], [data-call], [data-start]');
    if (!b) return;
    if (b.hasAttribute('data-start')) { b.remove(); start(); return; }
    if (b.dataset.call) {
      const at = b.dataset.call.match(/^(\w+)\.(\w+) ?(.*)$/);
      call('etcs_web_call', 'number', ['string', 'string', 'string'], at.slice(1));
      return;
    }
    if (b.dataset.more) {
      if (el('panel').hidden) show(true);
      el('panel').classList.add('etcs-words');
      el('line').value = b.dataset.line + ' ';
      el('line').placeholder = b.dataset.more;
      el('line').focus();
    }
    else type(b.dataset.line);
  });

  /*
   * THE PANEL'S KEYS ARE THE PANEL'S. The browser's window layer listens on the
   * whole page before any element does, and takes Tab and Backspace for the
   * canvas. This listener is there first, so a key typed here is typed here.
   */
  for (const type of ['keydown', 'keypress', 'keyup'])
    window.addEventListener(type, function (ev) {
      if (!el('panel').contains(ev.target)) return;
      ev.stopImmediatePropagation();
      if (type !== 'keydown') return;
      const step = ev.key === 'ArrowUp' ? -1 : ev.key === 'ArrowDown' ? 1 : 0;
      if (ev.key === 'Escape') show(false);
      else if (ev.key === 'c' && ev.ctrlKey && !String(window.getSelection())) call('etcs_web_interrupt', null, [], []);
      else if (step && ev.target === el('line')) {
        ev.preventDefault();
        el('line').value = call('etcs_web_recall_line', 'string', ['number'], [step]) || '';
      }
    }, true);

  if (me.hasAttribute('data-open')) show(true);
  else if (run && (wasAgain || !me.hasAttribute('data-wait'))) {
    if (wasAgain) document.querySelectorAll('[data-start]').forEach(function (b) { b.remove(); });
    start();
  }
})();
