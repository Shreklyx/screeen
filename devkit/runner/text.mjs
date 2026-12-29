// A Windows console program's text: UTF-8 when it is that, else the console's (OEM) or the system's (ANSI) code page.
// Node's own decoder knows the ANSI pages, not the OEM ones: those are here (0x80–0xFF).
const OEM = {
  852: '\u00c7\u00fc\u00e9\u00e2\u00e4\u016f\u0107\u00e7\u0142\u00eb\u0150\u0151\u00ee\u0179\u00c4\u0106\u00c9\u0139\u013a\u00f4\u00f6\u013d\u013e\u015a\u015b\u00d6\u00dc\u0164\u0165\u0141\u00d7\u010d\u00e1\u00ed\u00f3\u00fa\u0104\u0105\u017d\u017e\u0118\u0119\u00ac\u017a\u010c\u015f\u00ab\u00bb\u2591\u2592\u2593\u2502\u2524\u00c1\u00c2\u011a\u015e\u2563\u2551\u2557\u255d\u017b\u017c\u2510\u2514\u2534\u252c\u251c\u2500\u253c\u0102\u0103\u255a\u2554\u2569\u2566\u2560\u2550\u256c\u00a4\u0111\u0110\u010e\u00cb\u010f\u0147\u00cd\u00ce\u011b\u2518\u250c\u2588\u2584\u0162\u016e\u2580\u00d3\u00df\u00d4\u0143\u0144\u0148\u0160\u0161\u0154\u00da\u0155\u0170\u00fd\u00dd\u0163\u00b4\u00ad\u02dd\u02db\u02c7\u02d8\u00a7\u00f7\u00b8\u00b0\u00a8\u02d9\u0171\u0158\u0159\u25a0\u00a0',
  850: '\u00c7\u00fc\u00e9\u00e2\u00e4\u00e0\u00e5\u00e7\u00ea\u00eb\u00e8\u00ef\u00ee\u00ec\u00c4\u00c5\u00c9\u00e6\u00c6\u00f4\u00f6\u00f2\u00fb\u00f9\u00ff\u00d6\u00dc\u00f8\u00a3\u00d8\u00d7\u0192\u00e1\u00ed\u00f3\u00fa\u00f1\u00d1\u00aa\u00ba\u00bf\u00ae\u00ac\u00bd\u00bc\u00a1\u00ab\u00bb\u2591\u2592\u2593\u2502\u2524\u00c1\u00c2\u00c0\u00a9\u2563\u2551\u2557\u255d\u00a2\u00a5\u2510\u2514\u2534\u252c\u251c\u2500\u253c\u00e3\u00c3\u255a\u2554\u2569\u2566\u2560\u2550\u256c\u00a4\u00f0\u00d0\u00ca\u00cb\u00c8\u0131\u00cd\u00ce\u00cf\u2518\u250c\u2588\u2584\u00a6\u00cc\u2580\u00d3\u00df\u00d4\u00d2\u00f5\u00d5\u00b5\u00fe\u00de\u00da\u00db\u00d9\u00fd\u00dd\u00af\u00b4\u00ad\u00b1\u2017\u00be\u00b6\u00a7\u00f7\u00b8\u00b0\u00a8\u00b7\u00b9\u00b3\u00b2\u25a0\u00a0',
  437: '\u00c7\u00fc\u00e9\u00e2\u00e4\u00e0\u00e5\u00e7\u00ea\u00eb\u00e8\u00ef\u00ee\u00ec\u00c4\u00c5\u00c9\u00e6\u00c6\u00f4\u00f6\u00f2\u00fb\u00f9\u00ff\u00d6\u00dc\u00a2\u00a3\u00a5\u20a7\u0192\u00e1\u00ed\u00f3\u00fa\u00f1\u00d1\u00aa\u00ba\u00bf\u2310\u00ac\u00bd\u00bc\u00a1\u00ab\u00bb\u2591\u2592\u2593\u2502\u2524\u2561\u2562\u2556\u2555\u2563\u2551\u2557\u255d\u255c\u255b\u2510\u2514\u2534\u252c\u251c\u2500\u253c\u255e\u255f\u255a\u2554\u2569\u2566\u2560\u2550\u256c\u2567\u2568\u2564\u2565\u2559\u2558\u2552\u2553\u256b\u256a\u2518\u250c\u2588\u2584\u258c\u2590\u2580\u03b1\u00df\u0393\u03c0\u03a3\u03c3\u00b5\u03c4\u03a6\u0398\u03a9\u03b4\u221e\u03c6\u03b5\u2229\u2261\u00b1\u2265\u2264\u2320\u2321\u00f7\u2248\u00b0\u2219\u00b7\u221a\u207f\u00b2\u25a0\u00a0',
};

const utf8 = new TextDecoder('utf-8', { fatal: true });
const HUNGARIAN = new Set('áéíóöőúüűÁÉÍÓÖŐÚÜŰ');

function oem(bytes, page) {
  const table = OEM[page] || OEM[852];
  let text = '';
  for (const b of bytes) text += b < 128 ? String.fromCharCode(b) : table[b - 128];
  return text;
}

function ansi(bytes, page) {
  try { return new TextDecoder('windows-' + page).decode(bytes); } catch { return new TextDecoder('windows-1250').decode(bytes); }
}

/** How much of the text beyond ASCII is Hungarian letters: tells the console's page from the system's. */
function likeness(text) {
  let good = 0, all = 0;
  for (const c of text) if (c > '\x7f') { all++; if (HUNGARIAN.has(c)) good++; }
  return all ? good / all : 0;
}

export function decodeText(bytes, pages = {}) {
  if (bytes.length > 3 && bytes[0] === 0xff && bytes[1] === 0xfe) return new TextDecoder('utf-16le').decode(bytes.subarray(2));
  // (UTF-16 without a mark: a few of Windows' own tools write it into a pipe)
  if (bytes.length > 3 && bytes[1] === 0 && bytes[3] === 0) return new TextDecoder('utf-16le').decode(bytes.subarray(0, bytes.length & ~1));
  try { return utf8.decode(bytes); } catch { /* an older code page */ }
  const a = oem(bytes, pages.oem || 852), b = ansi(bytes, pages.ansi || 1250);
  return likeness(b) > likeness(a) ? b : a;
}

const COLOURS = /\x1b\[[0-9;?]*[ -/]*[@-~]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)/g;
export const LINE_LIMIT = 8000;

/** A program's output in lines. A progress line that rewrites itself (\r) counts once, as it ended. */
export class LineSplitter {
  constructor(onLine, pages = {}) {
    this.onLine = onLine;
    this.pages = pages;
    this.parts = [];
    this.length = 0;
    this.wide = false; // UTF-16 seen: a newline is two bytes
  }

  push(chunk) {
    let at = 0;
    for (;;) {
      const end = chunk.indexOf(10, at);
      if (end < 0) break;
      this.parts.push(chunk.subarray(at, end));
      at = end + 1;
      if (this.wide || (chunk[at] === 0 && this.#isWide())) { this.wide = true; if (chunk[at] === 0) at++; }
      this.#flush();
    }
    if (at < chunk.length) {
      this.parts.push(chunk.subarray(at));
      this.length += chunk.length - at;
      if (this.length > 1 << 20) this.#flush(); // (a program that never ends its line)
    }
  }

  end() { if (this.parts.length) this.#flush(); }

  #isWide() {
    const b = Buffer.concat(this.parts);
    return b.length >= 2 && b[1] === 0;
  }

  #flush() {
    const bytes = Buffer.concat(this.parts);
    this.parts = [];
    this.length = 0;
    let text = decodeText(bytes, this.pages).replace(/\r+$/, '');
    const back = text.lastIndexOf('\r');
    if (back >= 0) text = text.slice(back + 1);
    // eslint-disable-next-line no-control-regex
    text = text.replace(COLOURS, '').replace(/[\x00-\x08\x0b-\x1f]/g, '').trimEnd();
    if (text.length > LINE_LIMIT) text = text.slice(0, LINE_LIMIT) + ` … (+${text.length - LINE_LIMIT} karakter)`;
    this.onLine(text);
  }
}
