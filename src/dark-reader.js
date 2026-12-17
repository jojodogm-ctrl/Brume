let panelWindow;
chrome.runtime.onConnect.addListener(port => {
    if (!port.sender?.url?.startsWith(chrome.runtime.getURL('ui/popup/'))) return;
    const match = /^brume-window-(\d+)$/.exec(port.name);
    if (!match) return;
    panelWindow = {port, id: Number(match[1])};
    port.onDisconnect.addListener(() => {
        if (panelWindow?.port === port) panelWindow = undefined;
    });
});

async function getActiveTab() {
    if (panelWindow) {
        const [tab] = await queryTabs({windowId: panelWindow.id, active: true});
        if (tab) return tab;
    }
    return getDefaultActiveTab();
}
