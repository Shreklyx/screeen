import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

// Exercise the actual production packetizer/reassembler, with the socket and crypto boundary stubbed.
const source = fs.readFileSync(new URL('../public/direct-web.js', import.meta.url), 'utf8');
const ctx = { window: {}, performance, TextEncoder, TextDecoder, Uint8Array, DataView, Map, Math, Number, console };
vm.runInNewContext(source.replace('window.ScreenShareWebDirect = { supported, create };', 'window.ScreenShareWebDirect = { supported, create, Endpoint, Peer, T };'), ctx);
const { Endpoint, Peer, T } = ctx.window.ScreenShareWebDirect;
function fixture() {
  const packets = [], frames = [], control = [];
  const sender = Object.create(Endpoint.prototype);
  Object.assign(sender, { role: 'host', bps: 3e9, videoFrame: 0, audioSeq: 0, emit() {} });
  const h = new Peer('v', 1, 'host');
  h.state = 'connected'; h.ws = { bufferedAmount: 0 }; h.send = (type, body) => packets.push({ type, body });
  sender.peers = new Map([['v', h]]);
  const receiver = Object.create(Endpoint.prototype);
  Object.assign(receiver, { role: 'viewer', emit: (name, meta, data) => { if (name === 'media') frames.push({ meta, data }); } });
  const v = new Peer('h', 1, 'viewer'); v.path = { kind: 'tcp' }; v.send = (type, body) => control.push({ type, body });
  const deliver = (packet) => receiver.onMedia(v, packet.body, new DataView(packet.body.buffer), 10000);
  return { sender, receiver, packets, frames, control, deliver, v };
}
const media = { stream: 0, key: true, capture: 100, ts: 200 };
test('HEVC frame larger than relay limit: 64 KiB parts, exact reassembly and one ACK', () => {
  const f = fixture(), bytes = Uint8Array.from({ length: 65536 * 3 + 17 }, (_, i) => i % 251);
  f.sender.sendMedia(media, bytes);
  assert.equal(f.packets.length, 4);
  assert.equal(f.packets[0].type, T.MEDIA);
  for (const packet of f.packets.slice(1)) assert.equal(packet.type, T.PART);
  for (const packet of f.packets) { assert.ok(packet.body.byteLength + 30 <= 65792); f.deliver(packet); }
  assert.equal(f.frames.length, 1);
  assert.deepEqual(f.frames[0].data, bytes);
  assert.equal(f.control.filter(p => p.type === T.ACK).length, 1);
});
test('missing part: never deliver a partial picture, request keyframe, recover on next keyframe', () => {
  const f = fixture(), bytes = new Uint8Array(180000).fill(7);
  f.sender.sendMedia(media, bytes);
  f.deliver(f.packets[0]); f.deliver(f.packets[2]);
  assert.equal(f.frames.length, 0);
  f.sender.sendMedia({ ...media, ts: 300 }, new Uint8Array(512).fill(9));
  f.deliver(f.packets.at(-1));
  assert.equal(f.frames.length, 1);
  assert.ok(f.control.some(p => p.type === T.PLI));
});
test('malformed part count rejected without allocating an unbounded buffer', () => {
  const f = fixture(); f.sender.sendMedia(media, new Uint8Array(70000));
  const packet = f.packets[0]; new DataView(packet.body.buffer).setUint16(14, 65535);
  f.deliver(packet); assert.equal(f.v.parts, null); assert.equal(f.frames.length, 0);
});
test('audio interleaves without invalidating a partially received video frame', () => {
  const f = fixture(); f.sender.sendMedia(media, new Uint8Array(70000));
  f.sender.sendMedia({ stream: 1, sub: 40, capture: 100, ts: 201 }, new Uint8Array(200));
  f.deliver(f.packets[0]); f.deliver(f.packets[2]); f.deliver(f.packets[1]);
  assert.equal(f.frames.length, 2); assert.equal(f.frames[0].meta.stream, 1); assert.equal(f.frames[1].meta.stream, 0);
});

test('TCP FLAC payload removes only the redundant prior frame, not current sample bytes', () => {
  const f = fixture();
  const payload = new Uint8Array([0x03, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55]);
  f.sender.sendMedia({stream:1, sub:40, capture:1, ts:2},payload);
  f.deliver(f.packets[0]);
  assert.deepEqual(f.frames[0].data, payload.subarray(0,5));
});

test('lossless SLP1 frame above 32 MiB: sent from an empty socket in parts, reassembled exactly', () => {
  const f = fixture(), bytes = new Uint8Array(40 * 1024 * 1024 + 13);
  for (let i = 0; i < bytes.length; i += 4093) bytes[i] = i % 253;
  f.sender.sendMedia({ ...media, independent: true }, bytes);
  assert.equal(f.packets.length, Math.ceil(bytes.length / 65536));
  for (const packet of f.packets) f.deliver(packet);
  assert.equal(f.frames.length, 1);
  assert.equal(f.frames[0].data.length, bytes.length);
  assert.ok(Buffer.from(f.frames[0].data).equals(Buffer.from(bytes)));
});
test('a frame bigger than the lossless limit (64 MiB + header) is not sent', () => {
  const f = fixture();
  f.sender.sendMedia({ ...media, independent: true }, new Uint8Array(64 * 1024 * 1024 + 14));
  assert.equal(f.packets.length, 0);
});
