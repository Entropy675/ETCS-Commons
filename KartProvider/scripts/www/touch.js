/*
 * Driving by touch: a stick and a fire button over the expanded stage of a
 * touch screen, and nowhere else.
 *
 *   <div id="stage"><canvas id="canvas"></canvas></div>
 *   <script src="touch.js" data-game="battle"></script>
 *
 * They say the battle's own verbs: over is its Wheel and up and down its Pedal,
 * each by level, and fire is its Key, the space bar. A verb is said when what it
 * says changes, not for every move of a finger.
 */
(function () {
  const game = document.currentScript.dataset.game, stage = document.getElementById('stage');
  const LEVELS = 8, DEAD = 0.15, FULL = 0.85, SPACE = 32;

  const css = document.createElement('style');
  css.textContent =
    '.touch { position: absolute; z-index: 4; bottom: calc(16px + env(safe-area-inset-bottom, 0px)); display: none;'
    + ' border: 2px solid rgba(255,255,255,.35); border-radius: 50%; background: rgba(0,0,0,.25); color: rgba(255,255,255,.7);'
    + ' touch-action: none; user-select: none; -webkit-user-select: none; -webkit-tap-highlight-color: transparent; }'
    + ' .touch-stick { left: calc(16px + env(safe-area-inset-left, 0px)); width: 160px; height: 160px; }'
    + ' .touch-stick i { position: absolute; left: 50px; top: 50px; width: 56px; height: 56px; border-radius: 50%; background: rgba(255,255,255,.35); }'
    + ' .touch-fire { right: calc(16px + env(safe-area-inset-right, 0px)); width: 104px; height: 104px; font: 18px/1 sans-serif; }'
    + ' .touch-fire.held { background: rgba(255,255,255,.3); }'
    + ' @media (pointer: coarse) { #stage:not(.etcs-stage-shrunk) > .touch { display: block; } }';
  document.head.append(css);

  const said = { Wheel: '0', Pedal: '0', Key: SPACE + ' 0' };
  const say = function (verb, words) {
    if (said[verb] === words || !window.Module || !Module.ccall) return;
    if (Module.ccall('etcs_web_call', 'number', ['string', 'string', 'string'], [game, verb, words]) === 1) said[verb] = words;
  };
  // How far out, -1 to 1, as a level: none near the middle, all of it near the edge.
  const level = function (far) {
    const n = Math.round(Math.min(1, Math.max(0, (Math.abs(far) - DEAD) / (FULL - DEAD))) * LEVELS);
    return String(far < 0 ? -n : n);
  };

  const add = function (tag, look, title) {
    const e = Object.assign(document.createElement(tag), { className: 'touch ' + look, title: title });
    stage.append(e);
    return e;
  };
  // One finger each, kept by the control it went down on until it is lifted.
  const hold = function (e, at, up) {
    let finger = null;
    const let_go = function () { if (finger === null) return; finger = null; up(); };
    e.addEventListener('pointerdown', function (ev) {
      ev.preventDefault();
      if (finger !== null) return;
      finger = ev.pointerId;
      e.setPointerCapture(finger);
      at(ev);
    });
    e.addEventListener('pointermove', function (ev) { if (ev.pointerId === finger) at(ev); });
    for (const end of ['pointerup', 'pointercancel', 'lostpointercapture'])
      e.addEventListener(end, function (ev) { if (ev.pointerId === finger) let_go(); });
    e.addEventListener('contextmenu', function (ev) { ev.preventDefault(); });
    document.addEventListener('etcs-fullscreen', let_go);   // shrunk under the finger
  };

  const stick = add('div', 'touch-stick', 'over steers, up goes, down brakes and backs up'), knob = document.createElement('i');
  stick.append(knob);
  const push = function (x, y) {
    say('Wheel', level(x));
    say('Pedal', level(-y));
    knob.style.transform = 'translate(' + x * 50 + 'px, ' + y * 50 + 'px)';
  };
  hold(stick, function (ev) {
    const r = stick.getBoundingClientRect(), half = r.width / 2;
    const x = (ev.clientX - r.left) / half - 1, y = (ev.clientY - r.top) / half - 1, out = Math.max(1, Math.hypot(x, y));
    push(x / out, y / out);
  }, function () { push(0, 0); });

  const fire = add('button', 'touch-fire', 'fire');
  fire.type = 'button';
  fire.textContent = 'fire';
  fire.tabIndex = -1;
  hold(fire, function () { fire.classList.add('held'); say('Key', SPACE + ' 1'); },
             function () { fire.classList.remove('held'); say('Key', SPACE + ' 0'); });
})();
