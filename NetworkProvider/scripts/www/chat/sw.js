// THE CHAT APP'S SERVICE WORKER: keeps the page and its runtime on the phone so the app opens
// without the network, and stays out of everything that is the link's business.
//
// Network first, the cache only as the fallback: a new release reaches the phone on the next open
// it makes online, and offline it still opens [the shell; the room itself needs the link].
// NEVER cached: /pki [the registrar: sign-in and lending must be live], the /link socket, and
// anything not a GET. Bump VERSION when the shell's file list changes; old caches are dropped.
'use strict';
const VERSION = 'etcs-chat-19';
const SHELL = [
  './', 'index.html', 'modules.json', 'manifest.json', 'icon.svg',
  'boot_chat.etcs', 'NetworkProvider/scripts/chat_join.etcs',
  '/wasm/etcs.js', '/wasm/etcs.wasm', '/wasm/NetworkProvider.wasm', '/wasm/ShellProvider.wasm'
];

self.addEventListener('install', function (e) {
  // each file on its own: one missing file must not stop the rest from being kept
  e.waitUntil(caches.open(VERSION).then(function (c) {
    return Promise.all(SHELL.map(function (u) { return c.add(u).catch(function () {}); }));
  }).then(function () { return self.skipWaiting(); }));
});

self.addEventListener('activate', function (e) {
  e.waitUntil(caches.keys().then(function (keys) {
    return Promise.all(keys.filter(function (k) { return k !== VERSION; })
                           .map(function (k) { return caches.delete(k); }));
  }).then(function () { return self.clients.claim(); }));
});

self.addEventListener('fetch', function (e) {
  const req = e.request;
  const url = new URL(req.url);
  if (req.method !== 'GET' || url.origin !== self.location.origin) return;   // the network's, untouched
  if (url.pathname.startsWith('/pki') || url.pathname.startsWith('/link')) return;
  e.respondWith(fetch(req).then(function (res) {
    if (res.ok) {
      const copy = res.clone();
      caches.open(VERSION).then(function (c) { c.put(req, copy); });
    }
    return res;
  }).catch(function () {
    return caches.match(req, { ignoreSearch: true }).then(function (hit) {
      return hit || caches.match('index.html');
    });
  }));
});
