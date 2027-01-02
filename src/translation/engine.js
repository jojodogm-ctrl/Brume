import {BatchTranslator, TranslatorBacking} from './translator.js';

const host = window.chrome.webview;

class Models extends TranslatorBacking {
    async fetch(url, hash) {
        const cache = await caches.open('models');
        const cached = await cache.match(url);
        if (cached) {
            const data = await cached.arrayBuffer();
            const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', data));
            if (btoa(String.fromCharCode(...digest)) === this.hexToBase64(hash)) return data;
            await cache.delete(url);
        }
        const data = await super.fetch(url, hash);
        await cache.put(url, new Response(data)).catch(() => {});
        return data;
    }
}

const models = new Models({registryUrl: './models.json'});
models.onerror = () => host.postMessage('error');
const translator = new BatchTranslator({onerror: models.onerror}, models);

host.addEventListener('message', async ({data}) => {
    const [id, from, to, lines] = data;
    try {
        if (!Array.isArray(lines) || lines.length > 16) throw Error();
        const results = await Promise.all(lines.map(async text => {
            if (typeof text !== 'string' || text.length > 2048) throw Error();
            const {target} = await translator.translate({from, to, text});
            return target.text;
        }));
        host.postMessage(id + ':' + JSON.stringify(results));
    } catch {
        host.postMessage(id + ':error');
    }
});
host.postMessage('ready');
