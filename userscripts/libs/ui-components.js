(() => {
  'use strict';
  const lib = globalThis.UserScriptLib ??= {};
  const { el } = lib.dom;
  const font = 'font-family:Roboto,Helvetica,Arial,sans-serif;';
  function undoToast({ containerId, prefix = 'Removed', title, onUndo, duration = 5000, color = '#e53935' }) {
    let container = document.getElementById(containerId);
    if (!container) {
      container = el('div', { id: containerId, style: 'position:fixed;bottom:24px;left:50%;transform:translateX(-50%);display:flex;flex-direction:column-reverse;gap:8px;z-index:2147483647;pointer-events:none;' });
      document.body.appendChild(container);
    }
    const label = el('span', { style: 'flex:1;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;' }, `${prefix} `, el('b', { text: title }));
    const btn = el('button', { className: 'tm-undo-btn', text: 'Undo', style: 'background:#f5c518;color:#000;font-weight:bold;border:none;border-radius:4px;padding:4px 10px;cursor:pointer;font-size:12px;white-space:nowrap;' });
    const toast = el('div', { style: `pointer-events:auto;background:#1c1c1c;color:#f5f5f5;border:1px solid ${color};border-left:4px solid ${color};border-radius:6px;padding:9px 14px;box-shadow:0 6px 20px rgba(0,0,0,.65);display:flex;align-items:center;gap:12px;${font}font-size:13px;min-width:280px;max-width:440px;` }, label, btn);
    let timer;
    const close = () => {
      clearTimeout(timer);
      toast.style.opacity = '0';
      toast.style.transition = 'opacity 0.2s ease';
      setTimeout(() => toast.remove(), 200);
    };
    btn.onclick = () => { btn.disabled = true; close(); return onUndo(); };
    container.appendChild(toast);
    timer = setTimeout(close, duration);
    return toast;
  }
  function createListModal({ id, title, items, emptyText, actionLabel, getUrl, getLabel, onAction, onError = console.error, onClose = () => {} }) {
    const overlay = el('div', { id, style: `position:fixed;top:0;left:0;width:100vw;height:100vh;background:rgba(0,0,0,.72);z-index:2147483647;display:flex;align-items:center;justify-content:center;${font}` });
    const box = el('div', { style: 'background:#1c1c1c;color:#f5f5f5;border:1px solid #444;border-radius:8px;width:540px;max-width:92vw;max-height:80vh;display:flex;flex-direction:column;box-shadow:0 10px 32px rgba(0,0,0,.85);overflow:hidden;' });
    const heading = el('span', { style: 'font-weight:bold;font-size:15px;color:#f5c518;' });
    const closeBtn = el('button', { text: '✕', style: 'background:transparent;border:none;color:#aaa;font-size:16px;cursor:pointer;padding:0 4px;' });
    const header = el('div', { style: 'padding:14px 18px;border-bottom:1px solid #333;display:flex;align-items:center;justify-content:space-between;background:#222;' }, heading, closeBtn);
    const content = el('div', { style: 'padding:12px 18px;overflow-y:auto;flex:1;display:flex;flex-direction:column;gap:8px;' });
    const ids = [...items];
    const refresh = () => {
      heading.textContent = `${title} (${ids.length})`;
      if (!ids.length) content.appendChild(el('div', { text: emptyText, style: 'color:#888;font-size:13px;text-align:center;padding:28px 0;' }));
    };
    const onKey = e => { if (e.key === 'Escape') close(); };
    function close() {
      overlay.remove();
      document.removeEventListener('keydown', onKey);
      onClose();
    }
    closeBtn.onclick = close;
    overlay.onclick = e => { if (e.target === overlay) close(); };
    for (const id of ids) {
      const link = el('a', { href: getUrl(id), target: '_blank', rel: 'noopener noreferrer', text: id, style: 'color:#edf5f7;text-decoration:none;font-size:13px;font-weight:bold;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;' });
      const sub = el('span', { text: `${id} • Loading title name…`, style: 'color:#777;font-size:11px;' });
      const info = el('div', { style: 'display:flex;flex-direction:column;overflow:hidden;flex:1;' }, link, sub);
      const action = el('button', { text: actionLabel, style: 'background:#333;color:#eee;border:1px solid #555;border-radius:4px;padding:5px 10px;font-size:11px;font-weight:bold;cursor:pointer;white-space:nowrap;' });
      const row = el('div', { style: 'display:flex;align-items:center;justify-content:space-between;padding:8px 12px;background:#262626;border-radius:4px;border:1px solid #333;gap:12px;' }, info, action);
      action.onclick = async () => {
        action.disabled = true;
        try {
          await onAction(id);
          row.remove();
          ids.splice(ids.indexOf(id), 1);
          refresh();
        } catch (error) { action.disabled = false; onError(error); }
      };
      content.appendChild(row);
      Promise.resolve().then(() => getLabel(id)).then(name => { link.textContent = name; sub.textContent = id; }).catch(() => { sub.textContent = id; });
    }
    refresh();
    box.append(header, content);
    overlay.appendChild(box);
    document.addEventListener('keydown', onKey);
    document.body.appendChild(overlay);
    return { element: overlay, close };
  }
  function notice({ id, message, isError = false, style = {} }) {
    let node = document.getElementById(id);
    if (!node) {
      node = el('div', { id, style: { position: 'fixed', right: '20px', bottom: '20px', zIndex: '2147483647', maxWidth: '440px', padding: '14px 18px', borderRadius: '8px', background: '#222', color: '#fff', font: '14px/1.5 system-ui, sans-serif', boxShadow: '0 3px 18px rgba(0,0,0,0.35)', ...style } });
      document.body.appendChild(node);
    }
    node.style.borderLeft = isError ? '4px solid #e55' : '4px solid #5b8';
    node.textContent = message;
    return node;
  }
  lib.ui = { undoToast, createListModal, notice };
})();
