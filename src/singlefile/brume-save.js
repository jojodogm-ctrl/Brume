const save = document.querySelector('button');
const status = document.querySelector('output');

save.onclick = async () => {
    save.disabled = true;
    status.textContent = 'Préparation de la page…';
    try {
        const [tab] = await chrome.tabs.query({currentWindow: true, active: true});
        if (!tab?.id || !/^https?:/.test(tab.url)) throw new Error('No page');
        const target = {tabId: tab.id};
        await chrome.scripting.executeScript({target, files: ['lib/single-file.js']});
        const [data] = await chrome.scripting.executeScript({target, func: async () => {
            const page = await singlefile.getPageData({
                removeScripts: true, removeHiddenElements: true, removeUnusedStyles: true,
                removeAudioSrc: true, removeVideoSrc: true, insertMetaCSP: true,
                insertSingleFileComment: true, compressHTML: true
            });
            return page.content;
        }});
        if (!data?.result) throw new Error('No content');
        const blob = new Blob([data.result], {type: 'text/html;charset=utf-8'});
        const link = document.createElement('a');
        link.href = URL.createObjectURL(blob);
        link.download = 'Page - ' + new URL(tab.url).hostname + '.html';
        link.click();
        setTimeout(() => URL.revokeObjectURL(link.href), 30000);
        status.textContent = 'Page préparée. Vérifie les téléchargements.';
    } catch {
        status.textContent = 'Enregistrement indisponible sur cette page. Recharge-la puis réessaie.';
    } finally {
        save.disabled = false;
    }
};
