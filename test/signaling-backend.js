// Run the same server assertions against either implementation.
import { once } from 'node:events';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { createApp } from '../server/server.js';

export async function signalingBackend(config) {
  if (!process.env.SCREEEN_SERVER_BINARY) {
    const app = createApp(config);
    await new Promise(resolve => app.server.listen(0, '127.0.0.1', resolve));
    return {
      address: '127.0.0.1:' + app.server.address().port,
      relayPort: await app.relayReady,
      sessions: () => app.relay.sessions.size,
      close: () => app.close()
    };
  }
  const cwd = fileURLToPath(new URL('../', import.meta.url));
  const child = spawn(process.env.SCREEEN_SERVER_BINARY, [], {
    cwd, stdio: ['ignore', 'pipe', 'inherit'],
    env: { HOST: '127.0.0.1', PORT: '0', HOST_PASSWORD: config.hostPassword || '',
      REQUIRE_ACCOUNT: config.requireAccount ? '1' : '', REGISTRATION: config.registration || '',
      DIRECT_PORT: String(config.directPort || 0), DATA_DIR: config.dataDir || '',
      TURN_HOST: config.turnHost || '', TURN_SECRET: config.turnSecret || '',
      TURN_PORT: String(config.turnPort || 3478) }
  });
  const done = once(child, 'close');
  done.catch(() => {});
  let address;
  try {
    let output = '';
    for await (const chunk of child.stdout) {
      output += chunk;
      const ready = /^listening (\d+)\n/.exec(output);
      if (ready) { address = '127.0.0.1:' + ready[1]; break; }
    }
    if (!address) throw new Error('native server exited before listening');
  } catch (e) { child.kill(); throw e; }
  return {
    address, relayPort: config.directPort || 0,
    async sessions() {
      const res = await fetch('http://' + address + '/metrics');
      return Number(/^screeen_relay_sessions (\d+)$/m.exec(await res.text())[1]);
    },
    async close() {
      child.kill('SIGTERM');
      const timer = setTimeout(() => child.kill('SIGKILL'), 4000);
      try {
        const [code] = await done;
        if (code !== 0) throw new Error('native server did not shut down cleanly');
      } finally { clearTimeout(timer); }
    }
  };
}
