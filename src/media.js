(() => {
    if (window !== window.top || !window.chrome?.webview) return;
    const bridge = window.chrome.webview;
    const session = navigator.mediaSession;
    const youtube = /(^|\.)youtube\.com$/.test(location.hostname);
    const music = location.hostname === 'music.youtube.com';
    const videoSite = youtube && !music;
    const spotify = location.hostname === 'open.spotify.com';
    const deezer = /(^|\.)deezer\.com$/.test(location.hostname);
    const queueSite = music || spotify || deezer;
    const musicSite = queueSite ||
        /(^|\.)(soundcloud\.com|bandcamp\.com|tidal\.com|qobuz\.com|music\.apple\.com)$/.test(location.hostname) ||
        /^music\.amazon\.(com|ca|fr|de|es|it|co\.uk|co\.jp|com\.au|com\.br|in)$/.test(location.hostname);
    const actions = new Map();
    let player, nativeAudio = false, watching = false, timer, last = '';
    let audibleSince = 0, remote = false;
    let cover, artworkKey = '', requested = '', hasArtwork = false;
    let revision = 0, pendingLevel, levelUntil = 0;
    let tracks = [], queueVersion = 0, sentQueue = -1, songId = '', songCover, queueReady = false;
    let playingIndex = -1, playlist = '', lastList;
    let position, timeline = 0, trackKey = '', seekRevision = 0, pendingSeek;

    function currentTrack() {
        const meta = session?.metadata;
        return [songId,meta?.title || document.title,meta?.artist,player?.currentSrc].join('\n');
    }

    function stalePosition(time, length) {
        return pendingSeek && performance.now()<pendingSeek.until && length===pendingSeek.length &&
            (time===pendingSeek.reported || Math.abs(time-pendingSeek.from)<3) && Math.abs(time-pendingSeek.time)>2;
    }

    if (session) {
        const register = session.setActionHandler.bind(session);
        session.setActionHandler = (name, action) => {
            register(name, action);
            if (action) actions.set(name, action);
            else actions.delete(name);
        };
        if (session.setPositionState) {
            const update = session.setPositionState.bind(session);
            session.setPositionState = state => {
                update(state);
                if (stalePosition(state?.position ?? 0,state?.duration) && currentTrack()===trackKey) return;
                position = state?.duration ? {...state, at:performance.now()} : null;
            };
        }
    }

    function button(command) {
        const next = command === 'nexttrack';
        const toggle = command === 'toggle';
        let selector;
        if (spotify) selector = '[data-testid="control-button-' +
            (toggle ? 'playpause' : next ? 'skip-forward' : 'skip-back') + '"]';
        else if (deezer) selector = ':is(.player-bottom, [data-testid="player"], [data-testid="player-controls"]) ' +
            (toggle ? ':is([data-testid="play_button"], [data-testid="pause_button"])' :
             next ? ':is([data-testid="next_track_button"], [data-testid="next_button"])' :
             ':is([data-testid="previous_track_button"], [data-testid="previous_button"])');
        else if (music) selector = 'ytmusic-player-bar ' +
            (toggle ? '#play-pause-button' : next ? '.next-button' : '.previous-button');
        else if (youtube) selector = '#movie_player ' +
            (toggle ? '.ytp-play-button' : next ? '.ytp-next-button' : '.ytp-prev-button');
        const node = selector && document.querySelector(selector);
        return node && !node.disabled && node.getAttribute('aria-disabled') !== 'true' ? node : null;
    }

    function volumeControl() {
        if (spotify || deezer) return document.querySelector('[data-testid="volume-bar"] input[type="range"], ' +
            '[data-testid="volume"] input[type="range"], .player-volume input[type="range"]');
    }

    function youtubePlayer() {
        if (!youtube) return null;
        if (music) return document.querySelector('ytmusic-player .html5-video-player') || document.querySelector('#movie_player');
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

    function songText(text) {
        if (typeof text === 'string') return text;
        return text?.simpleText || text?.runs?.map(run => run.text).join('') || '';
    }

    function syncQueue(next, current, key, name, ready) {
        if (queueReady !== ready || key !== songId || current !== playingIndex || name !== playlist ||
            next.length !== tracks.length || next.some((item,i) => {
                const old = tracks[i];
                return item.index !== old.index || item.id !== old.id || item.title !== old.title || item.artist !== old.artist;
            })) ++queueVersion;
        queueReady = ready;
        playingIndex = current;
        songId = key;
        playlist = name;
        tracks = next;
    }

    function queueToggle() {
        if (!spotify && !deezer) return null;
        const node = document.querySelector(spotify ?
            '[data-testid="control-button-queue"], [data-testid="queue-button"], button[aria-controls="queue"]' :
            '[data-testid="queue_button"], [data-testid="queue-button"], .player-options .queue');
        return node?.matches(':disabled, [aria-pressed="true"], [aria-expanded="true"]') ? null : node;
    }

    function trackId(node) {
        const path = node?.querySelector('a[href*="/track/"]')?.getAttribute('href');
        return path?.match(/\/track\/([^/?#]+)/)?.[1] || node?.getAttribute('data-track-id') || '';
    }

    function serviceQueue() {
        const bar = document.querySelector('[data-testid="now-playing-widget"], [data-testid="now-playing-bar"], ' +
            '[data-testid="player"], .player-bottom, .player-track');
        const id = trackId(bar);
        const explicit = document.querySelector('[data-testid="queue-panel"], [data-testid="queue-list"], ' +
            '[data-testid="player-queue"], .queue-list, .player-queue, #queue, [data-testid="queue"]:not(button), ' +
            ':is(section, aside, [role="region"]):is([aria-label="Queue"], [aria-label^="File d"])');
        const list = explicit || document.querySelector('[data-testid="playlist-tracklist"], ' +
            '[data-testid="tracklist"], [data-testid="track-list"], [role="grid"], .datagrid');
        const provider = spotify ? 'Spotify' : 'Deezer';
        const text = (node,selector) => node?.querySelector(selector)?.textContent.trim() || '';
        const name = text(bar,'a[href*="/playlist/"]') ||
            text(list,'[data-testid="playlist-title"], a[href*="/playlist/"], .playlist-title') ||
            (!explicit && text(document,'main h1, [data-testid="entityTitle"] h1, h1')) || provider;
        let next = [];
        let active = -1;
        const rowSelector = '[data-testid="tracklist-row"], [data-testid="track-list-item"], ' +
            '[data-testid="queue-item"], [data-testid="track"], [data-testid="listRow"], [data-encore-id="listRow"], ' +
            '[role="row"], .datagrid-row';
        for (const row of list?.querySelectorAll(rowSelector) || []) {
            if (row.getAttribute('aria-disabled')==='true' || row.querySelector(rowSelector)) continue;
            const title = text(row,'a[href*="/track/"], [data-testid="track-title"], [data-testid="item-title"], ' +
                '[data-testid="track_title"], [data-encore-id="listRowTitle"], .track-title, .song-title');
            if (!title) continue;
            const artist = text(row,'a[href*="/artist/"], [data-testid="artist-name"], [data-testid="track-artist"], .artist-name');
            if (row.matches('[aria-current="true"], [data-playing="true"], .is-playing, .is-current') ||
                row.querySelector('[data-testid="equaliser"], [data-testid="equalizer"], [data-testid="pause-button"]'))
                active = next.length;
            const ordinal = row.closest('[aria-rowindex], [aria-posinset], [data-index]');
            const index = ordinal?.getAttribute('aria-rowindex') ?? ordinal?.getAttribute('aria-posinset') ??
                ordinal?.getAttribute('data-index');
            next.push({index:index==null ? -1 : Number(index),id:trackId(row),row,
                title:title.slice(0,100),artist:artist.slice(0,60)});
        }
        const numbered = next.length && next.every((track,i)=>Number.isInteger(track.index) &&
            track.index>=0 && (!i || track.index>next[i-1].index));
        if (numbered) {
            const selected = next[active];
            if (list===lastList && name===playlist && tracks.length && tracks[0].index>=0) {
                const earlier = tracks.filter(t=>t.index<next[0].index);
                const later = tracks.filter(t=>t.index>next.at(-1).index);
                const retain = t=>t.row ? {...t,row:null} : t;
                next = [...earlier.map(retain), ...next, ...later.map(retain)];
                active = next.indexOf(selected);
            }
        } else {
            next.forEach((track,i)=>track.index=i);
        }
        lastList = numbered ? list : null;
        if (active<0 && id) active = next.findIndex(track=>track.id===id);
        if (active<0 && !id && session?.metadata) active = next.findIndex(track=>
            track.title===session.metadata.title && (!track.artist || session.metadata.artist?.includes(track.artist)));
        if (!explicit && active<0) next.length = 0;
        songCover = bar?.querySelector('img')?.src || next[active]?.row?.querySelector('img')?.src;
        syncQueue(next,active,id || next[active]?.id || '',name.slice(0,160),true);
        return list;
    }

    function listScroller(list) {
        for (let node=tracks.find(t=>t.row)?.row.parentElement || list; node; node=node.parentElement) {
            if (node.scrollHeight>node.clientHeight && /auto|scroll/.test(getComputedStyle(node).overflowY)) return node;
        }
        return list;
    }

    function playServiceTrack(list, track, retry=true) {
        if (!track.row?.isConnected) {
            const visible = tracks.find(t=>t.row?.isConnected);
            if (!retry || !visible) return;
            const scroll = listScroller(list);
            const height = visible.row.getBoundingClientRect().height;
            scroll.scrollTop += height*(track.index-visible.index);
            scroll.dispatchEvent(new Event('scroll'));
            setTimeout(()=>{
                if (!watching || readQueue()!==list) return;
                const current = tracks.find(t=>t.index===track.index);
                if (current && current.id===track.id && current.title===track.title && current.artist===track.artist)
                    playServiceTrack(list,current,false);
            },320);
            return;
        }
        const play = track.row.querySelector('[data-testid="play-button"], [data-testid="play_button"], ' +
            'button[data-testid="play"], button[aria-label^="Play "], button[aria-label^="Lire "], ' +
            'button[aria-label^="\u00c9couter "], .play-button');
        if (play) play.click();
        else track.row.dispatchEvent(new MouseEvent('dblclick',{bubbles:true,cancelable:true,view:window}));
        setTimeout(refresh,220);
    }

    function musicRows(queue) {
        const contents = queue.querySelector('#contents') || queue;
        return [...contents.querySelectorAll('ytmusic-player-queue-item')].filter(row =>
            !row.closest('#automix-contents, #autoplay-contents') && !row.matches('[hidden], [aria-hidden="true"]'));
    }

    function readQueue() {
        if (!music) return serviceQueue();
        const queue = document.querySelector('ytmusic-player-queue#queue') ||
            document.querySelector('ytmusic-player-queue');
        const params = new URL(location.href).searchParams;
        let id = params.get('v');
        let items = [];
        try {
            id = youtubePlayer()?.getVideoData?.()?.video_id || id;
        } catch {}
        try {
            for (const entry of queue?.queue?.getItems?.() || []) {
                if (entry?.automixPreviewVideoRenderer) break;
                const item = entry?.playlistPanelVideoWrapperRenderer?.primaryRenderer || entry;
                items.push(item?.playlistPanelVideoRenderer);
            }
        } catch { items = []; }
        let current = items.findIndex(item => item?.selected);
        if (current < 0 && id) current = items.findIndex(item => item?.videoId === id);
        let rows;
        if (current < 0 && queue) {
            rows = musicRows(queue);
            items = rows.map(row => row.data);
            current = rows.findIndex(row => row.hasAttribute('selected') ||
                ['playing','paused'].includes(row.getAttribute('play-button-state')) ||
                row.getAttribute('aria-current') === 'true');
            if (current < 0 && id) current = items.findIndex(item => item?.videoId === id);
        }
        const selected = items[current];
        const next = [];
        let active = -1;
        if (current >= 0) {
            const list = selected?.navigationEndpoint?.watchEndpoint?.playlistId ||
                (params.get('v')===id && params.get('list'));
            const seen = new Map();
            for (let index=0; index<items.length; ++index) {
                const row = rows?.[index];
                const item = items[index];
                if (row?.hasAttribute('disabled') || item?.isPlayable === false) continue;
                const endpoint = item?.navigationEndpoint?.watchEndpoint;
                if (list && endpoint?.playlistId && endpoint.playlistId !== list) continue;
                const title = songText(item?.title) || row?.querySelector('.song-title, #song-title')?.textContent.trim();
                if (!title) continue;
                const video = item?.videoId || endpoint?.videoId || row?.getAttribute('video-id') ||
                    row?.querySelector('a[href*="watch?v="]')?.getAttribute('href')?.match(/[?&]v=([^&#]+)/)?.[1];
                const entry = item?.playlistSetVideoId || endpoint?.playlistSetVideoId || video;
                if (entry && seen.has(entry)) {
                    if (index === current) active = seen.get(entry);
                    continue;
                }
                if (entry) seen.set(entry,next.length);
                const artist = songText(item?.shortBylineText) || row?.querySelector('.byline, #byline')?.textContent.trim() || '';
                if (index === current) active = next.length;
                next.push({index, id:video, row, title:title.slice(0,100), artist:artist.slice(0,60)});
            }
        }
        const key = selected?.videoId || id || '';
        const title = queue?.querySelector('ytmusic-queue-header-renderer .title, #playlist-title, .playlist-title, ' +
            'ytmusic-queue-header-renderer a[href*="list="], #header a[href*="list="]')?.textContent.trim() ||
            songText(queue?.data?.playlistPanelRenderer?.title) || songText(queue?.data?.title) ||
            document.querySelector('ytmusic-player-bar a[href*="playlist?list="]')?.textContent.trim();
        syncQueue(next,active,key,(title || 'YouTube Music').slice(0,160),current >= 0);
        songCover = selected?.thumbnail?.thumbnails?.at(-1)?.url;
        return queue;
    }

    function extendQueue(version, earlier) {
        const queue = readQueue();
        if (!queue || version !== queueVersion || !queueReady) return refresh();
        if (!music) {
            const scroll = listScroller(queue);
            scroll.scrollTop += (earlier ? -1 : 1)*Math.max(1,scroll.clientHeight*.85);
            scroll.dispatchEvent(new Event('scroll'));
            setTimeout(refresh,220);
            return;
        }
        const contents = queue.querySelector('#contents') || queue;
        const end = contents.querySelector('ytmusic-continuation-item-renderer, #continuations') ||
            contents.querySelector('ytmusic-player-queue-item:last-of-type');
        const containers = new Set([contents, queue]);
        for (let node=end?.parentElement; node && node!==queue; node=node.parentElement)
            if (node.scrollHeight>node.clientHeight) containers.add(node);
        for (const node of containers) {
            if (!node) continue;
            node.scrollTop = earlier ? 0 : node.scrollHeight;
            node.dispatchEvent(new Event('scroll'));
        }
        setTimeout(() => { if (watching && version === queueVersion) refresh(); }, 180);
    }

    function playQueued(version, index) {
        const queue = readQueue();
        const track = tracks[index];
        if (!queue || version !== queueVersion || !track) return refresh();
        if (!music) return playServiceTrack(queue,track);
        const click = () => {
            const row = track.row || musicRows(queue)[track.index];
            if (!row?.isConnected || (track.id && row.data?.videoId && track.id !== row.data.videoId)) return;
            const play = row.querySelector('#play-button, ytmusic-play-button-renderer, .play-button') ||
                row.querySelector('.song-title, #song-title');
            (play || row).click();
        };
        let dispatched = false;
        if (!track.row && typeof queue.dispatch === 'function') {
            try {
                queue.dispatch({type:'SET_INDEX',payload:track.index});
                dispatched = true;
            } catch {}
        }
        if (!dispatched) click();
        setTimeout(() => {
            readQueue();
            if (dispatched && version === queueVersion) click();
            if (track.id && songId === track.id) {
                if (player?.paused) player.play().catch(() => bridge.postMessage('media:blocked'));
                else if (!player && session?.playbackState === 'paused') button('toggle')?.click();
            }
            refresh();
        }, 350);
    }

    function sendArtwork(image) {
        const width = image.naturalWidth, height = image.naturalHeight;
        if (!width || !height) return false;
        try {
            const canvas = new OffscreenCanvas(videoSite ? 128 : 96, videoSite ? 72 : 96);
            const ctx = canvas.getContext('2d', {willReadFrequently:true});
            const scale = Math.max(canvas.width / width, canvas.height / height);
            const w = canvas.width / scale, h = canvas.height / scale;
            ctx.drawImage(image, (width-w)/2, (height-h)/2, w, h, 0, 0, canvas.width, canvas.height);
            const pixels = new Uint8Array(ctx.getImageData(0, 0, canvas.width, canvas.height).data.buffer);
            const data = pixels.toBase64 ? pixels.toBase64() : btoa(String.fromCharCode(...pixels));
            bridge.postMessage((videoSite ? 'artwork:' : 'artwork:album:') + data);
            return true;
        } catch {
            return false;
        }
    }

    function updateArtwork(meta) {
        if (!watching) return;
        const video = youtube && (songId || new URLSearchParams(location.search).get('v') ||
            location.pathname.match(/^\/(?:shorts|embed|live)\/([^/]+)/)?.[1]);
        const key = videoSite && video ? video :
            [songId,meta?.title || document.title,meta?.artist,meta?.album].join('\n');
        if (key !== artworkKey) {
            artworkKey = key;
            requested = null;
            hasArtwork = false;
            cover = null;
        }
        if (hasArtwork || cover) return;
        const bar = music && document.querySelector(
            'ytmusic-player-bar img.image, ytmusic-player-bar .image img, ytmusic-player-bar .thumbnail img');
        const art = meta?.artwork?.find(a => parseInt(a.sizes) >= 128) || meta?.artwork?.[0];
        const thumbnail = /^[\w-]{11}$/.test(video || '') && 'https://i.ytimg.com/vi/' + video + '/mqdefault.jpg';
        const urls = videoSite ? [thumbnail,art?.src,player?.poster] :
            [songCover,bar?.currentSrc || bar?.src,art?.src,thumbnail];
        const allowed = /^https:\/\/(?:i\d?\.ytimg\.com|lh\d+\.googleusercontent\.com|i\.scdn\.co|image-cdn-ak\.spotifycdn\.com|[\w.-]+\.(?:dzcdn\.net|sndcdn\.com|mzstatic\.com|bcbits\.com|tidal\.com|qobuz\.com)|m\.media-amazon\.com)\//;
        const candidates = [...new Set(urls.filter(url => url &&
            (allowed.test(url) || url.startsWith(location.origin + '/'))))];
        const sources = candidates.join('\n');
        if (sources === requested) return;
        requested = sources;
        const load = () => {
            cover = null;
            if (!candidates.length) return bridge.postMessage('artwork:clear');
            const image = new Image();
            cover = image;
            image.crossOrigin = 'anonymous';
            image.referrerPolicy = 'no-referrer';
            image.onload = () => {
                if (image !== cover || !watching) return;
                cover = null;
                hasArtwork = sendArtwork(image);
                if (!hasArtwork) load();
            };
            image.onerror = () => { if (image === cover && watching) load(); };
            image.src = candidates.shift();
        };
        if (candidates.length) bridge.postMessage('artwork:loading');
        load();
    }

    function playback() {
        if (player && Number.isFinite(player.duration) && player.duration>0 &&
            (player.seekable.length || !position || !actions.has('seekto'))) {
            return {length:player.duration, current:player.currentTime,
                seekable:!!player.seekable.length || actions.has('seekto')};
        }
        if (position && Number.isFinite(position.duration) && actions.has('seekto')) {
            const reported = position.position ?? 0;
            const elapsed = session.playbackState==='playing' ? (performance.now()-position.at)/1000 : 0;
            return {length:position.duration,reported,current:reported+elapsed*(position.playbackRate || 1),seekable:true};
        }
        return {length:0,current:0,seekable:false};
    }

    function seek(version, value, serial) {
        const state = playback();
        if (timeline!==version || !state.seekable || !Number.isInteger(value) || value<0 || value>1000 ||
            !Number.isInteger(serial)) return;
        const seekTime = state.length*value/1000;
        seekRevision = serial;
        try {
            if (player?.seekable.length) player.currentTime = seekTime;
            else actions.get('seekto')({action:'seekto',seekTime,fastSeek:false});
            const now = performance.now();
            pendingSeek = {time:seekTime, from:state.current, reported:state.reported, length:state.length, until:now+1500};
            if (position || !player?.seekable.length)
                position = {...position,duration:state.length,position:seekTime,at:now};
        } catch { pendingSeek = null; }
        refresh();
    }

    function refresh(started) {
        clearTimeout(timer);
        const meta = session?.metadata;
        const track = meta?.title && (meta.artist || meta.album);
        const controls = actions.has('nexttrack') || actions.has('previoustrack') ||
            (actions.has('play') && actions.has('pause'));
        const sustained = nativeAudio && performance.now()-audibleSince >= 1000;
        const main = youtubePlayer()?.querySelector('video.html5-main-video');
        if (videoSite) {
            player = main && !main.ended && (!main.paused || (player === main && main.readyState)) &&
                !main.closest('ytd-video-preview, #inline-preview-player, ytd-moving-thumbnail-renderer') ? main : null;
        } else {
            const eligible = item => {
                if (!item?.isConnected || item.ended) return false;
                if (item !== main && item.localName !== 'audio') return false;
                if (item.duration > 0 && item.duration < 10) return false;
                if (!musicSite && !(track && (controls || item.controls)) &&
                    !document.querySelector('meta[property="og:type"][content^="music."], [itemtype$="/MusicRecording"]'))
                    return false;
                if (item === player) return !item.paused || item.readyState;
                return !item.paused && !item.muted && item.volume > 0 && (musicSite || sustained);
            };
            const previous = player;
            player = [main, started, previous].find(item => eligible(item) && !item.paused) ||
                [...document.querySelectorAll('audio')].find(item => eligible(item) && !item.paused) ||
                (eligible(previous) ? previous : null);
            if (!player && !musicSite && sustained) {
                player = [...document.querySelectorAll('video')].find(item =>
                    !item.paused && !item.ended && !item.loop && !item.muted && item.volume>0 &&
                    item.duration>=30 && (item.controls || (track && controls)));
            }
            const sessionPlayer = musicSite || (track && controls && !document.querySelector('video,audio'));
            remote = !player && !!meta?.title && sessionPlayer &&
                ((remote && session.playbackState !== 'none') ||
                 (session.playbackState === 'playing' && (musicSite ? nativeAudio : sustained)) ||
                 (session.playbackState === 'none' && controls && sustained));
        }
        if (!player && !remote) {
            pendingSeek = null;
            if (last) bridge.postMessage('media:end');
            last = requested = artworkKey = '';
            hasArtwork = false;
            cover = null;
            lastList = null;
            tracks = [];
            sentQueue = -1;
            pendingLevel = undefined;
            if (nativeAudio && !videoSite && (musicSite || !sustained || controls || document.querySelector('audio,video')))
                timer = setTimeout(refresh, 1000);
            return;
        }
        const paused = player ? player.paused : session.playbackState === 'paused';
        const slider = volumeControl();
        const volume = slider ? slider.valueAsNumber / (Number(slider.max) || 1) :
            player ? (player.muted ? 0 : player.volume) : -1;
        let {current,length,seekable} = playback();
        const level = Math.round(volume * 100);
        if (level === pendingLevel || performance.now() >= levelUntil) pendingLevel = undefined;
        if (queueSite && (watching || !last)) readQueue();
        const key = currentTrack();
        if (key !== trackKey) {
            trackKey = key;
            ++timeline;
            pendingSeek = null;
        }
        if (pendingSeek) {
            if (performance.now()>=pendingSeek.until || length!==pendingSeek.length) pendingSeek = null;
            else if (stalePosition(current,length)) current = pendingSeek.time;
        }
        const queue = queueSite && watching && sentQueue !== queueVersion ?
            tracks.map(({title,artist}) => ({title,artist})) : undefined;
        const state = JSON.stringify({
            title: (meta?.title || document.title).slice(0,160),
            artist: (meta?.artist || location.hostname).slice(0,100),
            paused, volume: pendingLevel ?? level, revision, music:queueSite, queue, queueVersion, queueReady,
            openQueue:!tracks.length && !!queueToggle(),
            playingIndex, playlist,
            audioOnly:musicSite || player?.localName==='audio',
            previewOnly:!youtube && !musicSite && player?.localName==='video',
            previous: !!button('previoustrack') || actions.has('previoustrack'),
            next: !!button('nexttrack') || actions.has('nexttrack'),
            seekable, timeline, seekRevision, duration: Math.round(length),
            progress: length>0 ? Math.max(0,Math.min(1000,Math.round(1000*current/length))) : -1
        });
        if (state !== last) {
            bridge.postMessage('media:' + state);
            if (queue) sentQueue = queueVersion;
        }
        last = state;
        updateArtwork(meta);
        if (pendingLevel !== undefined) timer = setTimeout(refresh, 100);
        else if (pendingSeek) timer = setTimeout(refresh, 300);
        else if (!paused || remote || (queueSite && watching)) timer = setTimeout(refresh, 1000);
    }

    bridge.addEventListener('message', event => {
        if (typeof event.data !== 'string' || !event.data.startsWith('brume:media:')) return;
        const command = event.data.slice(12);
        if (command === 'watch' || command === 'hide') {
            watching = command === 'watch';
            if (cover) {
                cover = null;
                requested = '';
            }
            sentQueue = -1;
            if (watching) refresh();
            else {
                lastList = null;
                tracks = [];
            }
            return;
        }
        if (command === 'audible' || command === 'silent') {
            if (!nativeAudio && command === 'audible') audibleSince = performance.now();
            nativeAudio = command === 'audible';
            refresh();
            return;
        }
        if (command==='openqueue' && watching && !tracks.length) {
            queueToggle()?.click();
            return setTimeout(refresh,250);
        } else if ((command.startsWith('more:') || command.startsWith('earlier:')) && queueSite && watching) {
            return extendQueue(Number(command.split(':')[1]),command.startsWith('earlier:'));
        } else if (command.startsWith('seek:')) {
            const [,version,value,serial] = command.split(':').map(Number);
            return seek(version,value,serial);
        } else if (command.startsWith('queue:') && queueSite && watching) {
            const [,version,index] = command.split(':').map(Number);
            playQueued(version, index);
        } else if (command.startsWith('fade:')) {
            const level = Number(command.slice(5));
            if (player && !player.muted && !volumeControl() && level>=0 && level<=100)
                player.volume = level/100;
            return;
        } else if (command.startsWith('volume:')) {
            const [,level,serial] = command.split(':').map(Number);
            if (!Number.isInteger(level) || level < 0 || level > 100 || !Number.isInteger(serial)) return;
            revision = serial;
            pendingLevel = level;
            levelUntil = performance.now()+450;
            setVolume(level);
            return refresh();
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

    function navigated() {
        if (!musicSite && !nativeAudio) {
            player = null;
            remote = false;
        }
        refresh();
    }

    if (videoSite) document.addEventListener('yt-navigate-finish', refresh);
    window.addEventListener('popstate', navigated);
    window.navigation?.addEventListener('currententrychange', navigated);

    for (const event of ['seeking','seeked']) {
        document.addEventListener(event, e => {
            if (!player || e.target !== player) return;
            if (event === 'seeked') pendingSeek = null;
            if (position) position = {...position,position:player.currentTime,at:performance.now()};
            refresh();
        },true);
    }
    for (const event of ['playing','pause','ended','emptied','volumechange','durationchange']) {
        document.addEventListener(event, e => {
            if (!(e.target instanceof HTMLMediaElement)) return;
            if (videoSite) {
                if (e.target === player || youtubePlayer()?.contains(e.target)) refresh();
                return;
            }
            if (event === 'emptied' && player === e.target) player = null;
            if (event === 'playing') refresh(e.target);
            else if (player || remote || nativeAudio) refresh();
        }, true);
    }
})();
