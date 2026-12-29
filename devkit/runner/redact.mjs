// What must not get into a log or a report: passwords, tokens, keys, a whole invitation. Applied before a line is
// written down, so that it is nowhere to be taken out of later.
const HIDDEN = '•••';
const RULES = [
  // a room link or code with its key: "#ABC123.Kx7…~meghívó"
  [/((?:#|\b)[A-Za-z0-9]{4,12})\.[A-Za-z0-9_-]{12,}(~[A-Za-z0-9_-]+)?/g, (all, code) => (/^#?\d+$/.test(code) ? all : `${code}.${HIDDEN}`)],
  [/~[A-Za-z0-9_-]{10,}/g, `~${HIDDEN}`],
  // name=value, "name": "value", --name value, NAME value (our own tools print TOKEN …, INVITE …)
  [/\b([A-Za-z0-9_]*(?:password|passwd|jelsz[oó]|secret|token|api[_-]?key|private[_-]?key|authorization|cookie)[A-Za-z0-9_]*|pin)("?\s*[:=]\s*"?)(?!\s)(?:Bearer\s+)?[^\s",;&]+/gi, `$1$2${HIDDEN}`],
  [/(--(?:password|token|secret|key|pin|invite)[= ])\S+/gi, `$1${HIDDEN}`],
  [/^(TOKEN|INVITE|DEVICE)\s+\S.*$/g, `$1 ${HIDDEN}`],
  [/\bBearer\s+[A-Za-z0-9._~+/-]+=*/g, `Bearer ${HIDDEN}`],
  [/\b(?:gh[pousr]_|github_pat_|sk-|xox[abp]-)[A-Za-z0-9_-]{16,}/g, HIDDEN],
  [/\beyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]+/g, HIDDEN],
  [/-----BEGIN [A-Z ]*PRIVATE KEY-----.*/g, `-----${HIDDEN}-----`],
  [/\b[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}\b/g, '•••@•••'],
];

/** A log line without what is nobody's business. File names, versions and numbers stay. */
export function redact(text) {
  let s = text;
  for (const [re, to] of RULES) s = s.replace(re, to);
  return s;
}
