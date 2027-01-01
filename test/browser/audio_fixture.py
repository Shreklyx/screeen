"""Golden sample-word check through Chromium AudioData, app packetizer, WASM and AudioWorklet.

Run with python test/browser/audio_fixture.py. Uses an offline output and no physical devices.
"""
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import shutil
import threading
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[2]


def main():
    handler = partial(SimpleHTTPRequestHandler, directory=ROOT / 'public')
    with ThreadingHTTPServer(('127.0.0.1', 0), handler) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            with sync_playwright() as pw:
                browser = pw.chromium.launch(executable_path=os.environ.get('CHROMIUM') or shutil.which('chromium'))
                page = browser.new_page()
                page.goto(f'http://127.0.0.1:{server.server_port}')
                results = page.evaluate("""async () => {
                  const results = [];
                  await directReady; // (the page looks at what this browser can do first: DIRECT is there after that)
                  const wasm = await ScreenShareWasm.load();
                  const send = DIRECT.send;
                  try {
                    for (const rate of [44100, 48000, 96000, 192000]) {
                      // (heard: not to the end of the sound, where it fades out)
                      const channels = 2, frames = 600, heard = frames - 128, lead = Math.floor(rate / 200);
                      const ctx = new OfflineAudioContext(channels, heard + lead, rate);
                      await ctx.audioWorklet.addModule('/direct-audio.js');
                      const node = new AudioWorkletNode(ctx, 'direct-audio', {
                        numberOfInputs: 0, outputChannelCount: [channels], processorOptions: {channels, rate},
                      });
                      node.connect(ctx.destination);
                      const a = { rate, channels, node, wasm, flow: soundFlow() };
                      let flac = 0, raw = 0, packets = 0;
                      DIRECT.send = (meta, data) => {
                        if (meta.sub & 4) {
                          if (new DataView(data.buffer).getUint32(0,true) !== rate) throw Error('rate prefix');
                          data = data.subarray(4);
                        }
                        if (data[1] & 128) raw++; else flac++;
                        // Lose one timestamp. The following packet must restore it at its original time.
                        if (packets++ !== 4) playLossless(a, 0, meta, data);
                      };
                      const original = new Float32Array(frames * channels);
                      for (let c = 0; c < channels; ++c) {
                        for (let i = 0; i < frames; ++i) {
                          const n = (i * 3 + c + 1) % 21 - 10;
                          original[c * frames + i] = i < frames / 2 ? n / 1024 : n / 13;
                        }
                      }
                      const data = new AudioData({ format: 'f32-planar', sampleRate: rate,
                        numberOfChannels: channels, numberOfFrames: frames, timestamp: 0, data: original });
                      const pipe = { wasm, blocks: ScreenShareSound.blocks(performance.now()) };
                      encodeDirectAudio(pipe, data);
                      if (pipe.blocks.at(performance.now()).state !== 'on') throw Error('its sound is not said to be on');
                      data.close();
                      // (the packets reach the sound's thread first: without it now and then the last ones came too late)
                      await new Promise((r) => setTimeout(r, 60));
                      const decoded = await ctx.startRendering();
                      for (let c = 0; c < channels; ++c) {
                        const out = decoded.getChannelData(c);
                        for (let i = 0; i < heard; ++i) {
                          if (!Object.is(original[c*frames+i],out[lead+i])) throw Error('sample mismatch '+[rate,c,i,original[c*frames+i],out[lead+i]]);
                        }
                      }
                      // (what is counted on the way: nine packets of ten came, none was refused)
                      if (a.flow.decoded !== 540 || a.flow.refused || !a.flow.audibleAt) throw Error('bad counts '+JSON.stringify(a.flow));
                      if (packets !== 10 || (rate === 48000 && flac !== 5) || (rate !== 48000 && raw !== 10)) throw Error('bad packet counts');
                      results.push({rate, packets, flac, raw});
                    }
                  } finally { DIRECT.send = send; }
                  return results;
                }""")
                print(f'Chromium {browser.version} audio sample-word matches:', results)
                browser.close()
        finally:
            server.shutdown()
            thread.join()


if __name__ == '__main__':
    main()
