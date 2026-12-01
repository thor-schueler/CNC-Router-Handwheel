// Minimal service worker for the handwheel configuration page.
// The page itself is served by the ESP32 behind Caddy (see Caddyfile). This worker only does two things:
//   1. when the wheel does not answer, show offline.html instead of the browser's error page, and
//   2. keep that offline page (and the icons) cached.
// The config page is a live form, so it is never cached.
//
// To ship a change to this file or to offline.html, bump VERSION: the browser fetches sw.js on every start
// and installs the new worker, which replaces the old cache.

const VERSION = 'v2';
const CACHE_PREFIX = 'wheel-offline-';
const CACHE = CACHE_PREFIX + VERSION;
const FETCH_TIMEOUT_MS = 8000;

const OFFLINE_URL = new URL('offline.html', self.registration.scope).href;
// Kept short and fetched one after the other: the wheel's web server is small and drops large replies when several are in flight.
const PRECACHE = ['offline.html', 'icons/favicon.svg']
  .map((p) => new URL(p, self.registration.scope).href);

self.addEventListener('install', (event) => {
  event.waitUntil(caches.open(CACHE).then(async (cache) => { for (const url of PRECACHE) { await cache.add(url); } }).then(() => self.skipWaiting()));
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    caches.keys()
      // only touch caches this worker created; other apps on the same origin keep theirs
      .then((keys) => Promise.all(keys.filter((k) => k.startsWith(CACHE_PREFIX) && k !== CACHE).map((k) => caches.delete(k))))
      .then(() => self.clients.claim())
  );
});

// Caddy answers 502/503/504 when the wheel is switched off or off the network.
function isUnreachable(response) {
  return response.status === 502 || response.status === 503 || response.status === 504;
}

function offlinePage() {
  // read from this worker's own cache, never from another cache on the origin
  return caches.open(CACHE).then((cache) => cache.match(OFFLINE_URL));
}

function fetchWithTimeout(request) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), FETCH_TIMEOUT_MS);
  return fetch(request, { signal: controller.signal }).finally(() => clearTimeout(timer));
}

self.addEventListener('fetch', (event) => {
  const request = event.request;
  // Only page loads (GET navigations) get the offline fallback. Form posts, downloads and sub-resources
  // go straight to the network untouched.
  if (request.method !== 'GET' || request.mode !== 'navigate') {
    return;
  }
  event.respondWith(
    fetchWithTimeout(request)
      .then((response) => (isUnreachable(response) ? offlinePage().then((page) => page || response) : response))
      .catch(() => offlinePage().then((page) => page || Response.error()))
  );
});
