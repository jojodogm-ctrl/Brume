// WebView2 opens chrome.windows.create popups without returning their window or tab.
function brumeOpenLogin(sender, url, opened) {
    const tab = sender?.tab;
    if (sender?.id !== chrome.runtime.id || !tab?.id || !tab.windowId || !URL.canParse(url)) return;
    const login = new URL(url);
    if (login.protocol !== "https:" || login.origin !== "https://login.bitdefender.com" ||
        login.username || login.password) return;
    const page = sender.url?.split(/[?#]/, 1)[0];
    if (page !== chrome.runtime.getURL("data/default_popup.html") &&
        page !== chrome.runtime.getURL("data/index.html")) return;

    opened({id: tab.windowId, tabs: [tab]});
    chrome.tabs.update(tab.id, {url: login.href});
}
