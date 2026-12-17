(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
  function debounce(fn, ms) {
    let timer;
    return function (...args) {
      clearTimeout(timer);
      timer = setTimeout(() => fn.apply(this, args), ms);
    };
  }
  function randomString(length = 8) {
    const alphabet = 'abcdefghijklmnopqrstuvwxyz0123456789';
    const bytes = new Uint8Array(length);
    crypto.getRandomValues(bytes);
    return Array.from(bytes, b => alphabet[b % alphabet.length]).join('');
  }
  function ready(fn) {
    if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', fn, { once: true });
    else fn();
  }
  function whenBody() {
    if (document.body) return Promise.resolve(document.body);
    return new Promise(resolve => {
      const observer = new MutationObserver(() => {
        if (document.body) { observer.disconnect(); resolve(document.body); }
      });
      observer.observe(document.documentElement, { childList: true, subtree: true });
    });
  }
  function observeChanges(root, fn, options = { childList: true, subtree: true }) {
    const observer = new MutationObserver(fn);
    observer.observe(root, options);
    return observer;
  }
  const normalizeWhitespace = value => value.replace(/\s+/g, ' ').trim();
  lib.core = { sleep, debounce, randomString, ready, whenBody, observeChanges, normalizeWhitespace };
})();
