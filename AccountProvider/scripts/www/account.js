/*
 * The account page. Each request is a short script, written here into the
 * page's own files and run from the prompt, so that what it asks of the server
 * runs off the page's thread and the terminal shows its answers. The terminal
 * also says of each that it did not come from the server.
 *
 * An address is written into its script. A password or a code never is: the
 * script names the field, and SecretPrompt reads it and empties it.
 *
 * What came of a request is the `etcs-account` event (AccountProvider.h).
 *
 * THE SESSION is the runtime's (Member), kept for this tab across a reload and
 * taken back here once the start script has said Ready. Its token goes into the
 * `etcs-in` cookie, which is what lets this browser into a room (LinkHub.h).
 */
(function () {
  // False until the start script has come to `me`.
  const ready = function () {
    try { return !!window.FS && Module.ccall('etcs_web_call', 'number', ['string', 'string', 'string'], ['me', 'Who', '']) === 1; }
    catch (e) { return false; }       // the runtime is not up yet
  };
  // The server's desk, over a link from where this page came. Said again with
  // each request until one has gone through, and refused once it is there.
  const where = [
    'peer.SetName(guest-' + Math.random().toString(36).slice(2, 10) + ')',
    'peer.Open(' + location.origin.replace(/^http/, 'ws') + '/desk/accounts)',
    'rdesk.Bind(desk @peer)',
    'me.At(@desk ' + location.hostname + ')'
  ];
  const names = ['peer', 'desk', 'rdesk', 'me', 'secret', 'other', 'mailed'];   // account.etcs's
  let linked = false, count = 0, lines = [];
  const say = function (line) { lines.push(line); };
  const run = function () {
    const all = linked ? lines : where.concat(lines);
    lines = [];
    const file = 'request' + ++count + '.etcs';
    FS.writeFile(file, ['#!/usr/bin/env etcs'].concat(names.map(function (n) { return 'requires ' + n; }), all).join('\n') + '\n');
    const b = document.createElement('button');
    b.type = 'button';
    b.hidden = true;
    b.dataset.line = file + names.map(function (n) { return ' ' + n + '=' + n; }).join('');
    document.body.append(b);
    b.click();
    b.remove();
  };
  const out = document.getElementById('out'), signed = document.getElementById('signed');
  const status = document.getElementById('status'), modules = document.getElementById('modules');
  const tell = function (words) { status.textContent = words; };
  const busy = function (yes) { document.querySelectorAll('button[data-do]').forEach(function (b) { b.disabled = yes; }); };

  // The address goes into a quoted word of a line, so only these pass.
  const address = function (id) {
    const a = document.getElementById(id).value.trim().toLowerCase();
    return /^[a-z0-9._%+-]{1,64}@[a-z0-9.-]{1,100}\.[a-z]{2,}$/.test(a) ? a : '';
  };
  const secret = function (into, field) { say(into + '.Reset()'); say(into + '.Ask(' + field + ')'); };
  const filled = function (field) { return document.querySelector('[data-secret="' + field + '"]').value !== ''; };

  let mine = '';
  const requests = {
    SignIn: { from: 'address', fields: ['password'], type: function (a) {
      secret('secret', 'password');
      say("me.SignIn('" + a + "' @secret)");
      say('me.Owned()');
    } },
    SignUp: { from: 'address', fields: ['password', 'code'], type: function (a) {
      secret('mailed', 'code');
      secret('secret', 'password');
      say("me.SignUp('" + a + "' @mailed @secret)");
      say('me.Owned()');
    } },
    Forgot: { from: 'address', fields: [], type: function (a) { say("me.Forgot('" + a + "')"); } },
    NewPassword: { from: 'address', fields: ['password', 'code'], type: function (a) {
      secret('mailed', 'code');
      secret('secret', 'password');
      say("me.NewPassword('" + a + "' @mailed @secret)");
      say('me.Owned()');
    } },
    SignOut:   { fields: [], type: function () { say('me.SignOut()'); } },
    EndOthers: { fields: [], type: function () { say('me.EndOthers()'); } },
    ChangePassword: { fields: ['now', 'next'], type: function () {
      secret('secret', 'now');
      secret('other', 'next');
      say("me.ChangePassword('" + mine + "' @secret @other)");
    } },
    NewAddress: { from: 'moved', fields: ['confirm'], type: function (a) {
      secret('secret', 'confirm');
      say("me.NewAddress('" + mine + "' @secret '" + a + "')");
    } },
    ConfirmAddress: { fields: ['movecode'], type: function () {
      secret('mailed', 'movecode');
      say('me.ConfirmAddress(@mailed)');
    } }
  };

  const came = {
    SignIn:         ['Signed in.', 'Not signed in. Check the address and the password.'],
    SignUp:         ['Your account is made and you are signed in.', 'Not made. The code must be the newest one sent to that address, and a password has 10 characters or more.'],
    Forgot:         ['If that address can have a code, one is on its way.', 'The server could not be asked.'],
    NewPassword:    ['Your new password is set and you are signed in.', 'Not set. The code must be the newest one sent to that address, and a password has 10 characters or more.'],
    SignOut:        ['Signed out.', 'Signed out here. The server did not answer.'],
    EndOthers:      ['Every other session is ended.', 'Not done.'],
    ChangePassword: ['Your password is changed.', 'Not changed. Check the current password; a new one has 10 characters or more.'],
    NewAddress:     ['If the new address can take the account, a code is on its way there.', 'Not done. Check your password.'],
    ConfirmAddress: ['Your address is changed.', 'Not changed. Check the code.'],
    Resume:         ['Signed in.', 'You are signed out. Sign in again.']
  };

  // The token, or nothing to take it away. Only this server is sent it.
  const cookie = function (token) {
    document.cookie = 'etcs-in=' + token + '; Path=/; SameSite=Strict' + (location.protocol === 'https:' ? '; Secure' : '')
      + (token ? '' : '; Max-Age=0');
  };

  document.addEventListener('etcs-account', function (ev) {
    const d = ev.detail;
    if (d.verb === 'At') return;
    if (d.verb === 'Ready') {
      // A turn later: the start script is then over, and a line can be typed.
      if (sessionStorage.getItem('etcs-account')) setTimeout(function () {
        busy(true);
        tell('Signing you back in…');
        say('me.Resume()');
        say('me.Owned()');
        run();
      });
      return;
    }
    if (d.verb === 'Owned') {
      modules.textContent = !d.who ? '' : d.more ? 'Your modules: ' + d.more.split(' ').join(', ') : 'You own no modules yet.';
      return;
    }
    linked = linked || d.ok;
    busy(false);
    if (came[d.verb]) tell(came[d.verb][d.ok ? 0 : 1]);
    // Signed out, by the button or by a session the server ended.
    if (d.token) cookie(d.token);
    else if (d.verb === 'SignOut' || d.verb === 'Resume') cookie('');
    mine = d.address;
    out.hidden = !!d.who;
    signed.hidden = !d.who;
    document.getElementById('who').textContent = mine;
    if (!d.who) modules.textContent = '';
  });

  document.querySelectorAll('form').forEach(function (f) { f.onsubmit = function (ev) { ev.preventDefault(); }; });
  document.addEventListener('click', function (ev) {
    const b = ev.target.closest('button[data-do]');
    if (!b) return;
    ev.preventDefault();
    const r = requests[b.dataset.do], a = r.from ? address(r.from) : '';
    if (r.from && !a) { tell('That does not look like an address.'); return; }
    if (!r.fields.every(filled)) { tell('Fill in every field this needs.'); return; }
    if (!ready()) { tell('Still loading. Press again in a moment.'); return; }
    busy(true);
    tell('Working…');
    r.type(a);
    run();
  });
  // The runtime's window listens on the whole page before a form does.
  for (const what of ['keydown', 'keypress', 'keyup'])
    window.addEventListener(what, function (ev) { if (ev.target.closest && ev.target.closest('form')) ev.stopImmediatePropagation(); }, true);

})();
