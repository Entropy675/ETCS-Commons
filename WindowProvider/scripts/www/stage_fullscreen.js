/*
 * THE STAGE FILLS THE SCREEN: the expand button of a page that puts a window's
 * canvas in a #stage -- one helper, mounted beside the page as
 * stage_fullscreen.js by its serve script.
 *
 * Where the browser has the Fullscreen API for an element -- a desktop,
 * Android, an iPad -- the stage is asked for it.
 * AN iPHONE HAS NONE: Safari there fullscreens a <video> and nothing else,
 * requestFullscreen and webkitRequestFullscreen are both missing on every
 * other element.
 * There -- and wherever the request is refused -- the stage is laid over the
 * whole visible viewport instead ("pseudo" fullscreen: fixed, the visual
 * viewport's size), with a button of its own in its corner to come back out
 * by: the header is under it, and a phone has no Esc. On a touch screen the
 * same button is over the browser's own fullscreen too.
 *
 * ON A TOUCH SCREEN THE STAGE STARTS SHRUNK, a picture in a page that scrolls:
 * a cover over it takes the fingers, so a swipe that lands on the stage moves
 * the page and a press expands it. Expanded, the cover is gone and the canvas
 * has every touch.
 *
 * THE BROWSER'S BAR goes when the document is scrolled, and by nothing a page
 * can call. So where there is a bar that can go (100svh is less than 100vh)
 * the document is always long enough to scroll, and expanding neither scrolls
 * nor locks it: a bar swiped away stays away. If it is still there, the pseudo
 * stage stops short of the bottom and a strip under it takes the swipe. The
 * stage is fixed, so all that moves is the bar; once it is gone the strip goes
 * and the stage has its room. Where no bar can go (a desktop, the site opened
 * from the home screen) the page under the stage is held still and there is no
 * strip.
 *
 * The page needs #stage positioned (the cover and the cross are laid over it),
 * and says how big its canvas is in an expanded stage: this only says how big
 * the stage is. The runtime's window is not told, and keeps its size.
 *
 *   const fs = EtcsStageFullscreen({ stage, button, log });
 *   fs.active()   'native' | 'pseudo' | ''
 *   fs.toggle()
 * and on every change the document hears 'etcs-fullscreen' (detail.on, detail.how).
 */
window.EtcsStageFullscreen = function (cfg) {
  const stage = cfg.stage, button = cfg.button;
  const log = cfg.log || function (m) { console.warn(m); };
  if (!stage) return { active: function () { return ''; }, toggle: function () {} };
  const doc = document, root = document.documentElement;
  const STRIP_H = 44, SETTLE_MS = 250;

  if (!doc.getElementById('etcs-stage-fullscreen-style')) {
    const st = doc.createElement('style');
    st.id = 'etcs-stage-fullscreen-style';
    st.textContent =
      '.etcs-pseudo-full { position: fixed !important; left: 0 !important; top: var(--etcs-vvt, 0px) !important;'
      + ' width: 100vw !important; height: var(--etcs-vvh, 100vh) !important; max-width: none !important; max-height: none !important;'
      + ' margin: 0 !important; aspect-ratio: auto !important; z-index: 2147483000; background: #000; box-shadow: none !important; border: 0 !important; }'
      + ' .etcs-pseudo-full canvas#canvas { width: 100% !important; height: 100% !important; border: 0 !important; border-radius: 0 !important; }'
      + ' html.etcs-pseudo-full-page, html.etcs-pseudo-full-page body { overscroll-behavior: none; }'
      + ' html.etcs-pseudo-full-page:not(.etcs-bar-goes), html.etcs-pseudo-full-page:not(.etcs-bar-goes) body { overflow: hidden !important; }'
      + ' .etcs-bar-run { position: absolute; left: 0; top: 0; width: 1px; height: 125vh; visibility: hidden; pointer-events: none; }'
      + ' .etcs-bar-strip { position: fixed; left: 0; width: 100vw; height: ' + STRIP_H + 'px; z-index: 2147483000; display: none;'
      + ' top: calc(var(--etcs-vvt, 0px) + var(--etcs-vvh, 100vh)); align-items: center; justify-content: center;'
      + ' font: 13px/1 sans-serif; color: rgba(255,255,255,0.7); background: #000; border-top: 1px solid rgba(255,255,255,0.2);'
      + ' touch-action: pan-y; user-select: none; -webkit-user-select: none; }'
      + ' .etcs-bar-strip.on { display: flex; }'
      + ' .etcs-fs-cover { position: absolute; left: 0; top: 0; width: 100%; height: 100%; z-index: 3; display: none;'
      + ' align-items: flex-end; justify-content: center; margin: 0; padding: 0 0 12px; border: 0; background: transparent;'
      + ' touch-action: manipulation; user-select: none; -webkit-user-select: none; -webkit-tap-highlight-color: transparent; }'
      + ' .etcs-fs-cover span { padding: 6px 14px; border-radius: 16px; font: 14px/1.2 sans-serif;'
      + ' color: rgba(255,255,255,0.9); background: rgba(0,0,0,0.6); border: 1px solid rgba(255,255,255,0.35); }'
      + ' @media (pointer: coarse) { .etcs-stage-shrunk > .etcs-fs-cover { display: flex; } }'
      + ' .etcs-fs-exit { position: absolute; z-index: 2147483001; display: none;'
      + ' top: calc(8px + env(safe-area-inset-top, 0px)); right: calc(8px + env(safe-area-inset-right, 0px));'
      + ' width: 40px; height: 40px; border-radius: 50%; padding: 0; font: 22px/1 sans-serif; cursor: pointer;'
      + ' color: rgba(255,255,255,0.85); background: rgba(0,0,0,0.45); border: 2px solid rgba(255,255,255,0.35);'
      + ' touch-action: manipulation; -webkit-tap-highlight-color: transparent; }'
      + ' .etcs-pseudo-full .etcs-fs-exit { display: block; }'
      + ' @media (pointer: coarse) { :fullscreen > .etcs-fs-exit { display: block; } }'
      + ' @media (pointer: coarse) { :-webkit-full-screen > .etcs-fs-exit { display: block; } }';
    doc.head.appendChild(st);
  }
  // The way out, over the stage: shown while the stage is expanded, on a
  // desktop only while it is laid over the page.
  const exitBtn = doc.createElement('button');
  exitBtn.type = 'button'; exitBtn.className = 'etcs-fs-exit'; exitBtn.title = 'shrink';
  exitBtn.setAttribute('aria-label', 'shrink');
  exitBtn.innerHTML = '&#x2715;';
  stage.appendChild(exitBtn);
  // The header's button is the one a keyboard reaches; this is the finger's.
  // Under what a page puts over its stage, from z-index 4 up.
  const cover = doc.createElement('button');
  cover.type = 'button'; cover.className = 'etcs-fs-cover'; cover.tabIndex = -1;
  cover.setAttribute('aria-hidden', 'true');
  cover.innerHTML = '<span>press to expand</span>';
  stage.appendChild(cover);
  const strip = doc.createElement('div');
  strip.className = 'etcs-bar-strip';
  strip.textContent = '\u2191 swipe up here to hide the browser bar';
  const run = doc.createElement('div');
  run.className = 'etcs-bar-run';

  const nativeEl = function () { return doc.fullscreenElement || doc.webkitFullscreenElement || null; };
  const nativeOk = function () {
    const req = stage.requestFullscreen || stage.webkitRequestFullscreen;
    const enabled = doc.fullscreenEnabled !== undefined ? doc.fullscreenEnabled
                  : doc.webkitFullscreenEnabled !== undefined ? doc.webkitFullscreenEnabled : !!req;
    return !!req && enabled !== false;
  };
  let pseudo = false, native = false, settle = 0;
  let pageY = 0, back = -1;   // where the page was at the press; where it is owed, or -1
  function active() { return nativeEl() === stage ? 'native' : pseudo ? 'pseudo' : ''; }
  function sync() {
    const how = active();
    stage.classList.toggle('etcs-stage-shrunk', !how);
    if (button) {
      button.textContent = how ? 'shrink' : 'expand';
      button.setAttribute('aria-pressed', how ? 'true' : 'false');
    }
    let ev;
    try { ev = new CustomEvent('etcs-fullscreen', { detail: { on: !!how, how: how } }); }
    catch (e) { ev = doc.createEvent('CustomEvent'); ev.initCustomEvent('etcs-fullscreen', false, false, { on: !!how, how: how }); }
    doc.dispatchEvent(ev);
  }
  // The visible viewport, not 100vh: iOS's 100vh is the page with its bars
  // gone, which runs the stage's bottom (and the pads on it) under the toolbar.
  function seenHeight() { return window.visualViewport ? window.visualViewport.height : window.innerHeight; }
  function fit() {
    if (!pseudo) return;
    const vv = window.visualViewport;
    const taken = strip.classList.contains('on') ? STRIP_H : 0;
    root.style.setProperty('--etcs-vvh', (seenHeight() - taken) + 'px');
    root.style.setProperty('--etcs-vvt', (vv ? vv.offsetTop : 0) + 'px');
  }
  // What a CSS height comes to in pixels: 0 for a unit the browser has not got.
  function pixels(height) {
    const probe = doc.createElement('div');
    probe.style.cssText = 'position: fixed; top: 0; width: 0; visibility: hidden; height: ' + height;
    doc.body.appendChild(probe);
    const px = probe.offsetHeight;
    probe.remove();
    return px;
  }
  // The strip is up while the stage is expanded and most of the bar is in view.
  // More gone from the screen than a bar takes is a keyboard or a pinch, and no
  // swipe's to give.
  function bar() {
    const large = pixels('100vh'), small = pixels('100svh');
    const travel = small > 0 ? large - small : 0, gone = large - seenHeight();
    if (travel > 8 && !run.parentNode) {
      doc.body.appendChild(run);
      doc.body.appendChild(strip);
      root.classList.add('etcs-bar-goes');
    }
    // Room for the strip's swipe, however far down the page already is.
    run.style.height = pseudo ? (pageY + 2 * large) + 'px' : '';
    strip.classList.toggle('on', pseudo && gone > travel / 2 && gone < travel * 1.5);
    fit();
  }
  // A page shorter than the full screen is scrolled to its top while the stage
  // is out of it, and stays there until the viewport is back to its own size:
  // so the place is given back at each step of that, and once more at its end.
  function giveBack() { if (back >= 0) window.scrollTo(0, back); }
  // The stage follows every step; the strip waits for the bar to settle, so
  // it is not taken from under the finger that is swiping it.
  function follow() {
    fit();
    giveBack();
    clearTimeout(settle);
    settle = setTimeout(function () { bar(); giveBack(); back = -1; }, SETTLE_MS);
  }
  // However the browser's own is left: the cross, the button, Esc, Android's back.
  function changed() {
    const was = native;
    native = nativeEl() === stage;
    sync();
    if (was && !native) { back = pageY; follow(); }
  }
  function enterPseudo() {
    pseudo = true;
    root.classList.add('etcs-pseudo-full-page');
    stage.classList.add('etcs-pseudo-full');
    sync();
    bar();
  }
  function leavePseudo() {
    pseudo = false;
    stage.classList.remove('etcs-pseudo-full');
    root.classList.remove('etcs-pseudo-full-page');
    root.style.removeProperty('--etcs-vvh');
    root.style.removeProperty('--etcs-vvt');
    window.scrollTo(0, pageY);
    sync();
    bar();
  }
  function toggle() {
    if (pseudo) { leavePseudo(); return; }
    if (nativeEl() === stage) {
      const exit = doc.exitFullscreen || doc.webkitExitFullscreen;
      if (exit) Promise.resolve(exit.call(doc)).catch(function () {});
      return;
    }
    pageY = back >= 0 ? back : window.scrollY;
    back = -1;
    if (!nativeOk()) { enterPseudo(); return; }
    const req = stage.requestFullscreen || stage.webkitRequestFullscreen;
    try {
      Promise.resolve(req.call(stage)).catch(function (e) {
        log('[etcs] fullscreen refused (' + e + ') -- the stage fills the page instead');
        enterPseudo();
      });
    } catch (e) {
      log('[etcs] fullscreen refused (' + e + ') -- the stage fills the page instead');
      enterPseudo();
    }
  }
  if (button) button.addEventListener('click', toggle);
  cover.addEventListener('click', toggle);
  exitBtn.addEventListener('click', function (ev) { ev.preventDefault(); ev.stopPropagation(); toggle(); });
  doc.addEventListener('fullscreenchange', changed);
  doc.addEventListener('webkitfullscreenchange', changed);
  // Not Esc for the pseudo one: the keys are the runtime's there, and the
  // browser does not take it first.
  if (window.visualViewport) {
    window.visualViewport.addEventListener('resize', follow);
    window.visualViewport.addEventListener('scroll', follow);
  }
  window.addEventListener('resize', follow);
  window.addEventListener('orientationchange', function () { setTimeout(follow, 250); });
  sync();
  bar();
  return { active: active, toggle: toggle };
};
