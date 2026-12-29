// A line to the server that can be cut (tests): a TCP proxy – node line.mjs PORT TARGET_PORT FILE. While FILE is
// there the line is broken: what goes through it ends at once, and nothing new gets through.
import net from 'node:net';
import fs from 'node:fs';

const [port, target, file] = [Number(process.argv[2]), Number(process.argv[3]), process.argv[4]];
const open = new Set();
let broken = false;
const cut = () => { for (const s of open) s.destroy(); };
setInterval(() => {
  const now = fs.existsSync(file);
  if (now && !broken) cut();
  broken = now;
}, 50);
net.createServer((a) => {
  if (broken) return a.destroy();
  const b = net.connect(target, '127.0.0.1');
  for (const [from, to] of [[a, b], [b, a]]) {
    open.add(from);
    from.setNoDelay(true);
    from.pipe(to);
    from.on('error', () => to.destroy());
    from.on('close', () => { open.delete(from); to.destroy(); });
  }
}).listen(port, '127.0.0.1');
