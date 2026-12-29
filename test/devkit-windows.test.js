// The test computer's side of the developer kit: its setup (against a Windows made of tables), and that the setup's files
// are such that a Windows as it comes – PowerShell 5.1, cmd.exe – can read them.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { readPolicy } from '../devkit/runner/service.mjs';

const dir = path.join(import.meta.dirname, '..', 'devkit', 'windows');
const shells = [process.env.ZEYLU_PWSH ?? 'pwsh', ...(process.platform === 'win32' ? ['powershell.exe'] : [])]
  .filter((s) => spawnSync(s, ['-NoLogo', '-NoProfile', '-Command', 'exit 0']).status === 0);

test('the setup installs, updates and removes itself, and leaves nothing behind', { skip: !shells.length && 'nincs PowerShell ezen a gépen' }, async (t) => {
  for (const shell of shells) {
    await t.test(path.basename(shell), () => {
      const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'zeylu-telepites-'));
      try {
        const r = spawnSync(shell, ['-NoLogo', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', path.join(import.meta.dirname, 'devkit-telepites.ps1'), '-Node', process.execPath, '-Folder', folder], { encoding: 'utf8', timeout: 120000 });
        const lines = r.stdout.split(/\r?\n/);
        assert.deepEqual(lines.filter((l) => l.startsWith('HIBA')), [], r.stderr);
        assert.equal(r.status, 0, r.stdout + r.stderr);
        assert.ok(lines.filter((l) => l.startsWith('ok')).length >= 26, r.stdout);
        // what it wrote is what the runner reads
        const policy = readPolicy('', lines.filter((l) => l.startsWith('POLICY ')).at(-1).slice(7));
        assert.deepEqual(policy.projects, [{ id: 'zeylu', name: 'Zeylu', recipe: 'zeylu' }]);
        assert.deepEqual(policy.allow, { sync: true, build: true, test: true, powershell: false, cmd: true, desktop: true, driverLab: false });
        assert.equal(policy.kind, 'physical');
        assert.ok(Date.parse(policy.until) > Date.now());
      } finally { fs.rmSync(folder, { recursive: true, force: true }); }
    });
  }
});

test('Windows PowerShell 5.1 can read the script', () => {
  const file = fs.readFileSync(path.join(dir, 'Telepites.ps1'));
  assert.deepEqual([...file.subarray(0, 3)], [0xef, 0xbb, 0xbf], 'a jelölés nélkül az ékezetek elromlanának');
  if (!shells.length) return;
  // (what only later versions know: ?? ?. a ? b : c && ||)
  const ask = `$e = $null; $t = $null; $a = [Management.Automation.Language.Parser]::ParseFile($env:ZEYLU_FILE, [ref]$t, [ref]$e); $e | ForEach-Object { "$($_.Extent.StartLineNumber): $($_.Message)" }
    $t | Where-Object { [string]$_.Kind -in 'QuestionQuestion', 'QuestionQuestionEquals', 'QuestionDot', 'QuestionLBracket', 'QuestionMark', 'AndAnd', 'OrOr' } | ForEach-Object { "$($_.Extent.StartLineNumber): $($_.Text)" }`;
  const r = spawnSync(shells[0], ['-NoLogo', '-NoProfile', '-Command', ask], { encoding: 'utf8', env: { ...process.env, ZEYLU_FILE: path.join(dir, 'Telepites.ps1') } });
  assert.equal(r.stdout.trim(), '', r.stderr);
});

test('the script switches no protection off and stores no password', () => {
  const text = fs.readFileSync(path.join(dir, 'Telepites.ps1'), 'utf8');
  for (const never of [/AutoAdminLogon|DefaultPassword/i, /EnableLUA|ConsentPromptBehavior/i, /bcdedit|testsigning|nointegritychecks/i, /Set-MpPreference|DisableRealtimeMonitoring/i, /Set-NetFirewallProfile/i, /HypervisorEnforcedCodeIntegrity|DeviceGuard/i, /ConvertFrom-SecureString|AsPlainText/i, /Administrators.*Add-LocalGroupMember|S-1-5-32-544'\s+-Member/i, /Invoke-Expression|\biex\b|DownloadString/i])
    assert.ok(!never.test(text), String(never));
});

test('the command files are plain and short enough to be read before they run', () => {
  for (const name of ['Telepites.cmd', 'Eltavolitas.cmd']) {
    const text = fs.readFileSync(path.join(dir, name), 'latin1');
    assert.match(text, /^[\x20-\x7e\r\n]+$/);
    assert.match(text, /"%SystemRoot%\\System32\\WindowsPowerShell\\v1\.0\\powershell\.exe" .*"%~dp0Telepites\.ps1"/);
    assert.ok(text.split('\n').length < 8);
  }
});
