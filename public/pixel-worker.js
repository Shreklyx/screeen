'use strict';

importScripts('/ss-web.js');

self.onmessage = async ({ data: { action, input, w, h } }) => {
  try {
    const { pixel } = await ScreenShareWasm.load();
    if (action === 'encode') {
      const result = pixel.encode(input, w, h);
      self.postMessage({ result }, [result.buffer]);
    } else if (action === 'decode') {
      const result = pixel.decode(input, true); // (to be drawn: opaque, see ss-web.js)
      self.postMessage({ result }, [result.pixels.buffer]);
    } else throw Error('Unknown picture worker operation');
  } catch (error) {
    self.postMessage({ error: error.message || 'SLP1 worker failed' });
  }
};
