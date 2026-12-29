// What travels between the Mac and the test computer: one JSON message a line, plain ASCII. Whatever shell, console
// code page or line-ending habit lies on the way leaves it alone; a file's bytes go as base64.
export const PROTOCOL = 1;
export const MAX_LINE = 12 << 20;

export function encode(message) {
  return JSON.stringify(message).replace(/[\u007f-\uffff]/g, (c) => '\\u' + c.charCodeAt(0).toString(16).padStart(4, '0')) + '\n';
}

/** Bytes in, whole messages out. A line that is no message is handed to `onNoise` (a shell's greeting, a warning). */
export class Decoder {
  constructor(onNoise = () => {}) {
    this.onNoise = onNoise;
    this.parts = [];
    this.length = 0;
  }

  push(chunk) {
    const out = [];
    let at = 0;
    for (;;) {
      const end = chunk.indexOf(10, at);
      if (end < 0) break;
      this.parts.push(chunk.subarray(at, end));
      const line = Buffer.concat(this.parts).toString('latin1').trim();
      this.parts = [];
      this.length = 0;
      at = end + 1;
      if (!line) continue;
      let message = null;
      if (line[0] === '{') try { message = JSON.parse(line); } catch { /* noise */ }
      if (message && typeof message === 'object') out.push(message);
      else this.onNoise(line.slice(0, 500));
    }
    if (at < chunk.length) {
      this.length += chunk.length - at;
      if (this.length > MAX_LINE) throw new Error('Túl hosszú üzenet érkezett a másik géptől.');
      this.parts.push(chunk.subarray(at));
    }
    return out;
  }
}

/** An error the other side may see: a stable code, a sentence for people, and what belongs to it. */
export class Refusal extends Error {
  constructor(code, message, data = undefined) {
    super(message);
    this.code = code;
    this.data = data;
  }
}
