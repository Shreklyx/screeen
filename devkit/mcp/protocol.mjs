// The Model Context Protocol over a program's input and output, without a library. Two generations at once: the
// revision of 2026-07-28 (every request says its version and what the client can do; a question to the person is an
// answer "input required", asked again with the reply), and the ones before it (a handshake first; a question is a
// request from here to the client). https://modelcontextprotocol.io/specification
import crypto from 'node:crypto';
import { check } from '../lib/schema.mjs';

export const MODERN = ['2026-07-28'];
export const LEGACY = ['2025-11-25', '2025-06-18', '2025-03-26', '2024-11-05'];
const META = 'io.modelcontextprotocol/';
const CODES = { parse: -32700, request: -32600, method: -32601, params: -32602, internal: -32603, version: -32022 };

class RpcError extends Error { constructor(code, message, data) { super(message); this.code = code; this.data = data; } }
/** Thrown by a tool (modern clients): the person has to be asked, the call comes again with the answer. */
class InputNeeded extends Error { constructor(key, params) { super('input needed'); this.key = key; this.params = params; } }

export class McpServer {
  /** @param tools [{ name, title, description, inputSchema, outputSchema, annotations, run(args, call) }] */
  constructor({ name, title, version, instructions, tools, input = process.stdin, output = process.stdout, log = () => {} }) {
    Object.assign(this, { info: { name, title, version }, instructions, input, output, log });
    this.tools = new Map(tools.map((t) => [t.name, t]));
    this.legacy = null; // what the handshake agreed on
    this.running = new Map(); // request id → its cancelling
    this.asked = new Map(); // our own questions to a legacy client
    this.nextAsk = 1;
    this.stateKey = crypto.randomBytes(32);
    this.used = new Set(); // questions already answered: an answer counts once
  }

  listen() {
    let rest = Buffer.alloc(0);
    this.input.on('data', (chunk) => {
      rest = Buffer.concat([rest, chunk]);
      for (let end = rest.indexOf(10); end >= 0; end = rest.indexOf(10)) {
        const line = rest.subarray(0, end).toString('utf8').trim();
        rest = rest.subarray(end + 1);
        if (line) this.#line(line);
      }
      if (rest.length > 32 << 20) { this.#send({ jsonrpc: '2.0', id: null, error: { code: CODES.parse, message: 'Message too long' } }); rest = Buffer.alloc(0); }
    });
    return new Promise((resolve) => { this.input.on('end', resolve).on('close', resolve); });
  }

  #send(message) { this.output.write(JSON.stringify(message) + '\n'); }

  #line(line) {
    let m;
    try { m = JSON.parse(line); } catch { this.#send({ jsonrpc: '2.0', id: null, error: { code: CODES.parse, message: 'Parse error' } }); return; }
    // (a batch existed in one earlier revision)
    for (const one of Array.isArray(m) ? m : [m]) this.#message(one);
  }

  #message(m) {
    if (!m || m.jsonrpc !== '2.0') { this.#send({ jsonrpc: '2.0', id: m?.id ?? null, error: { code: CODES.request, message: 'Invalid request' } }); return; }
    if (m.method === undefined) { // the answer to a question of ours
      const waiting = this.asked.get(m.id);
      this.asked.delete(m.id);
      waiting?.(m.error ? null : m.result);
      return;
    }
    if (m.id === undefined) { this.#notice(m); return; }
    this.#request(m).then((result) => { if (result !== undefined) this.#send({ jsonrpc: '2.0', id: m.id, result }); }, (e) => {
      const known = e instanceof RpcError;
      if (!known) this.log(`${m.method}: ${e.stack}`);
      this.#send({ jsonrpc: '2.0', id: m.id, error: { code: known ? e.code : CODES.internal, message: known ? e.message : 'Internal error', ...(known && e.data ? { data: e.data } : {}) } });
    });
  }

  #notice(m) {
    if (m.method === 'notifications/cancelled') this.running.get(m.params?.requestId)?.abort();
  }

  async #request(m) {
    const params = m.params ?? {};
    const meta = params._meta ?? {};
    const asked = meta[`${META}protocolVersion`];
    if (asked === undefined && m.method === 'initialize') return this.#initialize(params);
    let call;
    if (asked !== undefined) {
      if (!MODERN.includes(asked)) throw new RpcError(CODES.version, 'Unsupported protocol version', { supported: [...MODERN, ...LEGACY], requested: String(asked) });
      const can = meta[`${META}clientCapabilities`];
      if (!can || typeof can !== 'object') throw new RpcError(CODES.params, `Missing _meta field: ${META}clientCapabilities`);
      call = { modern: true, can };
    } else if (this.legacy) call = { modern: false, can: this.legacy.can };
    else if (m.method === 'ping') return {};
    else throw new RpcError(CODES.params, `Missing _meta field: ${META}protocolVersion (or an initialize request before)`);
    const wrap = (result, cached = false) => (call.modern
      ? { resultType: 'complete', ...result, ...(cached ? { ttlMs: 300000, cacheScope: 'private' } : {}), _meta: { [`${META}serverInfo`]: { name: this.info.name, version: this.info.version } } } : result);
    switch (m.method) {
      case 'server/discover':
        return wrap({ supportedVersions: [...MODERN, ...LEGACY], capabilities: { tools: {} }, instructions: this.instructions }, true);
      case 'ping':
        return wrap({});
      case 'tools/list':
        return wrap({ tools: [...this.tools.values()].map(({ name, title, description, inputSchema, outputSchema, annotations, _meta }) => ({ name, title, description, inputSchema, outputSchema, annotations, ...(_meta ? { _meta } : {}) })) }, true);
      case 'tools/call':
        return this.#call(m, params, call, wrap);
      default:
        throw new RpcError(CODES.method, `Method not found: ${m.method}`);
    }
  }

  #initialize(params) {
    const version = LEGACY.includes(params.protocolVersion) ? params.protocolVersion : LEGACY[0];
    this.legacy = { version, can: params.capabilities ?? {} };
    return { protocolVersion: version, capabilities: { tools: { listChanged: false } }, serverInfo: this.info, instructions: this.instructions };
  }

  async #call(m, params, call, wrap) {
    const tool = this.tools.get(params.name);
    if (!tool) throw new RpcError(CODES.params, `Unknown tool: ${String(params.name).slice(0, 100)}`);
    const args = params.arguments ?? {};
    const answer = (value, isError = false) => wrap({ content: [{ type: 'text', text: typeof value === 'string' ? value : JSON.stringify(value) }], ...(typeof value === 'string' ? {} : { structuredContent: value }), isError });
    // (what is wrong with the input is told to the model, which can put it right)
    const problems = check(tool.inputSchema, args);
    if (problems.length) return answer(`Hibás bemenet: ${problems.slice(0, 8).join('; ')}.`, true);
    const abort = new AbortController();
    this.running.set(m.id, abort);
    const token = params._meta?.progressToken;
    let last = -1;
    const context = {
      signal: abort.signal,
      progress: (done, total, message) => {
        if (token === undefined || abort.signal.aborted || !(done > last)) return;
        last = done;
        this.#send({ jsonrpc: '2.0', method: 'notifications/progress', params: { progressToken: token, progress: done, ...(total ? { total } : {}), ...(message ? { message } : {}) } });
      },
      canAsk: !!call.can.elicitation,
      ask: (key, message, schema) => this.#ask({ key, message, schema, params, call, args, signal: abort.signal }),
    };
    try {
      const result = await tool.run(args, context);
      if (abort.signal.aborted) return undefined;
      const wrong = check(tool.outputSchema, result, 'a kimenet');
      if (wrong.length) { this.log(`${tool.name}: a kimenet nem felel meg a sémának: ${wrong.join('; ')}`); return answer(`A(z) ${tool.name} eszköz válasza hibás alakú volt (${wrong[0]}).`, true); }
      return answer(result);
    } catch (e) {
      if (abort.signal.aborted) return undefined;
      if (e instanceof InputNeeded) {
        return { resultType: 'input_required', inputRequests: { [e.key]: { method: 'elicitation/create', params: e.params } }, requestState: this.#seal({ tool: tool.name, args: this.#print(args), key: e.key }), _meta: { [`${META}serverInfo`]: { name: this.info.name, version: this.info.version } } };
      }
      if (e.code && typeof e.code === 'string') return answer(`${e.message}${e.data?.said ? ` (${e.data.said})` : ''}`, true);
      this.log(`${tool.name}: ${e.stack}`);
      return answer(`Váratlan hiba: ${e.message}`, true);
    } finally { this.running.delete(m.id); }
  }

  /* ---- a question to the person, through the client's own window ---- */

  #print(args) { return crypto.createHash('sha256').update(JSON.stringify(args)).digest('base64url'); }

  // (the client brings this back with the answer: sealed, so that an answer cannot be moved to another question)
  #seal(about) {
    const body = Buffer.from(JSON.stringify({ ...about, id: crypto.randomUUID(), until: Date.now() + 30 * 60000 })).toString('base64url');
    return `${body}.${crypto.createHmac('sha256', this.stateKey).update(body).digest('base64url')}`;
  }

  #unseal(state) {
    const [body, mac] = String(state ?? '').split('.');
    const want = crypto.createHmac('sha256', this.stateKey).update(body ?? '').digest();
    const given = Buffer.from(mac ?? '', 'base64url');
    if (given.length !== want.length || !crypto.timingSafeEqual(given, want)) return null;
    const about = JSON.parse(Buffer.from(body, 'base64url').toString());
    if (about.until < Date.now() || this.used.has(about.id)) return null;
    return about;
  }

  /** @returns { action: 'accept' | 'decline' | 'cancel', content } – null when this client cannot ask */
  async #ask({ key, message, schema, params, call, args, signal }) {
    if (!call.can.elicitation) return null;
    const request = { mode: 'form', message, requestedSchema: schema };
    if (call.modern) {
      const about = params.inputResponses?.[key] ? this.#unseal(params.requestState) : null;
      if (!about || about.key !== key || about.tool !== params.name || about.args !== this.#print(args)) throw new InputNeeded(key, request);
      this.used.add(about.id);
      return params.inputResponses[key];
    }
    const id = `kerdes-${this.nextAsk++}`;
    return new Promise((resolve) => {
      const end = (r) => { signal.removeEventListener('abort', cancel); resolve(r ?? { action: 'cancel' }); };
      const cancel = () => { this.asked.delete(id); this.#send({ jsonrpc: '2.0', method: 'notifications/cancelled', params: { requestId: id } }); end(null); };
      signal.addEventListener('abort', cancel, { once: true });
      this.asked.set(id, end);
      const { mode, ...older } = request;
      this.#send({ jsonrpc: '2.0', id, method: 'elicitation/create', params: this.legacy.version >= '2025-11-25' ? request : older });
    });
  }
}
