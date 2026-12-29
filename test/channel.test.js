// A test build (cmake -DSS_CHANNEL=teszt) is another app to the computer than the released one: here its Windows
// installer, and how the developer kit tells the two apart. The programs themselves: native/tests/channel_test.cpp.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { channelOf } from '../devkit/runner/binary.mjs';

const root = path.join(import.meta.dirname, '..');

/** The installer's script as makensis sees it: the branches not taken left out, the names filled in. */
function installer(channel) {
  const names = new Map(channel ? [['CHANNEL', channel]] : []);
  const fill = (s) => { let was; do { was = s; s = s.replace(/\$\{(\w+)\}/g, (all, n) => names.get(n) ?? all); } while (s !== was); return s; };
  const taken = [], out = [];
  for (const line of fs.readFileSync(path.join(root, 'native', 'windows', 'installer.nsi'), 'utf8').split('\n')) {
    const [word, name, ...rest] = line.trim().split(/\s+/);
    if (/^!if(n?def)?$|^!if$/.test(word)) taken.push(word === '!ifdef' ? names.has(name) : word === '!ifndef' ? !names.has(name) : fill(name) !== rest[1]);
    else if (word === '!else') taken.push(!taken.pop());
    else if (word === '!endif') taken.pop();
    else if (taken.includes(false) || line.trim().startsWith(';')) continue;
    else if (word === '!error') throw new Error(fill(line));
    else if (word === '!define') names.set(name, fill(rest.join(' ').replace(/^"|"$/g, '')));
    else out.push(fill(line));
  }
  assert.equal(taken.length, 0);
  return out.join('\n');
}

test('the test build\'s installer touches nothing of the released app', () => {
  const script = installer('teszt');
  assert.match(script, /InstallDir "\$LOCALAPPDATA\\Programs\\ZeyluTeszt"/);
  assert.match(script, /FindWindow \$1 "ZeyluTeszt"/);
  assert.match(script, /WriteRegStr HKCU "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZeyluTeszt" "DisplayName" "Zeylu Teszt"/);
  for (const theirs of ['Programs\\ScreenShare', 'ScreenShareNative', 'ScreenShare.exe', '"ScreenShare"', 'Zeylu.lnk', 'Zeylu Native', 'Electron', 'Software\\ScreenShare'])
    assert.ok(!script.includes(theirs), `the released app's: ${theirs}`);
});

test('the released installer has nothing of the test build', () => {
  const script = installer(null);
  assert.match(script, /InstallDir "\$LOCALAPPDATA\\Programs\\ScreenShare"/);
  assert.match(script, /Uninstall\\ScreenShareNative" "DisplayName" "Zeylu"/);
  assert.match(script, /CreateShortcut "\$DESKTOP\\Zeylu\.lnk" "\$INSTDIR\\ScreenShare\.exe"/);
  assert.ok(!/teszt/i.test(script));
});

test('another channel than those two is refused', () => assert.throws(() => installer('beta'), /CHANNEL is teszt/));

test('the kit knows a test build from a released one by the names in the program', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'zeylu-csatorna-'));
  try {
    const file = path.join(dir, 'program');
    const told = (...parts) => { fs.writeFileSync(file, Buffer.concat([Buffer.alloc(999), ...parts.map((p) => Buffer.from(...p)), Buffer.alloc(999)])); return channelOf(file); };
    assert.equal(told(['Software\\ZeyluTeszt', 'utf16le']), 'teszt');
    assert.equal(told(['hu.mozizas.screenshare.teszt.show', 'latin1']), 'teszt');
    assert.equal(told(['https://mozizas.hu', 'latin1']), 'kiadott');
    assert.equal(told(['Software\\ZeyluTeszt', 'utf16le'], ['releases/download/desktop-latest', 'latin1']), 'kiadott'); // (half of each: the worse one)
    assert.equal(told(['valami más', 'utf8']), null);
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});
