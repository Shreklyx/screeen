// One program run for a job: its output in lines, its exit code, a time limit, and an end that takes everything it
// started along with it.
import path from 'node:path';
import { spawn } from 'node:child_process';
import { LineSplitter } from './text.mjs';

const GRACE = 3000; // from "please stop" to "stopped"

/** Windows' own programs by their full path: a bare name would be looked for in the working folder first – the synced source. */
export const system32 = (name) => path.win32.join(process.env.SystemRoot ?? 'C:\\Windows', 'System32', name);
export const POWERSHELL = system32('WindowsPowerShell\\v1.0\\powershell.exe');
export const CMD = system32('cmd.exe');

/** One argument as a Windows program reads it back (the C runtime's rules). */
export function quoteWindows(arg) {
  const s = String(arg);
  if (s && !/[\s"]/.test(s)) return s;
  return '"' + s.replace(/(\\*)"/g, '$1$1\\"').replace(/(\\+)$/, '$1$1') + '"';
}

/**
 * Starts `file` with `args`. onLine(stream, text) gets every line. `helper` (Windows): our own program that runs the
 * command inside a job object, so that nothing it started outlives it; without it taskkill /T ends the tree.
 * `line`: the exact command line after the program (cmd.exe has its own quoting rules).
 */
export function start({ file, args = [], line = null, cwd, env, timeoutMs = 0, onLine = () => {}, pages = {}, helper = null, platform = process.platform }) {
  const windows = platform === 'win32';
  let command = file, list = args;
  const options = { cwd, env, stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true, detached: !windows };
  if (windows && (helper || line !== null)) {
    const tail = line !== null ? [line] : args.map(quoteWindows);
    if (helper) {
      command = helper;
      list = ['--', quoteWindows(file), ...tail];
      options.stdio[0] = 'pipe'; // (closing it asks the helper to stop)
    } else list = tail;
    options.windowsVerbatimArguments = true;
  }
  const child = spawn(command, list, options);
  const state = { reason: null, killer: null };
  const out = new LineSplitter((text) => onLine('out', text), pages);
  const err = new LineSplitter((text) => onLine('err', text), pages);
  child.stdout.on('data', (d) => out.push(d));
  child.stderr.on('data', (d) => err.push(d));

  const force = () => {
    if (child.exitCode !== null || child.signalCode !== null) {
      // (the program itself is gone; what it left behind in its group goes too)
      if (!windows) try { process.kill(-child.pid, 'SIGKILL'); } catch { /* nobody left */ }
      return;
    }
    if (!windows) { try { process.kill(-child.pid, 'SIGKILL'); } catch { child.kill('SIGKILL'); } return; }
    if (helper) child.kill();
    else spawn(system32('taskkill.exe'), ['/PID', String(child.pid), '/T', '/F'], { windowsHide: true, stdio: 'ignore' }).on('error', () => child.kill());
  };
  const stop = (reason) => {
    if (state.reason || !child.pid) return;
    state.reason = reason;
    if (!windows) { try { process.kill(-child.pid, 'SIGTERM'); } catch { /* gone already */ } }
    else if (helper) child.stdin.end();
    else force();
    state.killer = setTimeout(force, GRACE);
  };

  const done = new Promise((resolve) => {
    let failure = null, finished = false;
    const timer = timeoutMs > 0 ? setTimeout(() => stop('timeout'), timeoutMs) : null;
    const finish = (code, signal) => {
      if (finished) return;
      finished = true;
      clearTimeout(timer);
      clearTimeout(state.killer);
      if (state.reason) force();
      out.end();
      err.end();
      resolve({ code: failure ? null : code, signal: signal || null, stopped: state.reason, error: failure });
    };
    child.on('error', (e) => { failure = e; if (!child.pid) finish(null, null); });
    // (not "exit": the last lines may still be on their way. A left-over grandchild holding the pipe open must not
    // keep the job waiting for ever, though.)
    child.on('exit', (code, signal) => setTimeout(() => finish(code, signal), state.reason ? 500 : 5000).unref?.());
    child.on('close', finish);
  });
  return { pid: child.pid, done, stop };
}

/** A short question to a program: its whole output, never longer than `limit`, never later than `timeoutMs`. */
export async function ask(file, args = [], { timeoutMs = 15000, limit = 1 << 20, ...rest } = {}) {
  const lines = { out: [], err: [] };
  let size = 0;
  try {
    const job = start({ file, args, timeoutMs, ...rest, onLine: (s, text) => { size += text.length; if (size < limit) lines[s].push(text); } });
    const r = await job.done;
    return { ok: r.code === 0, code: r.code, out: lines.out.join('\n').trim(), err: lines.err.join('\n').trim(), error: r.error || null };
  } catch (error) {
    return { ok: false, code: null, out: '', err: '', error };
  }
}
