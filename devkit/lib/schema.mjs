// The part of JSON Schema (2020-12) our tools use, checked strictly: what a tool is given, and what it gives back.
const TYPES = {
  object: (v) => v !== null && typeof v === 'object' && !Array.isArray(v),
  array: Array.isArray,
  string: (v) => typeof v === 'string',
  integer: Number.isSafeInteger,
  number: (v) => typeof v === 'number' && Number.isFinite(v),
  boolean: (v) => typeof v === 'boolean',
  null: (v) => v === null,
};
const KNOWN = new Set(['type', 'title', 'description', 'default', 'examples', 'enum', 'const', 'properties', 'required', 'additionalProperties', 'items',
  'minItems', 'maxItems', 'minLength', 'maxLength', 'pattern', 'minimum', 'maximum', 'format', '$schema']);

export function check(schema, value, where = '') {
  const problems = [];
  const at = where || 'a bemenet';
  const types = schema.type === undefined ? [] : [].concat(schema.type);
  if (types.length && !types.some((t) => TYPES[t](value))) return [`${at}: ${types.join(' vagy ')} kell`];
  if (schema.enum && !schema.enum.includes(value)) problems.push(`${at}: csak ezek egyike lehet: ${schema.enum.join(', ')}`);
  if ('const' in schema && value !== schema.const) problems.push(`${at}: csak „${schema.const}” lehet`);
  if (typeof value === 'string') {
    if (schema.minLength !== undefined && value.length < schema.minLength) problems.push(`${at}: legalább ${schema.minLength} karakter kell`);
    if (schema.maxLength !== undefined && value.length > schema.maxLength) problems.push(`${at}: legfeljebb ${schema.maxLength} karakter lehet`);
    if (schema.pattern && !new RegExp(schema.pattern, 'u').test(value)) problems.push(`${at}: nem megfelelő alakú`);
  }
  if (typeof value === 'number') {
    if (schema.minimum !== undefined && value < schema.minimum) problems.push(`${at}: legalább ${schema.minimum}`);
    if (schema.maximum !== undefined && value > schema.maximum) problems.push(`${at}: legfeljebb ${schema.maximum}`);
  }
  if (Array.isArray(value)) {
    if (schema.minItems !== undefined && value.length < schema.minItems) problems.push(`${at}: legalább ${schema.minItems} elem kell`);
    if (schema.maxItems !== undefined && value.length > schema.maxItems) problems.push(`${at}: legfeljebb ${schema.maxItems} elem lehet`);
    if (schema.items) value.forEach((v, i) => problems.push(...check(schema.items, v, `${where}[${i}]`)));
  } else if (TYPES.object(value)) {
    const props = schema.properties || {};
    for (const name of schema.required || []) if (!Object.hasOwn(value, name)) problems.push(`${where ? where + '.' : ''}${name}: hiányzik`);
    for (const [name, v] of Object.entries(value)) {
      const inner = `${where ? where + '.' : ''}${name}`;
      if (Object.hasOwn(props, name)) problems.push(...check(props[name], v, inner));
      else if (schema.additionalProperties === false) problems.push(`${inner}: ismeretlen mező`);
      else if (TYPES.object(schema.additionalProperties)) problems.push(...check(schema.additionalProperties, v, inner));
    }
  }
  return problems;
}

/** A schema this file can really check – a keyword it does not know would pass unnoticed. */
export function audit(schema, where = '#') {
  const problems = [];
  for (const key of Object.keys(schema)) if (!KNOWN.has(key)) problems.push(`${where}: ismeretlen kulcsszó: ${key}`);
  for (const t of [].concat(schema.type ?? [])) if (!TYPES[t]) problems.push(`${where}: ismeretlen típus: ${t}`);
  if ([].concat(schema.type ?? []).includes('object') && schema.additionalProperties === undefined) problems.push(`${where}: az additionalProperties nincs megadva`);
  for (const name of schema.required || []) if (!schema.properties?.[name]) problems.push(`${where}: a kötelező ${name} nincs leírva`);
  for (const [name, inner] of Object.entries(schema.properties || {})) problems.push(...audit(inner, `${where}/${name}`));
  if (schema.items) problems.push(...audit(schema.items, `${where}[]`));
  if (TYPES.object(schema.additionalProperties)) problems.push(...audit(schema.additionalProperties, `${where}/*`));
  return problems;
}
