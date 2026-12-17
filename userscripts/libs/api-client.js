(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  function createGmJsonClient(baseUrl, request) {
    return (method, endpoint, data = null) => new Promise((resolve, reject) => {
      request({
        method,
        url: `${baseUrl}${endpoint}`,
        headers: { 'Content-Type': 'application/json' },
        data: data == null ? null : JSON.stringify(data),
        timeout: 30_000,
        onload: res => {
          if (res.status < 200 || res.status >= 300) {
            // The status rides on the error: a caller has to tell a refusal
            // (4xx) from a title the daemon never had (404) without parsing
            // the message back out.
            const error = new Error(`HTTP ${res.status} for ${endpoint}`);
            error.status = res.status;
            reject(error);
            return;
          }
          if (!res.responseText) { resolve(null); return; }
          // A garbled answer must not reach callers as "no data": a truncated
          // daemon reply would look like an empty item and could be saved back.
          try { resolve(JSON.parse(res.responseText)); }
          catch (error) { reject(new Error(`Malformed JSON from ${endpoint}: ${error.message}`)); }
        },
        onerror: reject,
        ontimeout: () => reject(new Error(`Request timed out for ${endpoint}`)),
        onabort: () => reject(new Error(`Request aborted for ${endpoint}`))
      });
    });
  }
  lib.api = { createGmJsonClient };
})();
