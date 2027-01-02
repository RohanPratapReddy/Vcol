import { computed, signal, untracked } from '@angular/core';
import { Kind, ending, kindOf } from '../data';
import type { Shell } from '../frame/shell';
import { ask, askText } from '../ui/ask';
import { CODE, VcolError, messageOf } from '../wire/connection';
import { Link, Place, Program, ViewKind, nameOf } from '../wire/link';

/** The ways to look at a file. */
export type Way = 'read' | 'source' | 'both' | 'text' | 'pages' | 'slides' | 'picture' | 'sound' | 'film' | 'table' | 'hex' | 'entropy';
/** How somebody wants files to be shown at first. The hub sets it; an app by itself leaves it. */
export interface Taste {
  readonly first: Partial<Readonly<Record<Kind, Way>>>;
  readonly signs: boolean;
  readonly wraps: boolean;
  readonly per: 8 | 16 | 32;
  readonly letters: string;
}
export const taste = signal<Taste>({ first: {}, signs: false, wraps: true, per: 16, letters: 'ascii' });
export const WAYS: Readonly<Record<Way, string>> = { read: 'Read', source: 'Source', both: 'Both', text: 'Text', pages: 'Pages', slides: 'Slides', picture: 'Picture', sound: 'Sound', film: 'Film', table: 'Table', hex: 'Hex', entropy: 'Entropy' };

/** What an app says about the files that it shows: where they lie, and what saving means there. */
export interface Keeper {
  readonly app: 'archive' | 'fs' | 'versions' | 'hub';
  /** The file of Vcol that holds them. */
  readonly holds: string;
  /** Said beside "Save". */
  readonly saves: string;
  /** Said before single bytes are saved: what stays as it was. */
  readonly keeps: readonly [string, string];
  /** null: it can be changed; else why not. */
  readonly why: () => string | null;
  /** Goes to a folder above, by its number in `path`. */
  readonly up?: (k: number) => void;
  /** Takes the file out, to a folder of the computer. */
  readonly takeOut?: (v: Viewed) => unknown;
  /** Another file beside this one: -1 before, 1 behind. */
  readonly beside?: (v: Viewed, way: number) => void;
  /** "3 of 41". */
  readonly which?: (v: Viewed) => string;
  readonly saved?: (v: Viewed) => void;
  /** It is an older state of a file: what is said about it, and what can be done. */
  readonly older?: { readonly said: string; readonly acts: readonly (readonly [string, () => unknown])[] };
}

export interface State {
  readonly change: boolean;
  readonly changed: boolean;
  readonly undo?: unknown;
  readonly redo?: unknown;
  readonly outside?: boolean;
  readonly why?: string | null;
}

/** One file that is open in a viewer of the service. Its answers come one after the other. */
export class Session<S extends State = State> {
  readonly state = signal<S | null>(null);
  view = 0;
  constructor(private readonly link: Link) {}
  async open(o: Parameters<Link['viewOpen']>[0]): Promise<void> {
    const r = await this.link.viewOpen<S>(o);
    this.view = r.view;
    this.state.set(r.state);
  }
  ask<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>, to?: Place, stop?: AbortSignal): Promise<R> {
    return this.link.view<R>(this.view, q, to, stop);
  }
  /** A question that answers with the state behind it. */
  async do<R extends Partial<S>>(q: { readonly do: string } & Readonly<Record<string, unknown>>): Promise<R> {
    const r = await this.ask<R>(q);
    if (r && 'changed' in r) this.state.update((s) => ({ ...s!, ...r }));
    return r;
  }
  close(): void {
    if (this.view) void this.link.viewClose(this.view, true).catch(() => undefined);
    this.view = 0;
    this.state.set(null);
  }
}

const TEXTS: readonly Kind[] = ['text', 'table', 'program', 'other'];
function waysOf(k: Kind, name: string): readonly Way[] {
  switch (k) {
    case 'markdown': return ['read', 'source', 'both', 'hex'];
    case 'document': return ending(name) === 'docx' ? ['pages', 'text', 'hex'] : ['pages', 'hex'];
    case 'pdf': return ['pages', 'text', 'hex'];
    case 'slides': return ['slides', 'hex'];
    case 'picture': return ['picture', 'hex'];
    case 'sound': return ['sound', 'hex'];
    case 'film': return ['film', 'hex'];
    case 'table': return ending(name) === 'parquet' ? ['table', 'hex'] : ['table', 'text', 'hex'];
    case 'sheet': return /^xls[xm]$/.test(ending(name)) ? ['table', 'hex'] : ['hex', 'entropy'];
    case 'text': return ending(name) === 'json' ? ['table', 'text', 'hex'] : ['text', 'hex'];
    default: return ['hex', 'entropy'];
  }
}

/** A file that a tab shows. It lives as long as the tab, so nothing typed is lost when another tab is looked at. */
export class Viewed {
  readonly name: string;
  readonly kind = signal<Kind>('other');
  readonly way = signal<Way>('hex');
  readonly ways = computed<readonly Way[]>(() => {
    const w = waysOf(this.kind(), this.name).filter((x) => x !== 'table' || !this.plain());
    return this.entropy() && !w.includes('entropy') ? [...w, 'entropy'] : w;
  });
  readonly entropy = signal(false);
  /** Its name says that it is a table, and what is in it does not. */
  readonly plain = signal(false);
  /** How a table is read, when the person has said it. */
  reads: Readonly<Record<string, unknown>> = {};
  readonly change = signal(false);
  readonly problem = signal('');
  /** A file of Vcol that cannot be read as one; what is said about it. */
  readonly damaged = signal('');
  /** The service of a viewer needs to be there first. */
  readonly ready = signal(false);
  /** More of the same file at once: letters, bytes, pages. */
  readonly text: Session<TextState>;
  readonly hex: Session<HexState>;
  readonly paper: Session<PaperState>;
  readonly pdf: Session<PdfState>;
  readonly notes: Session<NoteState>;
  readonly data: Session<DataState>;
  private readonly began = new Map<ViewKind, Promise<void>>();
  /** What the right pane shows besides; set by the page that is shown. */
  readonly at = signal(0);
  /** The page that takes it to another program is shown instead. */
  readonly openIn = signal(false);
  /** The same for saving it as another kind. */
  readonly saveAs = signal(false);
  readonly unsaved = computed(() => this.sessions().some((s) => s.state()?.changed));
  /** What each way of looking says at the bottom; the one that is shown counts. */
  private readonly says = signal<{ readonly hex?: string; readonly entropy?: string; readonly rest?: string }>({});
  readonly status = computed(() => {
    const w = this.way();
    return this.says()[w === 'hex' || w === 'entropy' ? w : 'rest'] ?? '';
  });
  private sessions(): readonly Session[] {
    return [this.text, this.hex, this.paper, this.pdf, this.notes, this.data] as readonly Session[];
  }
  tell(text: string, of: 'hex' | 'entropy' | 'rest' = 'rest'): void {
    if (untracked(this.says)[of] !== text) this.says.update((s) => ({ ...s, [of]: text }));
  }
  /** The program of somebody else that this file needs. */
  readonly other = signal<(Outside & { readonly of: Program; readonly took?: number }) | null>(null);

  constructor(
    readonly link: Link,
    readonly shell: Shell,
    readonly place: Place,
    /** Its way inside `place`; '': `place` itself. */
    readonly inside: string,
    /** What stands above the page. */
    readonly path: readonly string[],
    readonly keeper: Keeper,
    readonly bytes: number,
    readonly mtime = 0,
  ) {
    // "@7:" before it: the version
    this.name = nameOf(inside.replace(/^@\d+:/, '') || place.path);
    this.text = new Session(link);
    this.hex = new Session(link);
    this.paper = new Session(link);
    this.pdf = new Session(link);
    this.notes = new Session(link);
    this.data = new Session(link);
  }

  /** Looks what it is. Its name says it for media; else what is in it counts more. */
  async begin(want?: Way): Promise<void> {
    let k = kindOf(this.name);
    if (!['picture', 'sound', 'film', 'slides'].includes(k) && !(k === 'document' && ending(this.name) !== 'docx')) {
      try {
        const s = await this.link.viewKind(this.place, this.inside);
        if (s.kind === 'text' && !TEXTS.includes(k) && k !== 'markdown') k = 'text';
        else if (s.kind === 'text' && (k === 'other' || k === 'program')) k = 'text';
        else if (s.kind === 'pdf') k = 'pdf';
        else if (s.kind === 'docx') k = 'document';
        else if (s.kind === 'markdown') k = 'markdown';
        else if (s.kind === 'vcol') k = 'vcol';
        else if (s.kind === 'binary' && TEXTS.concat('markdown').includes(k)) k = 'other';
      } catch (e) {
        if (e instanceof VcolError && e.code === CODE.LOST) throw e;
        // then its name has to do
      }
    }
    if (!this.inside && /\.vcolx?$/i.test(this.name)) await this.intact(k === 'vcol');
    // a table is opened to see whether it is one: a .json can be anything
    if (['table', 'sheet', 'text'].includes(k) && waysOf(k, this.name).includes('table') && (!want || want === 'table')) await this.session('data').catch(() => this.plain.set(true));
    this.kind.set(k);
    if (want === 'entropy') this.entropy.set(true);
    // one record in a .json is mostly settings, not a table
    const alone = k === 'text' && !this.plain() && (this.data.state()?.rows ?? 0) < 2;
    const way = want ?? (k === 'text' && !alone && this.data.state() ? undefined : (taste().first[k] ?? (alone ? 'text' : undefined)));
    this.way.set(way && this.ways().includes(way) ? way : this.ways()[0]!);
    this.ready.set(true);
  }

  /** A file of Vcol that is cut off or damaged is not shown as bytes without a word. */
  private async intact(begins: boolean): Promise<void> {
    const w = await this.link.use<{ what: string }>('places', this.place, { do: 'what' }).catch(() => null);
    if (w?.what !== 'other') return;
    this.damaged.set(begins ? 'It begins as a file of Vcol, but what belongs to it is missing or damaged. It may have been cut off while it was copied.' : 'Its name says that it is a file of Vcol, but it does not begin as one.');
    this.shell.note(this.damaged(), 'Go back to a kept version of the file, or take another copy of it.', this.name);
  }

  /** The session of a viewer; opened when it is wanted for the first time. */
  session(kind: ViewKind, password?: string): Promise<void> {
    let p = this.began.get(kind);
    if (!p) {
      const s = { text: this.text, hex: this.hex, docx: this.paper, pdf: this.pdf, markdown: this.notes, data: this.data }[kind] as Session;
      p = s.open({ at: this.place, inside: this.inside || undefined, kind, change: this.keeper.why() === null, password, ...(kind === 'data' && Object.keys(this.reads).length ? { more: this.reads } : {}) });
      p.catch(() => this.began.delete(kind));
      this.began.set(kind, p);
    }
    return p;
  }

  /** It lies on a drive that is only looked at so far: writing asks first. */
  waits(): boolean {
    return !!this.link.drives?.looks(this.place);
  }

  /** Begins to write. What was opened only to look at is opened once more, for changes. */
  async write(s: Session, kind: ViewKind): Promise<boolean> {
    if (this.keeper.why() === null && this.link.drives && !(await this.shell.try(() => this.link.drives!.ask(this.place)))) return false;
    if (s.state()?.change === false && this.keeper.why() === null && !(await this.shell.try(() => this.throwAway(s, kind).then(() => true)))) return false;
    if (s.state()?.change === false) {
      this.shell.say(`${this.name} can only be looked at`);
      return false;
    }
    this.change.set(true);
    return true;
  }

  /** "Change" is on, for the app and for the drive that it lies on. */
  open(): boolean {
    return this.keeper.why() === null && !this.waits();
  }
  /** Lets it be written without a second switch. What can only be looked at stays so, without a word. */
  async writable(s: Session, kind: ViewKind): Promise<void> {
    if (s.state()?.change === false) await this.throwAway(s, kind).catch(() => undefined);
    if (s.state()?.change && this.open()) this.change.set(true);
  }
  /** Somebody types, but only looks so far. */
  onlyLooks(s: Session, kind: ViewKind): void {
    const no = this.keeper.why();
    const mode = this.shell.use()?.mode;
    if (no === null) this.shell.say(`You are only looking at ${this.name}`, 'Change', () => void this.write(s, kind));
    else if (mode?.turn && !mode.change() && !this.keeper.older && !/\.vcolx?$/i.test(this.name)) this.shell.say(`You are only looking at ${this.name}`, mode.words[1], () => mode.turn(true));
    else this.shell.say(no);
  }

  sessionOf(way: Way): Session | null {
    const k = this.kind();
    if (way === 'hex') return this.hex;
    if (way === 'table') return this.data;
    if (k === 'markdown') return this.notes;
    if (way === 'text' && (k === 'text' || k === 'table')) return this.text;
    if (way === 'pages') return k === 'pdf' ? this.pdf : k === 'document' ? this.paper : null;
    return null;
  }

  /** true: it is saved, or there was nothing. */
  async save(s: Session, more: Readonly<Record<string, unknown>> = {}): Promise<boolean> {
    const no = this.keeper.why();
    if (no !== null) {
      this.shell.say(no);
      return false;
    }
    try {
      await s.do({ do: 'save', ...more });
    } catch (e) {
      if (!(e instanceof VcolError)) throw e;
      if (e.code !== CODE.CONFLICT && !('signature' in more) && !/sign|names|links/.test(e.message)) {
        this.shell.fail(e);
        return false;
      }
      const signed = /sign/.test(e.message);
      const k = await ask(this.shell, `Save ${this.name}?`, [messageOf(e), signed ? 'After saving the signature covers only the older state.' : 'What the others wrote is gone when you save yours in its place.'], [['Do not save', true], ['Save anyway']]);
      if (k !== 1) return false;
      try {
        await s.do({ do: 'save', ...more, anyway: true, links: true });
      } catch (x) {
        this.shell.fail(x);
        return false;
      }
    }
    this.shell.say(`${this.name} is saved`);
    this.renew(s);
    this.keeper.saved?.(this);
    return true;
  }
  /** After a save the other ways to look at it show the old bytes: they open anew when they are wanted. */
  private renew(saved: Session): void {
    for (const [kind, s] of [['text', this.text], ['hex', this.hex], ['docx', this.paper], ['pdf', this.pdf], ['markdown', this.notes], ['data', this.data]] as const) {
      if ((s as Session) === saved || !s.view || s.state()?.changed) continue;
      s.close();
      this.began.delete(kind);
    }
  }
  async throwAway(s: Session, kind: ViewKind): Promise<void> {
    s.close();
    this.began.delete(kind);
    await this.session(kind);
  }

  async leaving(): Promise<boolean> {
    if (this.unsaved()) {
      const k = await ask(this.shell, `Close ${this.name}?`, ['There are changes that are not saved.'], [['Stay'], ['Throw my changes away'], ['Save', true]]);
      if (k < 1) return false;
      if (k === 2) for (const s of this.sessions()) if (s.state()?.changed && !(await this.save(s))) return false;
    }
    this.end();
    return true;
  }
  end(): void {
    for (const s of this.sessions()) s.close();
    this.began.clear();
    for (const f of this.ends) f();
  }
  readonly ends: (() => void)[] = [];

  /** All of its bytes, for what the browser shows itself. */
  async whole(most: number): Promise<Uint8Array<ArrayBuffer>> {
    if (this.bytes > most) throw new VcolError(CODE.LIMIT, 'It is too large to be shown in the page. Take it out, or open it with another program.');
    return this.link.useBytes('file', this.place, { do: 'read', ...(this.inside ? { inside: this.inside } : {}) });
  }
  pick(o: { readonly title: string; readonly word?: string; readonly value?: string; readonly note?: string; readonly button?: string; readonly secret?: boolean }): Promise<string | undefined> {
    return askText(this.shell, o);
  }
  /** Whether the program of somebody else is there and switched on. */
  program(p: Program): Promise<Outside> {
    return this.link.outside<readonly Outside[]>(p, 'state').then((all) => all[p === 'office' ? 0 : 1]!);
  }
}

export interface Outside {
  readonly name: string;
  readonly found: boolean;
  readonly on: boolean;
  readonly version: string | null;
  readonly site: string;
}
export interface TextState extends State {
  readonly size: number;
  readonly as: string;
  readonly sure: boolean;
  readonly also: readonly string[];
  readonly mark: boolean;
  readonly ends: string;
  readonly tabs: boolean;
  readonly lines: number;
  readonly all: boolean;
}
export interface DataState extends State {
  readonly format: string;
  readonly rows: number;
  readonly columns: readonly { readonly name: string; readonly type: string }[];
  readonly separator?: string;
  readonly header?: boolean;
  readonly as?: string;
  readonly sheet?: string;
  readonly sheets?: readonly string[];
  /** It can find and replace. */
  readonly finds?: boolean;
  readonly wrong?: readonly { readonly row: number; readonly column: string; readonly why: string }[];
}
export interface HexState extends State {
  readonly size: number;
  readonly own: boolean;
}
export interface NoteState extends State {
  readonly bytes: number;
  readonly lines: number;
  readonly mark: boolean;
  readonly ends: string;
  readonly as: string;
  readonly guess: string | null;
  readonly wrong: number | null;
}
export interface PaperState extends State {
  readonly signed: boolean;
  readonly macros: boolean;
  readonly title: string;
  readonly author: string;
  readonly words: number;
  readonly pages: number;
}
export interface PdfState extends State {
  readonly signed: boolean;
  readonly locked: boolean;
  readonly repaired: boolean;
  readonly form: boolean;
  readonly pages: number;
  readonly title: string;
  readonly author: string;
  readonly version: string;
}
