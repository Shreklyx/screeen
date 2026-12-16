import { existsSync, readFileSync } from 'node:fs';
import { resolve } from 'node:path';
const root = resolve(import.meta.dirname, '..');
const checks = [
 ['Server entry', 'server/server.js'],
 ['Web client', 'public/index.html'],
 ['Windows host', 'native/windows/host.cpp'],
 ['Windows input injector', 'native/windows/inject.cpp'],
 ['Windows build config', 'native/windows/CMakeLists.txt'],
];
let bad = 0;
for (const [label, path] of checks) {
 const ok = existsSync(resolve(root,path));
 console.log(`${ok ? 'OK' : 'MISSING'} ${label}: ${path}`);
 if (!ok) bad++;
}
try {
 const ws = await import('ws');
 console.log(`OK ws dependency: ${typeof ws.WebSocketServer === 'function' ? 'server available' : 'module loaded'}`);
} catch {
 console.error('MISSING ws dependency. Run: npm ci --no-audit --no-fund');
 bad++;
}
console.log(`Node ${process.version} / ${process.platform}`);
if (process.platform !== 'win32') console.log('Windows native build must be validated on Windows with Visual Studio C++ and CMake.');
process.exitCode = bad ? 1 : 0;
