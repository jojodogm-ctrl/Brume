const originals = new WeakMap();
let level;

function apply(player) {
    if (level === 100) {
        if (originals.has(player)) player.volume = originals.get(player);
        originals.delete(player);
        return;
    }
    if (!originals.has(player)) originals.set(player, player.volume);
    player.volume = originals.get(player) * level / 100;
}

function adjust(value) {
    if (!Number.isInteger(value) || value < 0 || value > 100) return;
    level = value;
    document.querySelectorAll('audio,video').forEach(apply);
}

chrome.runtime.onMessage.addListener((value, sender, reply) => {
    adjust(value);
    reply(true);
});
chrome.runtime.sendMessage('level').then(value => {
    if (level === undefined) adjust(value);
});
for (const event of ['play', 'loadedmetadata']) {
    document.addEventListener(event, e => {
        if (level !== undefined && e.target instanceof HTMLMediaElement && !originals.has(e.target)) apply(e.target);
    }, true);
}
