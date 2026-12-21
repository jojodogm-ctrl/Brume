(() => {
    const devices = navigator.mediaDevices;
    const bridge = window.chrome?.webview;
    if (window !== window.top || !isSecureContext || !/^https?:$/.test(location.protocol) ||
        !devices?.getUserMedia || !bridge) return;

    const original = devices.getUserMedia;
    const capture = original.bind(devices);
    const enumerate = devices.enumerateDevices.bind(devices);
    let pending;
    function choose(change = false) {
        if (pending) return pending;
        const request = (change ? 'microphone:change:' : 'microphone:') + crypto.randomUUID();
        pending = new Promise((resolve, reject) => {
            const finish = name => {
                clearTimeout(timer);
                bridge.removeEventListener('message', receive);
                window.removeEventListener('pagehide', cancel);
                if (name === undefined) reject(new DOMException('Microphone access denied', 'NotAllowedError'));
                else resolve(name);
            };
            const cancel = () => finish();
            const receive = event => {
                if (typeof event.data !== 'string' || !event.data.startsWith(request + ':')) return;
                const result = event.data.slice(request.length + 1);
                finish(result.startsWith('allow:') ? result.slice(6) : undefined);
            };
            const timer = setTimeout(cancel, 120000);
            window.addEventListener('pagehide', cancel);
            bridge.addEventListener('message', receive);
            bridge.postMessage(request);
        }).finally(() => { pending = undefined; });
        return pending;
    }

    async function deviceId(name) {
        const inputs = (await enumerate()).filter(d => d.kind === 'audioinput' && d.deviceId &&
            d.deviceId !== 'default' && d.deviceId !== 'communications');
        const matches = inputs.filter(d => d.label === name || d.label.replace(/ \([a-f\d]{4}:[a-f\d]{4}\)$/i, '') === name);
        if (matches.length === 1) return matches[0].deviceId;
    }

    const api = Object.hasOwn(devices, 'getUserMedia') ? devices : Object.getPrototypeOf(devices);
    api.getUserMedia = async function (constraints) {
        if (this !== devices) return original.call(this, constraints);
        const audio = constraints?.audio;
        if (!audio || (audio !== true && typeof audio !== 'object')) return capture(constraints);
        if (document.permissionsPolicy?.allowsFeature('microphone') === false ||
            document.featurePolicy?.allowsFeature('microphone') === false) return capture(constraints);
        const permission = await navigator.permissions.query({name: 'microphone'});
        if (permission.state === 'denied') throw new DOMException('Microphone access denied', 'NotAllowedError');
        let name = await choose();
        const requested = audio.deviceId?.exact ?? audio.deviceId?.ideal ?? audio.deviceId;
        if (!name || (requested && requested !== 'default') || audio.groupId) return capture(constraints);
        let id = await deviceId(name);
        if (!id) {
            name = await choose(true);
            if (!name) return capture(constraints);
            id = await deviceId(name);
            if (!id) throw new DOMException('Microphone unavailable', 'NotFoundError');
        }
        return capture({...constraints, audio: {...audio, deviceId: {exact: id}}});
    };
})();
