const welcome = document.getElementById('welcome');
welcome.href += '&v=' + encodeURIComponent(chrome.runtime.getManifest().version);
const storage = chrome.storage.sync || chrome.storage.local;
storage.get('allowRemoteCheck').then(settings => {
    if (settings.allowRemoteCheck === true) location.replace('popup/popup.html');
});
