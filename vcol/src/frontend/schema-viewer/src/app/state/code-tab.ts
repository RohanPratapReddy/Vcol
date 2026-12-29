import { computed, linkedSignal, signal } from '@angular/core';
import { FoundCommand, Look, Place, ProgramHead, ProgramKind, lineAt, lineStarts, spanOf, unitsOf } from '../data/code';
import type { OpenFile } from './files';

export type CodeKind = 'program' | 'commands' | 'query';

export interface StoredCommand extends FoundCommand {
  readonly number: number;
  readonly state: 'done' | 'waiting' | 'always';
  /** Why the last run ended here. */
  readonly failed?: string;
}

/** The commands of a .qvcol, as `vdb_code_text` gives them. */
export interface StoredText {
  readonly revision: number;
  readonly approved: boolean;
  readonly name: string;
  readonly text: string;
  readonly done: number;
  readonly waiting: number;
  readonly error: string | null;
  readonly commands: readonly StoredCommand[];
}

/** A command of the text as it stands now. */
export interface Row extends Place {
  readonly number: number;
  readonly kind: string;
  readonly from: number;
  readonly to: number;
  readonly last: number;
  readonly goes: 'vcol' | 'qvcol' | 'looks';
  readonly state: 'done' | 'waiting' | 'always';
  readonly failed?: string;
}

const LOOKS = /^(select|show|explain|describe|desc|values|use|set)\b/;
let numbers = 0;

/** Text with commands: a program, the commands of the file, or a query that nobody keeps. */
export class CodeTab {
  readonly id = `code-${++numbers}`;
  readonly name = signal('');
  readonly database = signal('');
  /** Of a program that was saved: how it is called there. */
  readonly stored = signal<string | null>(null);
  readonly text = signal('');
  readonly saved = signal('');
  /** The state of the .qvcol that the text was read from. */
  readonly revision = signal<number | null>(null);
  readonly keeping = signal(false);
  readonly problem = signal<string | null>(null);
  /** Somebody else has saved another text meanwhile; null inside: they took it away. */
  readonly theirs = signal<{ readonly text: string | null; readonly revision: number } | null>(null);
  readonly commands = signal<StoredText | null>(null);

  /** What "Remove done" has taken out, as long as nobody has changed the text since. */
  readonly removed = signal<{ readonly before: string; readonly after: string; readonly done: readonly number[] } | null>(null);
  readonly canTakeBack = computed(() => this.removed() !== null && !this.dirty() && this.saved() === this.removed()!.after);

  readonly caret = signal<readonly [from: number, to: number]>([0, 0]);
  /** A line, from 1, that the editor shall show. */
  readonly jump = signal<number | null>(null);
  readonly breaks = signal<ReadonlySet<number>>(new Set());
  /** Lines that a click would run, from 1. */
  readonly aim = signal<ReadonlySet<number>>(new Set());
  /** Where the editor stood when it was left. */
  scroll: readonly [left: number, top: number] = [0, 0];

  readonly look = signal<Look | null>(null);
  readonly lookedAt = signal('');
  /** What the engine said about the words of a line, by the text of the line: so it moves along with it. */
  readonly kinds = signal<ReadonlyMap<string, ReadonlyMap<number, string>>>(new Map());
  readonly names = signal<ReadonlyMap<string, string>>(new Map());

  readonly lines = computed(() => this.text().split('\n'));
  readonly starts = computed(() => lineStarts(this.text()));
  readonly fresh = computed(() => this.look() !== null && this.lookedAt() === this.text());
  readonly dirty = computed(() => this.kind !== 'query' && this.text() !== this.saved());
  readonly errors = computed(() => (this.fresh() ? this.look()!.errors : []));
  /** Names that nobody knows. The engine does not count views, nor what an earlier command of the same text makes. */
  readonly missing = computed(() => {
    if (!this.fresh() || !this.look()!.missing.length) return [];
    const known = new Set((this.file.contents().get(this.database())?.views ?? []).map((v) => v.toLowerCase()));
    for (const m of this.text().matchAll(/\bCREATE\s+(?:OR\s+REPLACE\s+)?(?:TEMP(?:ORARY)?\s+)?(?:TABLE|VIEW|FUNCTION|PROCEDURE)\s+(?:IF\s+NOT\s+EXISTS\s+)?"?([\p{L}\p{N}_$]+)/giu)) known.add(m[1]!.toLowerCase());
    return this.look()!.missing.filter((m) => !known.has(m.name.toLowerCase()));
  });
  readonly head = computed<ProgramHead | null>(() => this.look()?.head ?? null);
  readonly title = computed(() => this.name());

  readonly rows = computed<readonly Row[]>(() => {
    if (this.programKind && this.programKind !== 'script') return [];
    const text = this.text();
    const starts = this.starts();
    const stored = this.commands();
    if (stored && stored.text === text) {
      return stored.commands.map((c) => ({ ...this.place(text, starts, c), kind: c.kind, number: c.number, goes: c.stays ? 'looks' : (c.goes ?? 'vcol'), state: c.state, ...(c.failed ? { failed: c.failed } : {}) }));
    }
    if (!this.fresh()) return [];
    // the service keeps a done command as done wherever it stands, as long as it is the same letter by letter
    const known = new Map<string, StoredCommand[]>();
    if (stored) {
      const old = lineStarts(stored.text);
      for (const c of stored.commands) {
        const [a, b] = spanOf(stored.text, old, c);
        const key = stored.text.slice(a, b);
        known.set(key, [...(known.get(key) ?? []), c]);
      }
    }
    return this.look()!.commands.map((c, k) => {
      const at = this.place(text, starts, c);
      const same = known.get(text.slice(at.from, at.to))?.shift();
      const looks = same?.stays ?? LOOKS.test(c.kind);
      return { ...at, kind: c.kind, number: k + 1, goes: looks ? ('looks' as const) : (c.goes ?? 'vcol'), state: same?.state ?? (looks ? ('always' as const) : ('waiting' as const)), ...(same?.failed ? { failed: same.failed } : {}) };
    });
  });

  /** How to save it; the service of the programs sets this. */
  keep: () => Promise<boolean> = () => Promise.resolve(true);
  private timer = 0;

  constructor(
    readonly file: OpenFile,
    readonly kind: CodeKind,
    readonly programKind: ProgramKind | null,
    private readonly ask: (tab: CodeTab) => void,
  ) {}

  /** Whether `rows` belongs to the text as it stands now; a moment after each letter it does not. */
  readonly known = computed(() => this.fresh() || this.commands()?.text === this.text());

  /** For the words beside the lines: until the engine has looked again, those from before, moved along with their lines. */
  readonly shown = linkedSignal<{ known: boolean; rows: readonly Row[]; lines: readonly string[] }, readonly Row[]>({
    source: () => ({ known: this.known(), rows: this.rows(), lines: this.lines() }),
    computation: (now, was) => {
      if (now.known || !was) return now.rows;
      const more = now.lines.length - was.source.lines.length;
      if (!more) return was.value;
      let same = 0;
      while (same < now.lines.length && now.lines[same] === was.source.lines[same]) same++;
      return was.value.map((r) => (r.line > same + 1 || (r.line === same + 1 && was.source.lines[same] === now.lines[same + more]) ? { ...r, line: r.line + more } : r));
    },
  });

  private place(text: string, starts: readonly number[], c: Place): Place & { from: number; to: number; last: number } {
    const [from, to] = spanOf(text, starts, c);
    return { line: c.line, column: c.column, length: c.length, from, to, last: lineAt(starts, Math.max(from, to - 1)) + 1 };
  }

  /** The text of the person. Breakpoints go along with their lines. */
  write(text: string): void {
    const was = this.text();
    if (text === was) return;
    if (this.breaks().size) {
      const a = this.lines();
      const b = text.split('\n');
      let same = 0;
      while (same < a.length && same < b.length && a[same] === b[same]) same++;
      const more = b.length - a.length;
      if (more) this.breaks.update((all) => new Set([...all].map((l) => (l > same + 1 || (l === same + 1 && more > 0 && a[same] === b[same + more]) ? l + more : l)).filter((l) => l > 0 && l <= b.length)));
    }
    this.text.set(text);
    this.problem.set(null);
    clearTimeout(this.timer);
    this.timer = window.setTimeout(() => this.ask(this), text.length > 200_000 ? 1500 : 250);
  }

  /** Both the text and what is saved, as the file has it. */
  read(text: string, revision: number): void {
    this.saved.set(text);
    this.revision.set(revision);
    this.theirs.set(null);
    if (this.text() !== text) this.write(text);
    this.ask(this);
  }

  said(text: string, look: Look): void {
    const lines = text.split('\n');
    const kinds = new Map<string, Map<number, string>>();
    const names = new Map<string, string>();
    for (const w of look.words) {
      const line = lines[w.line - 1];
      if (line === undefined) continue;
      const at = unitsOf(line, w.column - 1);
      let mine = kinds.get(line);
      if (!mine) kinds.set(line, (mine = new Map()));
      mine.set(at, w.kind);
      if (!['keyword', 'number', 'text', 'comment', 'column', 'alias'].includes(w.kind)) names.set(line.slice(at, at + unitsOf(line.slice(at), w.length)).toLowerCase(), w.kind);
    }
    this.kinds.set(kinds);
    this.names.set(names);
    this.lookedAt.set(text);
    this.look.set(look);
  }

  toggle(line: number): void {
    this.breaks.update((all) => {
      const next = new Set(all);
      if (!next.delete(line)) next.add(line);
      return next;
    });
  }

  /** The commands that are marked; without a mark the one where the cursor stands. */
  readonly marked = computed<readonly Row[]>(() => {
    const [a, b] = this.caret();
    return this.rows().filter((r) => (a === b ? r.from <= a && a <= r.to + 1 : r.from < b && r.to > a));
  });

  /** What else has to end with it. */
  over: () => void = () => undefined;

  end(): void {
    clearTimeout(this.timer);
    this.over();
  }
}
