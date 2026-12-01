/* NeonQR Offline-First Fullscreen PWA Service Worker
 * Security hardened for shared-origin hosting (github30.github.io):
 * - Strictly scoped to self.registration.scope (never intercepts sibling repos).
 * - Only opens/deletes NeonQR's own "neonqr-pwa-*" caches (never touches sibling app caches).
 * - Uses network-first when online so Wasm/JS stay version-locked and cache poisoning cannot persist.
 */

const CACHE_PREFIX = "neonqr-pwa-";
const CACHE_NAME = "neonqr-pwa-v2";

const CORE_PRECACHE = [
  "./",
  "./styles.css",
  "./manifest.webmanifest",
  "./js/theme-init.js",
  "./js/app.js",
  "./js/qr-payload.js",
  "./js/scanner-worker.js",
  "./js/webgpu-preproc.js",
  "./assets/favicon.svg",
  "./assets/icon-192.png",
  "./assets/icon-512.png",
  "./assets/icon-maskable-512.png",
  "./assets/apple-touch-icon.png",
];

const LOCALE_PRECACHE = ["./en/", "./zh/", "./ko/", "./vi/"];

self.addEventListener("install", (event) => {
  event.waitUntil(
    caches.open(CACHE_NAME).then(async (cache) => {
      await cache.addAll(CORE_PRECACHE);
      await Promise.allSettled(LOCALE_PRECACHE.map((u) => cache.add(u)));
    })
  );
});

self.addEventListener("activate", (event) => {
  event.waitUntil(
    caches
      .keys()
      .then((keys) =>
        Promise.all(
          keys
            .filter((k) => k.startsWith(CACHE_PREFIX) && k !== CACHE_NAME)
            .map((k) => caches.delete(k))
        )
      )
  );
});

self.addEventListener("message", (event) => {
  const msg = event.data;
  if (!msg || typeof msg !== "object") return;
  if (msg.type === "WARM_WASM" && typeof msg.baseName === "string") {
    const allowed = msg.baseName === "neonqr-simd" || msg.baseName === "neonqr-scalar";
    if (!allowed) return;
    const urls = [`./wasm/${msg.baseName}.js`, `./wasm/${msg.baseName}.wasm`];
    event.waitUntil(
      caches.open(CACHE_NAME).then((cache) => Promise.allSettled(urls.map((u) => cache.add(u))))
    );
  }
});

self.addEventListener("fetch", (event) => {
  const req = event.request;
  if (req.method !== "GET") return;
  const url = new URL(req.url);
  if (url.origin !== self.location.origin) return;
  if (!url.href.startsWith(self.registration.scope)) return;

  event.respondWith(
    (async () => {
      const cache = await caches.open(CACHE_NAME);
      try {
        const netResp = await fetch(req);
        if (netResp && netResp.status === 200 && netResp.type === "basic") {
          cache.put(req, netResp.clone()).catch(() => {});
        }
        return netResp;
      } catch {
        const cached = await cache.match(req, { ignoreSearch: true });
        if (cached) return cached;
        if (req.mode === "navigate") {
          const fallback = await cache.match("./", { ignoreSearch: true });
          if (fallback) return fallback;
        }
        return new Response("Offline", {
          status: 503,
          statusText: "Service Unavailable",
          headers: { "Content-Type": "text/plain; charset=utf-8" },
        });
      }
    })()
  );
});
