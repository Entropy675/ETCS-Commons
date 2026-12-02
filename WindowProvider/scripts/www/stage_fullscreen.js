/*
 * THE STAGE FILLS THE SCREEN: the fullscreen button of every app page that
 * puts a window's canvas in a #stage (kart, golf, chess, paint) -- one helper,
 * mounted beside each page as stage_fullscreen.js (its <app>_mounts.etcs).
 *
 * Where the browser has the Fullscreen API for an element -- a desktop,
 * Android, an iPad -- the stage is asked for it, as the pages always did.
 * AN iPHONE HAS NONE: Safari there fullscreens a <video> and nothing else,
 * requestFullscreen and webkitRequestFullscreen are both missing on every
 * other element, so the button used to warn on the console and do nothing.
 * There -- and wherever the request is refused -- the stage is laid over the
 * whole visible viewport instead ("pseudo" fullscreen: fixed, the visual
 * viewport's size, the page under it held still), with a button of its own
 * in its corner to come back out by: the header is under it, and a phone has
 * no Esc. The browser's own bars stay; added to the home screen, the site
 * opens without them.
 *
 * The window follows the stage's box either way: the page's stage observer
 * (session_page.js, or the page's own) sees the stage change size.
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

  if (!doc.getElementById('etcs-stage-fullscreen-style')) {
    const st = doc.createElement('style');
    st.id = 'etcs-stage-fullscreen-style';
    st.textContent =
      '.etcs-pseudo-full { position: fixed !important; left: 0 !important; top: var(--etcs-vvt, 0px) !important;'
      + ' width: 100vw !important; height: var(--etcs-vvh, 100vh) !important; max-width: none !important; max-height: none !important;'
      + ' margin: 0 !important; aspect-ratio: auto !important; z-index: 2147483000; background: #000; box-shadow: none !important; border: 0 !important; }'
      + ' .etcs-pseudo-full canvas#canvas { width: 100% !important; height: 100% !important; border: 0 !important; border-radius: 0 !important; }'
      + ' html.etcs-pseudo-full-page, html.etcs-pseudo-full-page body { overflow: hidden !important; overscroll-behavior: none; }'
      + ' .etcs-fs-exit { position: absolute; z-index: 2147483001; display: none;'
      + ' top: calc(8px + env(safe-area-inset-top, 0px)); right: calc(8px + env(safe-area-inset-right, 0px));'
      + ' width: 40px; height: 40px; border-radius: 50%; padding: 0; font: 22px/1 sans-serif; cursor: pointer;'
      + ' color: rgba(255,255,255,0.85); background: rgba(0,0,0,0.45); border: 2px solid rgba(255,255,255,0.35);'
      + ' touch-action: manipulation; -webkit-tap-highlight-color: transparent; }'
      + ' .etcs-pseudo-full .etcs-fs-exit { display: block; }';
    doc.head.appendChild(st);
  }
  // The way out, over the stage: shown only while it is laid over the page.
  const exitBtn = doc.createElement('button');
  exitBtn.type = 'button'; exitBtn.className = 'etcs-fs-exit'; exitBtn.title = 'leave fullscreen';
  exitBtn.setAttribute('aria-label', 'leave fullscreen');
  exitBtn.innerHTML = '&#x2715;';
  stage.appendChild(exitBtn);

  const nativeEl = function () { return doc.fullscreenElement || doc.webkitFullscreenElement || null; };
  const nativeOk = function () {
    const req = stage.requestFullscreen || stage.webkitRequestFullscreen;
    const enabled = doc.fullscreenEnabled !== undefined ? doc.fullscreenEnabled
                  : doc.webkitFullscreenEnabled !== undefined ? doc.webkitFullscreenEnabled : !!req;
    return !!req && enabled !== false;
  };
  let pseudo = false;
  function active() { return nativeEl() === stage ? 'native' : pseudo ? 'pseudo' : ''; }
  function sync() {
    const how = active();
    if (button) {
      button.textContent = how ? 'exit full' : 'fullscreen';
      button.setAttribute('aria-pressed', how ? 'true' : 'false');
    }
    let ev;
    try { ev = new CustomEvent('etcs-fullscreen', { detail: { on: !!how, how: how } }); }
    catch (e) { ev = doc.createEvent('CustomEvent'); ev.initCustomEvent('etcs-fullscreen', false, false, { on: !!how, how: how }); }
    doc.dispatchEvent(ev);
  }
  // The visible viewport, not 100vh: iOS's 100vh is the page with its bars
  // gone, which runs the stage's bottom (and the pads on it) under the toolbar.
  function fit() {
    if (!pseudo) return;
    const vv = window.visualViewport;
    root.style.setProperty('--etcs-vvh', (vv ? vv.height : window.innerHeight) + 'px');
    root.style.setProperty('--etcs-vvt', (vv ? vv.offsetTop : 0) + 'px');
  }
  function enterPseudo() {
    pseudo = true;
    root.classList.add('etcs-pseudo-full-page');
    stage.classList.add('etcs-pseudo-full');
    window.scrollTo(0, 0);
    fit();
    sync();
  }
  function leavePseudo() {
    pseudo = false;
    stage.classList.remove('etcs-pseudo-full');
    root.classList.remove('etcs-pseudo-full-page');
    root.style.removeProperty('--etcs-vvh');
    root.style.removeProperty('--etcs-vvt');
    sync();
  }
  function toggle() {
    if (pseudo) { leavePseudo(); return; }
    if (nativeEl() === stage) {
      const exit = doc.exitFullscreen || doc.webkitExitFullscreen;
      if (exit) Promise.resolve(exit.call(doc)).catch(function () {});
      return;
    }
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
  exitBtn.addEventListener('click', function (ev) { ev.preventDefault(); ev.stopPropagation(); toggle(); });
  doc.addEventListener('fullscreenchange', sync);
  doc.addEventListener('webkitfullscreenchange', sync);
  // Not Esc for the pseudo one: the keys are the game's there (kart's host
  // abandons a round with it), and the browser does not take it first.
  if (window.visualViewport) {
    window.visualViewport.addEventListener('resize', fit);
    window.visualViewport.addEventListener('scroll', fit);
  }
  window.addEventListener('resize', fit);
  window.addEventListener('orientationchange', function () { setTimeout(fit, 250); });
  sync();
  return { active: active, toggle: toggle };
};
