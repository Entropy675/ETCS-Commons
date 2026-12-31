/*
 * Playing with others, on a game's page.
 *
 *   <form id="with"></form>
 *   <script src="session.js" data-game="battle"
 *           data-host="KartProvider/scripts/kart_host.etcs"
 *           data-join="KartProvider/scripts/kart_join.etcs"></script>
 *
 * A name, and a button. On the page itself the button hosts, and then gives the
 * link to send. On that link (?join=<host>) it joins the host. With data-leave, a
 * second button leaves again: it says that verb of the game, with the name, and
 * the first button is back.
 *
 * With data-code the name is a short code instead of a person's: the button makes
 * a board under a new one, the box takes one somebody gave you, and whoever
 * gives the same code is on the same board. ?join=<code> fills the box.
 *
 * Where the site has accounts, its rooms take only those signed in (LinkHub.h),
 * and the link to the account page stands beside the button until then.
 *
 * Names are said by verbs, on `session` and on the game's own name, both from
 * the start script. What waits on the network is a script, typed at the prompt
 * (terminal.js, data-line), so the terminal has what it answers.
 */
(function () {
  const me = document.currentScript.dataset, form = document.getElementById('with');
  const plain = function (s) { return (s || '').replace(/[^\w-]/g, '').slice(0, 24); };
  const host = plain(new URLSearchParams(location.search).get('join')), kept = 'etcs-name';
  const coded = 'code' in me;
  // Letters that read apart when a code is said aloud.
  const letters = 'abcdefghjkmnpqrstuvwxyz23456789';
  const fresh = function () {
    return Array.from(crypto.getRandomValues(new Uint8Array(5)), function (n) { return letters[n % letters.length]; }).join('');
  };

  const add = function (tag, more) { const e = Object.assign(document.createElement(tag), more); form.append(e); return e; };
  const name = add('input', { value: sessionStorage.getItem(kept) || 'driver-' + Math.random().toString(36).slice(2, 6), size: 12, title: 'your name' });
  const go = add('button', { textContent: host ? 'join ' + host : 'host' }), offer = go.textContent;
  const leave = add('button', { type: 'button', hidden: true, textContent: 'leave', title: 'play alone again' });
  if (!/(^|; )etcs-in=/.test(document.cookie))
    fetch('/account/').then(function (r) { if (r.ok) add('a', { href: '/account/', textContent: 'sign in first' }); });

  // False while the start script has not come to that name.
  const say = function (on, verb, words) {
    return !!window.Module && !!Module.ccall
      && Module.ccall('etcs_web_call', 'number', ['string', 'string', 'string'], [on, verb, words]) === 1;
  };
  let codes = null;
  if (coded) {
    name.remove(); go.remove();
    const make = add('button', { type: 'button', textContent: 'share by code' });
    const box = add('input', { value: host, size: 6, maxLength: 24, placeholder: 'code', title: 'a code you were given' });
    const join = add('button', { textContent: 'join' });
    codes = { make: make, box: box, join: join };
    const start = function (code, script, hosting) {
      if (!say('session', 'SetName', hosting ? code : fresh())) return false;
      if (!hosting) { say('session', 'Seek', code); say(me.game, 'Join', code); }
      else say(me.game, 'Host', code);
      const line = add('button', { hidden: true, type: 'button' });
      line.dataset.line = script + ' ' + me.game + '=' + me.game + ' session=session';
      line.click();
      line.remove();
      make.disabled = box.disabled = join.disabled = true;
      return true;
    };
    make.onclick = function () {
      const code = fresh();
      if (!start(code, me.host, true)) return;
      box.value = code;
      const link = add('input', { readOnly: true, size: 30, title: 'the link to send', value: location.origin + location.pathname + '?join=' + code });
      link.onfocus = function () { link.select(); };
    };
    form.onsubmit = function (ev) {
      ev.preventDefault();
      const code = plain(box.value).toLowerCase();
      if (code && !join.disabled) start(code, me.join, false);
    };
  }
  else form.onsubmit = function (ev) {
    ev.preventDefault();
    const my = plain(name.value);
    if (!my || go.disabled || !say('session', 'SetName', my)) return;
    sessionStorage.setItem(kept, my);
    name.value = my;
    name.disabled = go.disabled = true;
    if (host) { say('session', 'Seek', host); say(me.game, 'Join', my + ' ' + host); }
    else say(me.game, 'Host', my);
    const line = add('button', { hidden: true, type: 'button' });
    line.dataset.line = (host ? me.join : me.host) + ' ' + me.game + '=' + me.game + ' session=session';
    line.click();
    line.remove();
    leave.hidden = !me.leave;
    if (host) { go.textContent = 'with ' + host; return; }
    go.textContent = 'send this link';
    const link = add('input', { readOnly: true, size: 36, title: 'the link to send', value: location.origin + location.pathname + '?join=' + my });
    link.onfocus = function () { link.select(); };
    link.focus();
  };
  leave.onclick = function () {
    if (!say(me.game, me.leave, name.value)) return;
    form.querySelectorAll('[readonly]').forEach(function (link) { link.remove(); });
    name.disabled = go.disabled = false;
    go.textContent = offer;
    leave.hidden = true;
  };
  // The runtime's window listens on the whole page before the form does.
  for (const what of ['keydown', 'keypress', 'keyup'])
    window.addEventListener(what, function (ev) { if (form.contains(ev.target)) ev.stopImmediatePropagation(); }, true);
})();
