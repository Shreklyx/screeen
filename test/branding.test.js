import test from 'node:test';
import assert from 'node:assert/strict';
import { signalingBackend } from './signaling-backend.js';

test('Zeylu header, favicon, manifest and app icons load from the server', async () => {
  const app = await signalingBackend({directPort:0});
  try {
    const get = async (path, type) => {
      const res = await fetch('http://' + app.address + path);
      assert.equal(res.status, 200, path);
      assert.equal(res.headers.get('content-type').split(';')[0], type, path);
      return res;
    };
    const html = await (await get('/', 'text/html')).text();
    assert.match(html, /<title>Zeylu/);
    for(const path of ['/favicon.svg', '/zeylu.svg']) {
      assert.ok(html.includes('"' + path + '"'));
      const svg = await (await get(path, 'image/svg+xml')).text();
      assert.match(svg, /<svg/);
      assert.match(svg, /<path /);
    }
    const manifest = await (await get('/manifest.webmanifest','application/manifest+json')).json();
    assert.equal(manifest.name, 'Zeylu');
    for (const {src, sizes} of [...manifest.icons, {src:'/apple-touch-icon.png',sizes:'180x180'}]) {
      const png = Buffer.from(await (await get(src,'image/png')).arrayBuffer());
      assert.equal(png.toString('ascii', 1, 4), 'PNG');
      assert.equal(png.readUInt32BE(16) + 'x' + png.readUInt32BE(20), sizes);
    }
  } finally { await app.close(); }
});
