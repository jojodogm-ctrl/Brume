chrome.runtime.onMessage.addListener((message, sender, reply) => {
    if (!sender.tab) return;
    const key = String(sender.tab.id);
    if (message === 'level') {
        chrome.storage.session.get(key).then(values => reply(values[key] ?? 100));
        return true;
    }
    const level = message?.restore;
    if (sender.frameId === 0 && Number.isInteger(level) && level >= 0 && level <= 100) {
        chrome.storage.session.set({[key]: level}).then(() => chrome.tabs.sendMessage(sender.tab.id, level))
            .then(reply, () => reply(false));
        return true;
    }
});

chrome.tabs.onRemoved.addListener(id => chrome.storage.session.remove(String(id)));
