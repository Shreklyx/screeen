// What a built program really is: read from the file itself, not from how it was asked for.
import fs from 'node:fs';

const PE = { 0x8664: 'x64', 0xaa64: 'arm64', 0x14c: 'x86' };
const MACHO = { 0x01000007: 'x64', 0x0100000c: 'arm64' };

export function binaryInfo(file) {
  const fd = fs.openSync(file, 'r');
  try {
    const head = Buffer.alloc(4096);
    const n = fs.readSync(fd, head, 0, head.length, 0);
    if (n > 64 && head.toString('latin1', 0, 2) === 'MZ') {
      const at = head.readUInt32LE(0x3c);
      const pe = Buffer.alloc(264);
      fs.readSync(fd, pe, 0, pe.length, at);
      if (pe.toString('latin1', 0, 4) !== 'PE\0\0') return { format: 'MZ', arch: null };
      return { format: 'PE', arch: PE[pe.readUInt16LE(4)] ?? `0x${pe.readUInt16LE(4).toString(16)}`, linker: `${pe[26]}.${pe[27]}`,
        window: pe.readUInt16LE(92) === 2, signed: pe.readUInt16LE(24) === 0x20b && pe.readUInt32LE(24 + 112 + 4 * 8 + 4) > 0 };
    }
    if (n > 8 && head.readUInt32LE(0) === 0xfeedfacf) return { format: 'Mach-O', arch: MACHO[head.readUInt32LE(4)] ?? null };
    if (n > 20 && head.toString('latin1', 1, 4) === 'ELF') return { format: 'ELF', arch: { 62: 'x64', 183: 'arm64' }[head.readUInt16LE(18)] ?? null };
    return { format: null, arch: null };
  } finally { fs.closeSync(fd); }
}

/** Which Zeylu this program is, by the names in it (native/core/channel.h): 'teszt', 'kiadott' (it would go to the live
 *  server, or be updated from there), or null: it says nothing of itself. */
export function channelOf(file) {
  const all = fs.readFileSync(file);
  const has = (text) => all.includes(Buffer.from(text, 'latin1')) || all.includes(Buffer.from(text, 'utf16le'));
  if (has('https://mozizas.hu') || has('releases/download/desktop-latest')) return 'kiadott';
  return has('Software\\ZeyluTeszt') || has('hu.mozizas.screenshare.teszt') ? 'teszt' : null;
}
