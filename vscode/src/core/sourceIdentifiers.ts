const identifier = /^[_\p{ID_Start}][_\p{ID_Continue}]*/u;
const number = /^(?:0[xX][\da-fA-F']+(?:\.[\da-fA-F']*)?(?:[pP][+-]?[\d']+)?|(?:[\d']+(?:\.[\d']*)?|\.[\d']+)(?:[eE][+-]?[\d']+)?)[_\p{ID_Continue}]*/u;

// A conservative lexical filter, not a C++ name resolver. Values still come
// only from the selected DAP frame. Keep UTF-16 offsets and physical line numbers
// by scanning the original text, including comments and multiline raw strings.
export function sourceIdentifiers(source: string): ReadonlyMap<number, ReadonlySet<string>> {
  const lines = new Map<number, Set<string>>();
  let index = 0, line = 0, previous = '';
  function advance(end: number): void {
    for (; index < end; ++index) if (source[index] === '\n') ++line;
  }
  while (index < source.length) {
    const rest = source.slice(index), first = rest[0];
    if (!first) break;
    if (/\s/.test(first)) { advance(index + 1); continue; }
    if (rest.startsWith('//')) {
      let end = index + 2;
      while (end < source.length) {
        if (source[end] === '\n' && source[end - 1] !== '\\' && !(source[end - 1] === '\r' && source[end - 2] === '\\')) break;
        ++end;
      }
      advance(end); continue;
    }
    if (rest.startsWith('/*')) {
      const end = source.indexOf('*/', index + 2);
      advance(end < 0 ? source.length : end + 2); continue;
    }
    const raw = /^(?:u8|u|U|L)?R"([^ ()\\\t\r\n]{0,16})\(/.exec(rest);
    if (raw) {
      const end = source.indexOf(`)${raw[1] ?? ''}"`, index + raw[0].length);
      advance(end < 0 ? source.length : end + (raw[1]?.length ?? 0) + 2); previous = 'literal'; continue;
    }
    const quoted = /^(?:u8|u|U|L)?(["'])/.exec(rest);
    if (quoted) {
      let end = index + quoted[0].length;
      while (end < source.length) {
        if (source[end] === '\\') { end += source[end + 1] === '\r' && source[end + 2] === '\n' ? 3 : 2; continue; }
        if (source[end] === quoted[1]) { ++end; break; }
        if (source[end] === '\n') break;
        ++end;
      }
      advance(Math.min(end, source.length)); previous = 'literal'; continue;
    }
    const numeric = number.exec(rest);
    if (numeric) { advance(index + numeric[0].length); previous = 'literal'; continue; }
    const name = identifier.exec(rest)?.[0];
    if (name) {
      if (previous !== '.' && previous !== '->' && previous !== '::') {
        let names = lines.get(line);
        if (!names) lines.set(line, names = new Set());
        names.add(name);
      }
      advance(index + name.length); previous = 'identifier'; continue;
    }
    const pair = source.slice(index, index + 2);
    previous = pair === '->' || pair === '::' ? pair : first;
    advance(index + previous.length);
  }
  return lines;
}
