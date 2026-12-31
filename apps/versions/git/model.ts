import { computed, signal } from '@angular/core';
import { pairs } from '../../../packages/common/ver/two-texts';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';

export interface Commit {
  readonly id: string;
  readonly parents: readonly string[];
  readonly name: string;
  readonly mail: string;
  readonly ms: number;
  readonly title: string;
  readonly text: string;
}
export type What = 'new' | 'changed' | 'gone' | 'moved' | 'copied';
export interface Changed {
  readonly path: string;
  readonly from?: string;
  readonly what: What;
  readonly add: number | null;
  readonly del: number | null;
}
export interface Branch {
  readonly name: string;
  readonly commit: string;
  /** So many others have to agree; 0: anybody may save into it. */
  readonly yes: number;
  readonly ahead: number;
  readonly behind: number;
}
export interface Desk {
  readonly path: string;
  readonly branch: string;
  readonly shows: string;
  readonly behind: boolean;
}
export interface Info {
  readonly id: string;
  readonly no: number;
  readonly main: string;
  readonly branches: readonly Branch[];
  readonly tags: readonly { readonly name: string; readonly commit: string }[];
  readonly desks: readonly Desk[];
  readonly packs: number;
  readonly bytes: number;
}
export interface Talk {
  readonly number: number;
  readonly title: string;
  readonly from: string;
  readonly into: string;
  readonly by: string;
  readonly ms: number;
  readonly state: 'open' | 'merged' | 'closed';
  readonly yes: number;
  readonly no: number;
  readonly words: number;
}
export interface Said {
  readonly by: string;
  readonly ms: number;
  readonly as?: 'yes' | 'no' | 'close' | 'open' | 'merged' | '';
  readonly text: string;
  readonly path?: string;
  readonly line?: number;
  readonly commit?: string;
}
export interface WholeTalk extends Talk {
  readonly said: readonly Said[];
  readonly commits: readonly Commit[];
  readonly may: boolean;
  readonly why: string;
}
export interface Conflict {
  readonly path: string;
  readonly base: string | null;
  readonly ours: string | null;
  readonly theirs: string | null;
  readonly text: string | null;
}
export type Answered = { readonly commit?: string; readonly nothing?: boolean; readonly conflicts?: readonly Conflict[] };
export interface Solved {
  readonly path: string;
  readonly text?: string;
  readonly take?: 'ours' | 'theirs';
}
/** One line of a difference; '@': a place begins. */
export interface DiffLine {
  readonly sign: ' ' | '+' | '-' | '@';
  readonly a: number;
  readonly b: number;
  readonly text: string;
}
export interface FileDiff {
  readonly path: string;
  readonly lines: readonly DiffLine[];
  readonly add: number;
  readonly del: number;
  /** It is no text. */
  readonly bytes: boolean;
}
const unquote = (s: string): string => (s.startsWith('"') ? new TextDecoder().decode(Uint8Array.from([...s.slice(1, -1).matchAll(/\\([0-7]{3})|\\(.)|([^\\])/gu)].flatMap((m) => (m[1] ? [parseInt(m[1], 8)] : [...new TextEncoder().encode(m[2] ? ({ n: '\n', t: '\t' }[m[2]] ?? m[2]) : m[3]!)])))) : s);
/** A patch as Git writes it, taken apart into files and lines. */
export function patchOf(patch: string): readonly FileDiff[] {
  const out: { path: string; lines: DiffLine[]; add: number; del: number; bytes: boolean }[] = [];
  let f: (typeof out)[number] | null = null;
  let [a, b, left, right] = [0, 0, 0, 0];
  for (const l of patch.split('\n')) {
    if (f && (left > 0 || right > 0) && /^[ +-]/.test(l)) {
      const sign = l[0] as ' ' | '+' | '-';
      f.lines.push({ sign, a: sign === '+' ? 0 : a, b: sign === '-' ? 0 : b, text: l.slice(1) });
      if (sign !== '+') (a++, left--);
      if (sign !== '-') (b++, right--);
      if (sign === '+') f.add++;
      if (sign === '-') f.del++;
      continue;
    }
    if (l.startsWith('diff --git ')) {
      const q = /^diff --git (?:"a\/.*"|a\/.*) ("b\/.*"|b\/.*)$/.exec(l)?.[1] ?? '';
      out.push((f = { path: unquote(q).replace(/^b\//, ''), lines: [], add: 0, del: 0, bytes: false }));
    } else if (f && l.startsWith('+++ ') && !l.endsWith('/dev/null')) f.path = unquote(l.slice(4).replace(/\t$/, '')).replace(/^b\//, '');
    else if (f && l.startsWith('rename to ')) f.path = unquote(l.slice(10));
    else if (f && l.startsWith('Binary files ')) f.bytes = true;
    else if (f && l.startsWith('@@')) {
      const m = /^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@/.exec(l);
      if (!m) continue;
      [a, left, b, right] = [Number(m[1]), Number(m[2] ?? 1), Number(m[3]), Number(m[4] ?? 1)];
      f.lines.push({ sign: '@', a: 0, b: 0, text: right > 1 ? `Lines ${b} to ${b + right - 1}` : `Line ${b}` });
    }
  }
  return out;
}
/** The same for two texts that are at hand, with three lines around each place. */
export function diffOf(path: string, was: string, now: string): FileDiff {
  const all = pairs(was, now);
  const near = new Uint8Array(all.length);
  all.forEach((p, k) => {
    if (!p.same) near.fill(1, Math.max(0, k - 3), Math.min(all.length, k + 4));
  });
  const lines: DiffLine[] = [];
  let [add, del] = [0, 0];
  for (let k = 0; k < all.length; k++) {
    if (!near[k]) continue;
    if (!k || !near[k - 1]) {
      let e = k;
      while (e < all.length && near[e]) e++;
      const nos = all.slice(k, e).map((p) => p.noB).filter(Boolean);
      lines.push({ sign: '@', a: 0, b: 0, text: nos.length > 1 ? `Lines ${nos[0]} to ${nos.at(-1)}` : `Line ${nos[0] ?? 1}` });
    }
    if (all[k]!.same) {
      lines.push({ sign: ' ', a: all[k]!.noA, b: all[k]!.noB, text: all[k]!.b! });
      continue;
    }
    // first all that is gone, then all that is new
    let e = k;
    while (e < all.length && !all[e]!.same) e++;
    for (const p of all.slice(k, e)) if (p.a !== null) (lines.push({ sign: '-', a: p.noA, b: 0, text: p.a }), del++);
    for (const p of all.slice(k, e)) if (p.b !== null) (lines.push({ sign: '+', a: 0, b: p.noB, text: p.b }), add++);
    k = e - 1;
  }
  return { path, lines, add, del, bytes: false };
}

export interface Lane {
  readonly at: number;
  /** Lines to the commits it stands on: [row there, lane there, lane whose colour it has]. */
  readonly to: readonly (readonly [number, number, number])[];
}
/** Which commit stands in which column. Commits are given newest first, each before those it stands on. */
export function lanes(all: readonly Commit[]): readonly Lane[] {
  const row = new Map(all.map((c, k) => [c.id, k]));
  const open: (string | null)[] = [];
  const lane = new Map<string, number>();
  for (const c of all) {
    let at = open.indexOf(c.id);
    if (at < 0) at = open.indexOf(null) < 0 ? open.length : open.indexOf(null);
    for (let k = 0; k < open.length; k++) if (open[k] === c.id) open[k] = null;
    lane.set(c.id, at);
    c.parents.forEach((p, n) => {
      if (open.includes(p) || !row.has(p)) return;
      const free = n === 0 ? at : open.indexOf(null) >= 0 && open.indexOf(null) !== at ? open.indexOf(null) : Math.max(open.length, at + 1);
      open[free] = p;
    });
    for (let k = 0; k < open.length; k++) open[k] ??= null;
  }
  return all.map((c) => ({ at: lane.get(c.id)!, to: c.parents.flatMap((p) => (row.has(p) ? [[row.get(p)!, lane.get(p)!, Math.max(lane.get(c.id)!, lane.get(p)!)] as const] : [])) }));
}
/** Newest first, but no commit before one that stands on it. */
export function inOrder(all: readonly Commit[]): readonly Commit[] {
  const by = new Map(all.map((c) => [c.id, c]));
  const wait = new Map<string, number>();
  for (const c of by.values()) for (const p of c.parents) wait.set(p, (wait.get(p) ?? 0) + 1);
  const ready = [...by.values()].filter((c) => !wait.get(c.id)).sort((a, b) => a.ms - b.ms);
  const out: Commit[] = [];
  while (ready.length) {
    const c = ready.pop()!;
    out.push(c);
    for (const p of c.parents) {
      wait.set(p, wait.get(p)! - 1);
      const q = by.get(p);
      if (!q || wait.get(p)) continue;
      const k = ready.findIndex((x) => x.ms > q.ms);
      ready.splice(k < 0 ? ready.length : k, 0, q);
    }
  }
  return out;
}
export const short = (id: string): string => id.slice(0, 7);

/** One folder with a history. */
export class Code {
  readonly info = signal<Info | null>(null);
  readonly files = signal(0);
  readonly commits = signal<readonly Commit[]>([]);
  readonly more = signal(false);
  readonly changed = signal<readonly Changed[]>([]);
  /** The work folder whose changes are looked at. */
  readonly desk = signal('');
  readonly talks = signal<readonly Talk[]>([]);
  readonly branch = signal('');
  readonly name: string;
  constructor(
    readonly link: Link,
    readonly place: Place,
    readonly folder: string,
  ) {
    this.name = nameOf(folder) || nameOf(place.path);
    this.desk.set(folder);
  }
  readonly main = computed(() => this.info()?.main ?? 'main');
  readonly open = computed(() => this.talks().filter((t) => t.state === 'open'));
  readonly now = computed(() => this.info()?.desks.find((d) => d.path === this.desk()) ?? null);
  tip(branch: string): string {
    return this.info()?.branches.find((b) => b.name === branch)?.commit ?? '';
  }
  guarded(branch: string): number {
    return this.info()?.branches.find((b) => b.name === branch)?.yes ?? 0;
  }
  commit(id: string): Commit | undefined {
    return this.commits().find((c) => c.id.startsWith(id));
  }
  namesAt(id: string): readonly string[] {
    const i = this.info();
    return i ? [...i.branches, ...i.tags].filter((r) => r.commit === id).map((r) => r.name) : [];
  }
  ask<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>, to?: Place, stop?: AbortSignal): Promise<R> {
    const r = this.link.git<R>(this.place, { folder: this.folder, ...q }, { to, stop });
    // Git keeps the title as the first line of the text: here the text is what follows it
    return q.do !== 'log' ? r : r.then((l) => (l as unknown as readonly Commit[]).map((c) => ({ ...c, text: c.text.startsWith(c.title) ? c.text.slice(c.title.length).trim() : c.text })) as unknown as R);
  }
  async load(): Promise<void> {
    const info = await this.ask<Info>({ do: 'info' });
    this.info.set(info);
    if (!info.branches.some((b) => b.name === this.branch())) this.branch.set(info.main);
    if (!info.desks.some((d) => d.path === this.desk())) this.desk.set(this.folder);
    const [logs, talks, changed, names] = await Promise.all([
      Promise.all(info.branches.map((b) => this.ask<readonly Commit[]>({ do: 'log', at: b.name, most: 500 }))),
      this.ask<readonly Talk[]>({ do: 'talks', closed: true, most: 500 }),
      this.ask<{ files: readonly Changed[] }>({ do: 'changed', desk: this.desk() }).then((c) => c.files, () => []),
      this.link.use<readonly { kind: string; path: string }[]>('fs', this.place, { do: 'walk', path: this.folder, most: 100_000 }).catch(() => []),
    ]);
    this.commits.set(inOrder([...new Map(logs.flat().map((c) => [c.id, c])).values()]));
    this.more.set(logs.some((l) => l.length >= 500));
    this.talks.set(talks);
    this.changed.set(changed);
    this.files.set(names.filter((n) => n.kind !== 'folder' && !n.path.includes('/.vgit/')).length);
  }
  read(at: string, path: string): Promise<{ readonly size: number; readonly text?: string; readonly base64?: string }> {
    return this.ask({ do: 'read', at, path, most: 16_000_000 });
  }
  /** A file as it lies in a work folder now; null: it is no text. */
  async lying(path: string): Promise<string | null> {
    const b = await this.link.useBytes('fs', this.place, { do: 'read', path: `${this.desk() === '/' ? '' : this.desk()}/${path}` });
    return b.includes(0) ? null : new TextDecoder().decode(b);
  }
}
