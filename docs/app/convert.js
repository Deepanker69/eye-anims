// Browser side of "upload your own animation": decode a GIF / image / video into 128x64 frames.
//   EyeConvert.load(file, {fit})      -> {images:[ImageData], durations:[ms], kind}
//   EyeConvert.convert(loaded, opts)  -> {frames:[Uint8Array(1024)], delay}
(function (root) {
  const C = {};
  const A = root.EyeAnim;
  const W = 128, H = 64;
  const MAX_SOURCE_FRAMES = 600;

  function newCtx() {
    const c = document.createElement('canvas');
    c.width = W; c.height = H;
    return c.getContext('2d', { willReadFrequently: true });
  }

  function drawFit(ctx, src, sw, sh, fit) {
    ctx.fillStyle = '#000';
    ctx.fillRect(0, 0, W, H);
    if (fit === 'stretch') { ctx.drawImage(src, 0, 0, W, H); return; }
    const scale = fit === 'cover' ? Math.max(W / sw, H / sh) : Math.min(W / sw, H / sh);
    const dw = sw * scale, dh = sh * scale;
    ctx.imageSmoothingQuality = 'high';
    ctx.drawImage(src, (W - dw) / 2, (H - dh) / 2, dw, dh);
  }

  async function loadDecoder(file, fit, onProgress) {
    const dec = new ImageDecoder({ data: file.stream(), type: file.type });
    await dec.tracks.ready;
    const track = dec.tracks.selectedTrack;
    const n = Math.min(track.frameCount, MAX_SOURCE_FRAMES);
    const ctx = newCtx(), images = [], durations = [];
    for (let i = 0; i < n; i++) {
      const { image } = await dec.decode({ frameIndex: i });
      drawFit(ctx, image, image.displayWidth, image.displayHeight, fit);
      durations.push(image.duration ? image.duration / 1000 : 100);
      image.close();
      images.push(ctx.getImageData(0, 0, W, H));
      if (onProgress && i % 5 === 0) onProgress(i / n);
    }
    dec.close();
    return { images, durations, kind: n > 1 ? 'animated' : 'still' };
  }

  async function loadVideo(file, fit, onProgress) {
    const v = document.createElement('video');
    v.muted = true; v.playsInline = true; v.preload = 'auto';
    const url = URL.createObjectURL(file);
    try {
      v.src = url;
      await new Promise((res, rej) => { v.onloadeddata = res; v.onerror = () => rej(new Error('This video format is not supported by the browser')); });
      const dur = Math.min(v.duration || 1, 30);
      const n = Math.min(MAX_SOURCE_FRAMES, Math.max(1, Math.round(dur * 20)));
      const step = dur / n, ctx = newCtx(), images = [], durations = [];
      for (let i = 0; i < n; i++) {
        v.currentTime = Math.min(dur, (i + 0.5) * step);
        await new Promise(res => { v.onseeked = res; });
        drawFit(ctx, v, v.videoWidth, v.videoHeight, fit);
        images.push(ctx.getImageData(0, 0, W, H));
        durations.push(step * 1000);
        if (onProgress && i % 5 === 0) onProgress(i / n);
      }
      return { images, durations, kind: 'video' };
    } finally { URL.revokeObjectURL(url); }
  }

  C.load = async function (file, opts) {
    opts = opts || {};
    const fit = opts.fit || 'contain';
    if (file.type.startsWith('video/')) return loadVideo(file, fit, opts.onProgress);
    if ('ImageDecoder' in root && /^image\/(gif|webp|png|apng|jpeg|avif)$/.test(file.type)) {
      try { return await loadDecoder(file, fit, opts.onProgress); } catch (e) { /* fall through to a still image */ }
    }
    if (file.type === 'image/gif') throw new Error('Animated GIFs need Chrome or Edge');
    const bmp = await createImageBitmap(file);
    const ctx = newCtx();
    drawFit(ctx, bmp, bmp.width, bmp.height, fit);
    bmp.close && bmp.close();
    return { images: [ctx.getImageData(0, 0, W, H)], durations: [100], kind: 'still' };
  };

  C.convert = function (loaded, opts) {
    opts = opts || {};
    const durs = loaded.durations;
    const avg = durs.reduce((a, b) => a + b, 0) / durs.length;
    const auto = Math.max(40, Math.min(1000, Math.round(avg)));
    const plan = A.planSamples(durs, opts.delay > 0 ? opts.delay : auto, opts.maxFrames || 120);
    const frames = plan.indices.map(i => A.frameToBits(loaded.images[i].data, opts));
    return { frames, delay: plan.delay };
  };

  root.EyeConvert = C;
})(typeof window !== 'undefined' ? window : globalThis);
