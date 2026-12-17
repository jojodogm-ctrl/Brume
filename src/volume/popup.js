const slider = document.querySelector('input');
const buttons = document.querySelectorAll('button');

function display(value) {
    slider.value = value;
    document.querySelector('output').value = value + ' %';
    buttons.forEach(button => button.setAttribute('aria-pressed', Number(button.value) === value));
}

async function start() {
    const [tab] = await chrome.tabs.query({active: true, currentWindow: true});
    if (!tab) throw new Error('No current tab');
    const key = String(tab.id);
    const values = await chrome.storage.session.get(key);
    display(values[key] ?? 100);

    async function setLevel(value) {
        display(value);
        globalThis.brumePanelSize?.('volume ' + value);
        await chrome.storage.session.set({[key]: value});
        try {
            await chrome.tabs.sendMessage(tab.id, value);
        } catch {
            document.querySelector('p').textContent = 'Recharge la page ou ouvre un site web.';
        }
    }

    slider.disabled = false;
    slider.oninput = () => setLevel(slider.valueAsNumber);
    buttons.forEach(button => button.onclick = () => setLevel(Number(button.value)));
}

start().catch(() => {
    document.querySelector('main').hidden = true;
    document.querySelector('p').textContent = 'Ouvre une page web pour régler son volume.';
});
