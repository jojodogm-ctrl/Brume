(() => {
    if (window !== window.top || !window.chrome?.webview) return;
    const bridge = window.chrome.webview;
    const session = navigator.mediaSession;
    const youtube = /(^|\.)youtube\.com$/.test(location.hostname);
    const music = location.hostname === 'music.youtube.com';
    const videoSite = youtube && !music;
    const spotify = location.hostname === 'open.spotify.com';
    const actions = new Map();
    let player, nativeAudio = false, watching = false, timer, last = '', previousImage = '';
    let cover, canvas, lastFrame = 0;
    let revision = 0, pendingLevel, levelUntil = 0;
    let tracks = [], queueVersion = 0;

    if (session) {
        const register = session.setActionHandler.bind(session);
        session.setActionHandler = (name, action) => {
            register(name, action);
            if (action) actions.set(name, action);
            else actions.delete(name);
        };
    }

    function button(command) {
        const next = command === 'nexttrack';
        const toggle = command === 'toggle';
        let selector;
        if (spotify) selector = '[data-testid="control-button-' +
            (toggle ? 'playpause' : next ? 'skip-forward' : 'skip-back') + '"]';
        else if (music) selector = 'ytmusic-player-bar ' +
            (toggle ? '#play-pause-button' : next ? '.next-button' : '.previous-button');
        else if (youtube) selector = '#movie_player ' +
            (toggle ? '.ytp-play-button' : next ? '.ytp-next-button' : '.ytp-prev-button');
        const node = selector && document.querySelector(selector);
        return node && !node.disabled && node.getAttribute('aria-disabled') !== 'true' ? node : null;
    }

    function volumeControl() {
        return spotify && document.querySelector('[data-testid="volume-bar"] input[type="range"]');
    }

    function youtubePlayer() {
        if (!youtube) return null;
        if (music) return document.querySelector('#movie_player, ytmusic-player .html5-video-player');
        const path = location.pathname;
        if (/^\/shorts\/[^/]+/.test(path))
            return document.querySelector('ytd-reel-video-renderer[is-active] .html5-video-player') ||
                document.querySelector('#shorts-player');
        if (!(path === '/watch' && new URLSearchParams(location.search).get('v')) &&
            !/^\/(live|embed)\/[^/]+/.test(path)) return null;
        return document.querySelector('#movie_player');
    }

    function setVolume(level) {
        const slider = volumeControl();
        if (slider) {
            const set = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set;
            set.call(slider, level * (Number(slider.max) || 1) / 100);
            slider.dispatchEvent(new Event('input',{bubbles:true}));
            slider.dispatchEvent(new Event('change',{bubbles:true}));
            return;
        }
        const controller = youtubePlayer();
        if (player && controller?.contains(player) && typeof controller.setVolume === 'function') {
            try {
                if (level) {
                    if (player.muted) controller.unMute();
                    controller.setVolume(level);
                } else controller.mute();
                return;
            } catch {}
        }
        if (player) {
            player.volume = level / 100;
            player.muted = level === 0;
        }
    }

    function upcoming() {
        const queue = document.querySelector('ytmusic-player-queue');
        if (!queue) return [];
        const rows = [...queue.querySelectorAll('ytmusic-player-queue-item')];
        let current = rows.findIndex(row => row.hasAttribute('selected') ||
            row.getAttribute('play-button-state') === 'playing' || row.getAttribute('aria-current') === 'true');
        if (current < 0) {
            const id = new URL(location.href).searchParams.get('v');
            if (id) current = rows.findIndex(row => row.data?.videoId === id);
        }
        if (current < 0) return [];
        const result = [];
        for (let i=current+1; i<rows.length && result.length<6; ++i) {
            const row = rows[i];
            const title = row.querySelector('.song-title, #song-title')?.textContent.trim();
            if (!title || row.hasAttribute('disabled')) continue;
            const artist = row.querySelector('.byline, #byline')?.textContent.trim() || '';
            result.push({row, title:title.slice(0,100), artist:artist.slice(0,60)});
        }
        return result;
    }

    function readQueue() {
        const next = upcoming();
        if (next.length !== tracks.length || next.some((item,i) => item.row !== tracks[i].row ||
                item.title !== tracks[i].title || item.artist !== tracks[i].artist)) ++queueVersion;
        tracks = next;
        return tracks.map(({title,artist}) => ({title,artist}));
    }

    function draw(source, width, height) {
        if (!width || !height) return false;
        canvas ??= document.createElement('canvas');
        canvas.width = 128;
        canvas.height = 72;
        const ctx = canvas.getContext('2d', {willReadFrequently:true});
        const scale = Math.max(128 / width, 72 / height);
        const w = 128 / scale, h = 72 / scale;
        try {
            ctx.drawImage(source, (width-w)/2, (height-h)/2, w, h, 0, 0, 128, 72);
            const pixels = new Uint8Array(ctx.getImageData(0, 0, 128, 72).data.buffer);
            const data = pixels.toBase64 ? pixels.toBase64() : btoa(String.fromCharCode(...pixels));
            bridge.postMessage('frame:' + data);
            return true;
        } catch {
            return false;
        }
    }

    function preview(meta) {
        if (!watching || performance.now() - lastFrame < 950) return;
        lastFrame = performance.now();
        if (!spotify && !music && player?.videoWidth && !player.mediaKeys &&
            draw(player, player.videoWidth, player.videoHeight)) return;
        const art = meta?.artwork?.find(a => parseInt(a.sizes) >= 128) || meta?.artwork?.[0];
        let url = art?.src || player?.poster || '';
        if (!url && youtube) {
            const video = new URL(location.href).searchParams.get('v');
            if (/^[\w-]{11}$/.test(video || '')) url = 'https://i.ytimg.com/vi/' + video + '/mqdefault.jpg';
        }
        if (!url || url === previousImage) return;
        previousImage = url;
        if (!/^https:\/\/(?:i\d?\.ytimg\.com|lh\d+\.googleusercontent\.com|i\.scdn\.co|image-cdn-ak\.spotifycdn\.com)\//.test(url)) return;
        const image = new Image();
        cover = image;
        image.crossOrigin = 'anonymous';
        image.referrerPolicy = 'no-referrer';
        image.onload = () => {
            if (image === cover && watching) draw(image, image.naturalWidth, image.naturalHeight);
        };
        image.src = url;
    }

    function refresh() {
        clearTimeout(timer);
        const main = youtubePlayer()?.querySelector('video.html5-main-video');
        if (videoSite) {
            player = main && !main.ended && (!main.paused || (player === main && main.readyState)) &&
                !main.closest('ytd-video-preview, #inline-preview-player, ytd-moving-thumbnail-renderer') ? main : null;
        } else {
            if (main && !main.ended && !main.paused) player = main;
            if (!player?.isConnected || player.ended || player.paused) {
                player = [...document.querySelectorAll('video,audio')].find(p => !p.paused && !p.ended) ||
                    (player?.isConnected && !player.ended && player.readyState ? player : null);
            }
        }
        const meta = session?.metadata;
        const remote = !player && (spotify || music) && meta && session?.playbackState !== 'none';
        if (!player && !remote) {
            if (last) bridge.postMessage('media:end');
            last = previousImage = '';
            cover = null;
            tracks = [];
            pendingLevel = undefined;
            if (nativeAudio && (spotify || music)) timer = setTimeout(refresh, 1000);
            return;
        }
        const paused = player ? player.paused : session.playbackState !== 'playing';
        const slider = volumeControl();
        const volume = slider ? slider.valueAsNumber / (Number(slider.max) || 1) :
            player ? (player.muted ? 0 : player.volume) : -1;
        const current = player?.currentTime || 0, length = player?.duration || 0;
        const level = Math.round(volume * 100);
        if (level === pendingLevel || performance.now() >= levelUntil) pendingLevel = undefined;
        const queue = music && watching ? readQueue() : undefined;
        const state = JSON.stringify({
            title: (meta?.title || document.title).slice(0,160),
            artist: (meta?.artist || location.hostname).slice(0,100),
            paused, volume: pendingLevel ?? level, revision, queue, queueVersion,
            previous: !!button('previoustrack') || actions.has('previoustrack'),
            next: !!button('nexttrack') || actions.has('nexttrack'),
            progress: length > 0 && isFinite(length) ? Math.round(1000 * current / length) : -1
        });
        if (state !== last) bridge.postMessage('media:' + state);
        last = state;
        preview(meta);
        if (pendingLevel !== undefined) timer = setTimeout(refresh, 100);
        else if (!paused || remote || (music && watching)) timer = setTimeout(refresh, 1000);
    }

    bridge.addEventListener('message', event => {
        if (typeof event.data !== 'string' || !event.data.startsWith('brume:media:')) return;
        const command = event.data.slice(12);
        if (command === 'watch' || command === 'hide') {
            watching = command === 'watch';
            previousImage = '';
            lastFrame = -1000;
            if (watching) refresh();
            else tracks = [];
            return;
        }
        if (command === 'audible' || command === 'silent') {
            nativeAudio = command === 'audible';
            refresh();
            return;
        }
        if (command.startsWith('queue:') && music && watching) {
            const [,version,index] = command.split(':').map(Number);
            readQueue();
            if (version === queueVersion && tracks[index]) tracks[index].row.click();
        } else if (command.startsWith('volume:')) {
            const [,level,serial] = command.split(':').map(Number);
            if (!Number.isInteger(level) || level < 0 || level > 100 || !Number.isInteger(serial)) return;
            revision = serial;
            pendingLevel = level;
            levelUntil = performance.now() + 450;
            setVolume(level);
        } else if (command === 'toggle' || command === 'previoustrack' || command === 'nexttrack') {
            const node = button(command);
            const key = command === 'toggle' ?
                ((player ? player.paused : session?.playbackState === 'paused') ? 'play' : 'pause') : command;
            if (node) node.click();
            else if (actions.has(key)) actions.get(key)({action:key});
            else if (key === 'play') player?.play().catch(() => bridge.postMessage('media:blocked'));
            else if (key === 'pause') player?.pause();
        }
        clearTimeout(timer);
        timer = setTimeout(refresh, 75);
    });

    if (videoSite) {
        document.addEventListener('yt-navigate-finish', refresh);
        window.addEventListener('popstate', refresh);
        window.navigation?.addEventListener('currententrychange', refresh);
    }

    for (const event of ['playing','pause','ended','emptied','volumechange','durationchange']) {
        document.addEventListener(event, e => {
            if (!(e.target instanceof HTMLMediaElement)) return;
            if (videoSite) {
                if (e.target === player || youtubePlayer()?.contains(e.target)) refresh();
                return;
            }
            if (event === 'playing') player = e.target;
            if (player || (music && nativeAudio)) refresh();
        }, true);
    }
})();
