(() => {
  const defaultOptions = Object.freeze({
    optionsVersion: 4,
    activationShortcut: Object.freeze({
      key: ',',
      shiftKey: false,
      ctrlKey: true,
      altKey: false,
      metaKey: false,
    }),
    newTabActivationShortcut: Object.freeze({
      key: '.',
      shiftKey: false,
      ctrlKey: true,
      altKey: false,
      metaKey: false,
    }),
    autoTrigger: false,
    activateNewTab: true,
    ignoreWhileInputFocused: false,
  })

  function normalizeShortcut(shortcut, fallback) {
    if (
      !shortcut ||
      typeof shortcut.key !== 'string' ||
      shortcut.key.length === 0 ||
      shortcut.key.length > 64
    ) {
      return fallback
    }

    return {
      key: shortcut.key,
      shiftKey: shortcut.shiftKey === true,
      ctrlKey: shortcut.ctrlKey === true,
      altKey: shortcut.altKey === true,
      metaKey: shortcut.metaKey === true,
    }
  }

  function processOptions(options) {
    if (!options || options.optionsVersion !== defaultOptions.optionsVersion) {
      return { ...defaultOptions }
    }

    return {
      optionsVersion: defaultOptions.optionsVersion,
      activationShortcut: normalizeShortcut(
        options.activationShortcut,
        defaultOptions.activationShortcut,
      ),
      newTabActivationShortcut: normalizeShortcut(
        options.newTabActivationShortcut,
        defaultOptions.newTabActivationShortcut,
      ),
      autoTrigger:
        typeof options.autoTrigger === 'boolean'
          ? options.autoTrigger
          : defaultOptions.autoTrigger,
      activateNewTab:
        typeof options.activateNewTab === 'boolean'
          ? options.activateNewTab
          : defaultOptions.activateNewTab,
      ignoreWhileInputFocused:
        typeof options.ignoreWhileInputFocused === 'boolean'
          ? options.ignoreWhileInputFocused
          : defaultOptions.ignoreWhileInputFocused,
    }
  }

  const keyjump = (window.__KEYJUMP__ = window.__KEYJUMP__ || {})
  keyjump.processOptions = processOptions
  keyjump.bootstrapState = function bootstrapState(state, callback) {
    chrome.storage.local.get('keyjumpSettings', (stored) => {
      state.options = processOptions(stored.keyjumpSettings)
      callback(state)
    })
  }
})()
