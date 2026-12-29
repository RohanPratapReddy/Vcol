/** The keys of a cluster are spread over so many slots. */
export const SLOTS = 16_384;

export type Mode = 'off' | 'files' | 'net';
export type Span = readonly [from: number, to: number];

export interface Copy {
  readonly name: string;
  readonly mine: boolean;
}

export interface Node {
  readonly id: string;
  readonly name: string;
  /** This file. */
  readonly mine: boolean;
  readonly spans: readonly Span[];
  readonly slots: number;
  readonly copies: readonly Copy[];
}

export interface Moving {
  readonly from: string;
  readonly to: string;
  readonly spans: readonly Span[];
}

export interface ClusterMap {
  readonly mode: Mode;
  readonly epoch: number;
  readonly nodes: readonly Node[];
  readonly moving: readonly Moving[];
  readonly gaps: readonly Span[];
}

/** Numbers that follow each other, as spans. */
function join(numbers: readonly number[]): Span[] {
  const out: [number, number][] = [];
  for (const n of [...numbers].sort((a, b) => a - b)) {
    const last = out[out.length - 1];
    if (last && last[1] + 1 === n) last[1] = n;
    else out.push([n, n]);
  }
  return out;
}

export const sizeOf = (spans: readonly Span[]): number => spans.reduce((n, [a, b]) => n + b - a + 1, 0);
export const spanWord = ([a, b]: Span): string => (a === b ? String(a) : `${a} to ${b}`);
export const spansWord = (spans: readonly Span[], most = 4): string => (spans.length ? spans.slice(0, most).map(spanWord).join(', ') + (spans.length > most ? ` and ${spans.length - most} more` : '') : 'none');

/** `CLUSTER INFO`: lines of `name:value`. */
export const infoOf = (text: string): ReadonlyMap<string, string> =>
  new Map(text.split(/\r?\n/).filter((l) => l.includes(':')).map((l) => [l.slice(0, l.indexOf(':')), l.slice(l.indexOf(':') + 1)]));

/** `CLUSTER NODES`: `id name [myself,]master - 0 0 epoch connected a-b .. [slot->-id]..`, copies as `id name slave id ..`. */
export function mapOf(info: ReadonlyMap<string, string>, text: string): ClusterMap {
  const mode = (info.get('cluster_mode') ?? 'off') as Mode;
  const nodes: Node[] = [];
  const copies = new Map<string, Copy[]>();
  const ways = new Map<string, { from: string; to: string; slots: number[] }>();
  for (const line of text.split('\n')) {
    const w = line.trim().split(' ');
    if (w.length < 8) continue;
    const [id, name, what] = [w[0]!, w[1]!, w[2]!];
    const mine = what.startsWith('myself,');
    if (what.endsWith('slave')) {
      copies.set(id, [...(copies.get(id) ?? []), { name, mine }]);
      continue;
    }
    const spans: Span[] = [];
    for (const x of w.slice(8)) {
      const move = /^\[(\d+)->-(.+)\]$/.exec(x);
      if (move) {
        const key = `${id} ${move[2]}`;
        const way = ways.get(key) ?? { from: id, to: move[2]!, slots: [] };
        way.slots.push(Number(move[1]));
        ways.set(key, way);
        continue;
      }
      const [a, b = a] = x.split('-').map(Number);
      if (a !== undefined && b !== undefined && Number.isInteger(a) && Number.isInteger(b)) spans.push([a, b]);
    }
    nodes.push({ id, name, mine, spans, slots: sizeOf(spans), copies: [] });
  }
  const gaps: Span[] = [];
  let next = 0;
  for (const [a, b] of nodes.flatMap((n) => n.spans).sort((x, y) => x[0] - y[0])) {
    if (a > next) gaps.push([next, a - 1]);
    next = Math.max(next, b + 1);
  }
  if (nodes.length && next < SLOTS) gaps.push([next, SLOTS - 1]);
  return {
    mode,
    epoch: Number(info.get('cluster_current_epoch') ?? 0),
    nodes: nodes.map((n) => ({ ...n, copies: copies.get(n.id) ?? [] })),
    moving: [...ways.values()].map((m) => ({ from: m.from, to: m.to, spans: join(m.slots) })),
    gaps,
  };
}

/** The spans of a node that lie between two slots. */
export const within = (spans: readonly Span[], [from, to]: Span): Span[] => spans.map(([a, b]): Span => [Math.max(a, from), Math.min(b, to)]).filter(([a, b]) => a <= b);

export const text = (s: string): string => `'${s.replaceAll("'", "''")}'`;

/** Why a node cannot be called that; null: it can. The same rule as in the engine. */
export function nodeNameProblem(s: string, taken: readonly string[]): string | null {
  if (!/^[a-z\d][a-z\d\-._]{0,47}$/i.test(s)) return 'A name has up to 48 letters (a to z), digits and - . _, and begins with a letter or a digit.';
  if (/^[\d.]+$/.test(s)) return 'A name is no number of a computer.';
  return taken.some((t) => t.toLowerCase() === s.toLowerCase()) ? `There is a ${s} in the cluster already.` : null;
}

/** HOST:PORT, a path there and the fingerprint of the key: what the engine takes as an address. */
export const addressOf = (host: string, path: string, print: string): string => `${host.trim()}/${path.trim().replace(/^\/+/, '')}#${print.replace(/\s/g, '').toLowerCase()}`;
export function addressProblem(host: string, path: string, print: string): string | null {
  if (!/^(\[[0-9a-f:]+\]|[^\s:/#]+):\d{1,5}$/i.test(host.trim())) return 'The computer is needed as name:port.';
  if (!path.trim() || /[#\p{Cc}]/u.test(path)) return 'The path of the file on that server is needed.';
  return /^[0-9a-f]{64}$/i.test(print.replace(/\s/g, '')) ? null : 'The fingerprint of a key has 64 digits, 0 to 9 and a to f.';
}
