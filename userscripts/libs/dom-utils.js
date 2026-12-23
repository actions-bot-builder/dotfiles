(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  function el(tag, { style, dataset, text, ...props } = {}, ...children) {
    const node = document.createElement(tag);
    Object.assign(node, props);
    if (typeof style === 'string') node.style.cssText = style;
    else if (style) Object.assign(node.style, style);
    if (dataset) Object.assign(node.dataset, dataset);
    if (text !== undefined) node.textContent = text;
    node.append(...children);
    return node;
  }
  function addStyle(css) {
    const style = el('style', { text: css });
    (document.head || document.documentElement).appendChild(style);
    return style;
  }
  function setText(node, text) {
    if (node && node.textContent !== text) node.textContent = text;
  }
  lib.dom = { el, addStyle, setText };
})();
