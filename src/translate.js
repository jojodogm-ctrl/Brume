(id => {
    const excluded = 'script,style,textarea,input,select,pre,code,kbd,samp,noscript,svg,math,[hidden],[translate=no],.notranslate,[role=textbox]';
    const original = new WeakMap();
    const pending = new Set();
    let batch = [], partial, timer = 0;

    function readable(node) {
        const el = node.parentElement;
        return el && !el.isContentEditable && !el.closest(excluded) && /\p{L}/u.test(node.data);
    }

    function walk(root, visit) {
        if (root.nodeType === Node.TEXT_NODE) return visit(root);
        if (root.nodeType !== Node.ELEMENT_NODE) return;
        const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
        while (walker.nextNode()) visit(walker.currentNode);
    }

    function add(node) {
        if (original.get(node)?.result === node.data) return;
        original.delete(node);
        if (readable(node)) pending.add(node);
    }

    const observer = new MutationObserver(records => {
        for (const change of records) {
            if (change.type === 'characterData') add(change.target);
            for (const node of change.addedNodes) walk(node, add);
        }
        if (pending.size && !batch.length && !timer) timer = setTimeout(() => {
            timer = 0;
            window.chrome.webview.postMessage('translate');
        }, 200);
    });

    function restore() {
        observer.disconnect();
        clearTimeout(timer);
        window.removeEventListener('pagehide', restore);
        walk(document.body, node => {
            const saved = original.get(node);
            if (saved && node.data === saved.result) node.data = saved.source;
        });
        delete window[id];
    }

    function next(results) {
        if (results) {
            for (const {entry, start, end} of batch) {
                const {node, source, rest, parts} = entry;
                if (!node.isConnected || node.data !== source || !readable(node)) continue;
                parts.push(...results.slice(start, end));
                if (rest) continue;
                const text = parts.join(' ').trim();
                if (!text) continue;
                const result = source.replace(/\S[\s\S]*\S|\S/u, () => text);
                original.set(node, {source, result});
                node.data = result;
            }
        }
        batch = [];
        const lines = [];
        while ((partial || pending.size) && lines.length < 16) {
            if (!partial) {
                const node = pending.values().next().value;
                pending.delete(node);
                if (!node.isConnected || !readable(node)) continue;
                partial = {node, source:node.data, rest:node.data.trim(), parts:[]};
            }
            const entry = partial;
            if (!entry.node.isConnected || entry.node.data !== entry.source) {
                partial = null;
                continue;
            }
            const start = lines.length;
            while (entry.rest && lines.length < 16) {
                const rest = entry.rest;
                let length = rest.length;
                if (length > 1600) {
                    length = rest.lastIndexOf(' ', 1600);
                    if (length < 800) length = /[\uD800-\uDBFF]/.test(rest[1599]) ? 1599 : 1600;
                }
                lines.push(rest.slice(0, length));
                entry.rest = rest.slice(length).trimStart();
            }
            batch.push({entry, start, end:lines.length});
            if (!entry.rest) partial = null;
        }
        return lines;
    }

    window[id] = {next, restore};
    window.addEventListener('pagehide', restore);
    walk(document.body, add);
    observer.observe(document.body, {subtree:true, childList:true, characterData:true});
    return next();
})
