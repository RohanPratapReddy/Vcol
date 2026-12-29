import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { Fault, KINDS, Look, ProgramInfo, ProgramKind, bare, firstText, nameWord, only, storing } from '../data/code';
import { count, plural } from '../data/format';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';
import { DO } from '../wire/messages';
import { CodeTab, Row, StoredText } from './code-tab';
import type { OpenFile } from './files';
import { Prefs } from './prefs';
import { Break, RunCommand, RunState, Runner, Start, StepWord } from './runner';
import { Workspace } from './workspace';

/** What a run button was meant for. `next` begins as all of them and stands still after the first. */
export type How = 'all' | 'selected' | 'next' | 'debug';

/** A program that needs values before it can be tried. */
export interface Calling {
  readonly tab: CodeTab;
  readonly program: ProgramInfo;
  readonly how: How;
}

export interface Mark {
  readonly word: string;
  readonly look: 'good' | 'warn' | 'bad' | 'mid';
}

export interface Problem {
  readonly tab: CodeTab;
  readonly line: number;
  readonly text: string;
}

const NAMES: Readonly<Record<ProgramKind, string>> = { trigger: 'new_trigger', function: 'new_function', procedure: 'new_procedure', script: 'new_script' };
/** The end of a program is stored without its semicolon. */
const plain = (s: string): string => s.replace(/[\s;]+$/, '');
/** The file with the programs, beside the one with the data. */
export const qvcol = (f: OpenFile): string => f.name.replace(/\.vcol$/, '.qvcol');
const notApproved = (f: OpenFile): string => `The programs of this file are not approved on ${f.far ? f.folderName : 'this computer'}, so nothing of them runs.`;

/** Programs and commands: opening, saving, running. */
@Injectable({ providedIn: 'root' })
export class Code {
  private readonly link = inject(Connection);
  private readonly work = inject(Workspace);
  private readonly prefs = inject(Prefs);
  private readonly files = this.work.files;

  readonly runner = new Runner(this.link, this.files);
  /** false: a test run, of which nothing is saved. Every start of the app begins with it. */
  readonly real = signal(false);
  /** The tab that the run was started from. */
  readonly origin = signal<CodeTab | null>(null);
  readonly calling = signal<Calling | null>(null);
  readonly renaming = signal<{ readonly file: OpenFile; readonly program: ProgramInfo } | null>(null);
  /** A done command runs once more: that is one question, and it cannot be looked into. */
  readonly running = signal(false);
  private readonly clock = signal(Date.now());
  private readonly seen = new Set<string>();
  private queries = 0;

  /** The tab with commands or a program, but no query: that has its own buttons. */
  readonly tab = computed(() => {
    const t = this.work.area() === 'work' ? this.work.code() : null;
    return t && t.kind !== 'query' ? t : null;
  });
  readonly busy = computed(() => this.runner.going() || this.running());

  readonly problems = computed<readonly Problem[]>(() =>
    this.work.tabs().flatMap((t) =>
      t instanceof CodeTab && t.kind !== 'query'
        ? [...t.errors().map((e: Fault) => ({ tab: t, line: e.line, text: e.message })), ...t.missing().map((m) => ({ tab: t, line: m.line, text: `There is no ${m.kind} ${m.name} in this file.` }))]
        : [],
    ),
  );

  readonly left = computed(() => (this.runner.paused() ? Math.max(0, Math.min(this.runner.paused()!.left, Math.ceil((this.runner.until() - this.clock()) / 1000))) : 0));

  /** The right end of the status bar, while text is open or something runs. */
  readonly status = computed(() => {
    const s = this.runner.now();
    if (this.running()) return 'Real run';
    if (this.runner.going()) {
      const word = this.runner.start()?.trial ? 'Test run' : 'Real run';
      if (s?.state === 'paused') {
        const t = this.left();
        const clock = `${Math.floor(t / 60)}:${String(t % 60).padStart(2, '0')}`;
        return s.trial ? `Test run paused. Stops and undoes itself in ${clock}` : `Real run paused. Stops in ${clock}`;
      }
      return s?.pausing ? `${word}. Pausing after this command` : `${word} going on`;
    }
    const t = this.tab();
    if (!t) return null;
    if (t.keeping()) return `${t.name()}: saving`;
    if (t.dirty()) return `${t.name()}: not saved`;
    const mode = this.real() ? 'Real run' : 'Test run mode';
    if (t.kind === 'commands') {
      const c = t.commands();
      if (!c) return mode;
      if (c.done) return `${mode}: ${c.done} of ${c.done + c.waiting} done`;
      return c.waiting ? `${mode}: ${c.waiting} ${c.waiting === 1 ? 'command waits' : 'commands wait'}` : mode;
    }
    return `${mode}. Ready.`;
  });

  constructor() {
    let shown = '';
    setInterval(() => {
      if (this.runner.paused()) this.clock.set(Date.now());
    }, 250);
    this.files.listen((f) => void this.refresh(f));
    this.files.programsMoved = (f) => void this.refresh(f);
    effect(() => {
      for (const f of this.files.open()) {
        const p = f.programs();
        if (!p || this.seen.has(f.key)) continue;
        this.seen.add(f.key);
        if (p.approved || untracked(() => this.files.fixed(f))) continue;
        untracked(() => {
          // only when the file has just been opened: nobody is taken away from their work
          this.files.active.set(f);
          this.work.area.set('approval');
        });
      }
    });
    // where a run stands still is where somebody wants to look
    effect(() => {
      const call = this.runner.paused()?.calls[0];
      if (!call) return;
      const f = this.runner.file();
      if (!f) return;
      untracked(() => {
        const p = f.programs()?.objects.find((x) => x.kind === call.kind && x.name.toLowerCase() === call.name.toLowerCase());
        if (p) this.openProgram(f, p).jump.set(call.line);
      });
    });
    effect(() => {
      const f = this.runner.file();
      if (f && !this.files.open().includes(f)) untracked(() => this.runner.forget());
      for (const old of this.seen) if (!this.files.open().some((x) => x.key === old)) this.seen.delete(old);
    });
    effect(() => {
      const s = this.runner.now();
      const f = this.runner.file();
      // a real run has changed something, perhaps in another place than the pages have heard of
      if (s?.run && s.state === 'done' && !s.trial && f) untracked(() => void this.files.refresh(f, null));
    });
    effect(() => {
      const run = this.runner.paused()?.run;
      if (!run || run === shown) return; // once for each run: who closes it does not want it back with every step
      shown = run;
      // in a narrow window it would cover the text
      if (matchMedia('(min-width: 901px)').matches) untracked(() => this.work.detailsOpen.set(true));
    });
    effect(() => {
      const breaks = this.breaks();
      if (untracked(this.runner.going)) void this.runner.breaks(breaks);
    });
  }

  /** The file has changed: what is not being written shows its new state. */
  private async refresh(f: OpenFile): Promise<void> {
    const p = f.programs();
    for (const t of this.work.tabs()) {
      if (!(t instanceof CodeTab) || t.file !== f || t.keeping()) continue;
      if (t.kind === 'commands') await this.loadCommands(t);
      else if (t.kind === 'program' && p && t.stored() !== null) {
        const now = this.find(t);
        if (now?.text === undefined) {
          if (!now) t.problem.set(`${t.stored()} is not in the file any more. Save puts it there again.`);
          continue;
        }
        if (plain(bare(now.kind, now.text)) === plain(t.saved())) t.revision.set(p.revision);
        else if (!t.dirty()) t.read(bare(now.kind, now.text), p.revision);
        // with changes of their own the person hears of it when they save: the revision has stayed behind
      }
    }
  }

  find(t: CodeTab): ProgramInfo | null {
    return t.file.programs()?.objects.find((x) => x.kind === t.programKind && x.name === t.stored() && x.database === t.database()) ?? null;
  }

  private tabOf(file: OpenFile, kind: CodeTab['kind'], programKind: ProgramKind | null, database: string, name: string): CodeTab {
    const t = new CodeTab(file, kind, programKind, (x) => void this.look(x));
    t.name.set(name);
    t.database.set(database);
    t.keep = () => this.save(t);
    return t;
  }

  private async look(t: CodeTab): Promise<void> {
    const text = t.text();
    try {
      const said = await this.files.within<Look>(t.file, t.database(), DO.CODE_LOOK, text);
      if (said && t.text() === text) t.said(text, said);
    } catch (e) {
      if (!(e instanceof VcolError && e.quiet)) t.problem.set(messageOf(e));
    }
  }

  /* ---- opening */

  openProgram(file: OpenFile, p: ProgramInfo): CodeTab {
    let t = this.work.tabs().find((x): x is CodeTab => x instanceof CodeTab && x.file === file && x.programKind === p.kind && x.stored() === p.name && x.database() === p.database);
    if (!t) {
      t = this.tabOf(file, 'program', p.kind, p.database, p.name);
      t.stored.set(p.name);
      t.read(bare(p.kind, p.text ?? ''), file.programs()?.revision ?? 0);
      this.work.add(t);
    } else this.work.show(t);
    return t;
  }

  newProgram(file: OpenFile, kind: ProgramKind, text?: string): CodeTab {
    const database = this.databaseOf(file);
    const taken = new Set([...(file.programs()?.objects ?? []).map((o) => o.name), ...this.work.tabs().filter((t) => t instanceof CodeTab).map((t) => t.name())]);
    let name = NAMES[kind];
    for (let k = 2; taken.has(name); k++) name = `${NAMES[kind]}_${k}`;
    const t = this.tabOf(file, 'program', kind, database, name);
    const table = this.work.tab()?.name ?? file.contents().get(database)?.tables[0]?.name ?? 'a_table';
    t.revision.set(file.programs()?.revision ?? 0);
    t.write(text ?? firstText(kind, name, table));
    this.work.side.set('programs');
    this.work.add(t);
    return t;
  }

  databaseOf(file: OpenFile): string {
    const t = this.work.tab();
    if (t?.file === file) return t.database;
    const c = this.work.code();
    if (c?.file === file && c.database()) return c.database();
    return file.databases()?.[0]?.name ?? '';
  }

  openCommands(file: OpenFile): CodeTab {
    const there = this.work.tabs().find((x): x is CodeTab => x instanceof CodeTab && x.file === file && x.kind === 'commands');
    if (there) {
      this.work.show(there);
      return there;
    }
    // where commands begin that name no database: in the first one, as everywhere in Vcol
    const t = this.tabOf(file, 'commands', null, file.databases()?.[0]?.name ?? '', 'commands');
    this.work.add(t);
    void this.loadCommands(t);
    return t;
  }

  /** `shown`: as a tab; else the caller has a place for it. */
  newQuery(file: OpenFile, text = '', shown = true): CodeTab {
    const t = this.tabOf(file, 'query', null, this.databaseOf(file), `Query ${++this.queries}`);
    if (text) t.write(text);
    if (shown) this.work.add(t);
    return t;
  }

  private async loadCommands(t: CodeTab): Promise<void> {
    let now: StoredText;
    try {
      now = (await this.files.within<StoredText>(t.file, t.database(), DO.CODE_TEXT, JSON.stringify({ do: 'get' })))!;
    } catch (e) {
      if (e instanceof VcolError && e.quiet) return;
      if (!(e instanceof VcolError && e.code === CODE.NOTFOUND)) {
        t.problem.set(messageOf(e));
        return;
      }
      const p = t.file.programs();
      now = { revision: p?.revision ?? 0, approved: p?.approved ?? true, name: 'main', text: '', done: 0, waiting: 0, error: null, commands: [] };
    }
    if (t.keeping()) return;
    const clean = !t.dirty();
    const same = now.text === t.saved();
    if (!same && !clean) return; // told when they save
    t.commands.set(now);
    if (same) t.revision.set(now.revision);
    else t.read(now.text, now.revision);
    if (!t.look()) void this.look(t);
  }

  /* ---- saving */

  /** `over`: whatever is there now is replaced. */
  async save(t: CodeTab, over = false): Promise<boolean> {
    if (t.keeping() || t.kind === 'query') return true;
    if (!t.dirty() && t.stored() !== null) return true;
    const fixed = this.files.fixed(t.file);
    if (fixed) {
      t.problem.set(fixed);
      return false;
    }
    const text = t.text();
    t.keeping.set(true);
    t.problem.set(null);
    try {
      if (t.kind === 'commands') {
        const said = await this.files.alter<{ revision: number }>(t.file, '', DO.CODE_TEXT, JSON.stringify({ do: 'save', text, ...(over ? {} : { revision: t.revision() ?? 0 }) }));
        t.saved.set(text);
        if (said) t.revision.set(said.revision);
      } else {
        await this.saveProgram(t, text, over);
      }
      t.theirs.set(null);
      t.keeping.set(false);
      await this.files.refresh(t.file, null);
      return true;
    } catch (e) {
      if (e instanceof VcolError && e.code === CODE.CONFLICT) await this.conflict(t);
      else if (e instanceof VcolError && e.quiet) t.problem.set('The connection was lost while this was saved. When it is back, look whether it was saved, and save again if not.');
      else t.problem.set(messageOf(e));
      return false;
    } finally {
      t.keeping.set(false);
    }
  }

  private async saveProgram(t: CodeTab, text: string, over: boolean): Promise<void> {
    const kind = t.programKind!;
    let name = t.stored() ?? t.name();
    if (kind !== 'script') {
      const said = await this.files.within<Look>(t.file, t.database(), DO.CODE_LOOK, text);
      const wrong = said?.errors[0];
      if (wrong) throw new Error(`Line ${wrong.line}: ${wrong.message}. Nothing was saved.`);
      if (said?.kind !== kind) throw new Error(`This is no ${kind} any more. Nothing was saved.`);
      name = said.name ?? name;
    }
    const taken = name !== t.stored() && t.file.programs()?.objects.some((o) => o.kind === kind && o.name === name && o.database === t.database());
    if (taken && !over) throw new Error(`There is a ${kind} ${name} already. Give this one another name.`);
    const revision = over ? undefined : String(t.revision() ?? 0);
    const sql = storing(kind, name, text);
    await this.files.alter(t.file, t.database(), kind === 'script' ? DO.CODE_IMPORT : DO.CODE_PUT, sql, revision);
    if (t.stored() !== null && t.stored() !== name) this.work.note.set(`${name} was saved as a new ${kind}. ${t.stored()} is still there, as it was. "Rename" in the list gives a program another name.`);
    t.stored.set(name);
    t.name.set(name);
    t.saved.set(text);
    // the revision comes with the next list; until then no other one may be taken for it
    const list = await this.link.do<{ revision: number }>(t.file.no(), DO.CODE_LIST);
    if (list) t.revision.set(list.revision);
  }

  /** What somebody else has saved takes the place of what was written here. */
  take(t: CodeTab): void {
    const th = t.theirs();
    if (!th) return;
    if (th.text === null && t.kind === 'program') {
      this.work.drop(t);
      return;
    }
    t.read(th.text ?? '', th.revision);
    if (t.kind === 'commands') void this.loadCommands(t);
  }

  /** The .qvcol is at another state. When this text there is still the one we began with, nothing stands against saving. */
  private async conflict(t: CodeTab): Promise<void> {
    try {
      if (t.kind === 'commands') {
        const now = await this.link.do<StoredText>(t.file.no(), DO.CODE_TEXT, JSON.stringify({ do: 'get' }));
        if (now?.text === t.saved()) {
          t.revision.set(now.revision);
          t.keeping.set(false);
          await this.save(t);
        } else t.theirs.set({ text: now?.text ?? null, revision: now?.revision ?? 0 });
        return;
      }
      await this.files.refresh(t.file, null);
      const now = this.find(t);
      const revision = t.file.programs()?.revision ?? 0;
      if (now ? plain(bare(now.kind, now.text ?? '')) === plain(t.saved()) : t.stored() === null) {
        t.revision.set(revision);
        t.keeping.set(false);
        await this.save(t);
      } else t.theirs.set({ text: now ? bare(now.kind, now.text ?? '') : null, revision });
    } catch (e) {
      t.problem.set(messageOf(e));
    }
  }

  /* ---- changes from the list */

  async alter(file: OpenFile, p: ProgramInfo, change: { to?: string; off?: boolean }): Promise<string | null> {
    try {
      await this.files.alter(file, p.database, DO.CODE_ALTER, JSON.stringify({ kind: p.kind, name: p.name, ...change }), String(file.programs()?.revision ?? 0));
      const t = this.work.tabs().find((x): x is CodeTab => x instanceof CodeTab && x.file === file && x.programKind === p.kind && x.stored() === p.name && x.database() === p.database);
      if (t && change.to) {
        t.stored.set(change.to);
        t.name.set(change.to);
      }
      await this.files.refresh(file, null);
      return null;
    } catch (e) {
      return messageOf(e);
    }
  }

  async switchOff(file: OpenFile, p: ProgramInfo): Promise<void> {
    const wrong = await this.alter(file, p, { off: !p.off });
    if (wrong) this.work.note.set(`${p.name} stays as it is. ${wrong}`);
  }

  /** One after the other: each is a change of its own. What did not work is named, the rest is done. */
  async switchMany(file: OpenFile, all: readonly ProgramInfo[], off: boolean): Promise<void> {
    const bad: string[] = [];
    for (const p of all) {
      if (p.off === off) continue;
      const wrong = await this.alter(file, p, { off });
      if (wrong) bad.push(`${p.name}: ${wrong}`);
    }
    if (bad.length) this.work.note.set(`${plural(bad.length, 'trigger')} could not be switched ${off ? 'off' : 'on'}. ${bad.join('. ')}`);
  }

  removeMany(file: OpenFile, all: readonly ProgramInfo[], then: () => void): void {
    const first = all[0];
    if (!first) return;
    if (all.length === 1) return void this.remove(file, first);
    this.work.asking.set({
      title: `Delete ${plural(all.length, first.kind)}?`,
      text: `${all.map((p) => p.name).join(', ')}. ${first.kind === 'trigger' ? 'From then on nothing happens by itself when their tables change.' : 'Their texts go with them.'} This cannot be undone.`,
      yes: 'Delete',
      run: async () => {
        const bad: string[] = [];
        for (const p of all) {
          try {
            await this.files.alter(file, p.database, DO.CODE_DROP, p.kind, p.name);
            const t = this.tabFor(file, p);
            if (t) this.work.drop(t);
          } catch (e) {
            bad.push(`${p.name}: ${messageOf(e)}`);
          }
        }
        await this.files.refresh(file, null);
        then();
        return bad.length ? `${all.length - bad.length} of ${all.length} were deleted. ${bad.join('. ')}` : null;
      },
    });
  }

  private tabFor(file: OpenFile, p: ProgramInfo): CodeTab | undefined {
    return this.work.tabs().find((x): x is CodeTab => x instanceof CodeTab && x.file === file && x.programKind === p.kind && x.stored() === p.name && x.database() === p.database);
  }

  duplicate(file: OpenFile, p: ProgramInfo): void {
    const t = this.newProgram(file, p.kind, '');
    t.database.set(p.database);
    const text = bare(p.kind, p.text ?? '');
    // only the name behind CREATE FUNCTION, PROCEDURE or TRIGGER is another one
    t.write(p.kind === 'script' ? text : text.replace(/^([\s\S]*?\b(?:TRIGGER|FUNCTION|PROCEDURE)\s+)("(?:[^"]|"")*"|[\p{L}\p{N}_$]+)/iu, (_, before: string) => before + nameWord(t.name())));
  }

  async remove(file: OpenFile, p: ProgramInfo): Promise<void> {
    let uses = '';
    try {
      const said = await this.files.within<{ uses: readonly { kind: string; name: string }[] }>(file, p.database, DO.CODE_USES, p.kind, p.name);
      const names = [...new Set((said?.uses ?? []).filter((u) => u.name !== p.name || u.kind !== p.kind).map((u) => `${u.kind} ${u.name}`))];
      if (names.length) uses = ` It is used by ${names.join(', ')}: ${names.length === 1 ? 'this does' : 'these do'} not work without it.`;
    } catch {
      // the question can be asked without it
    }
    this.work.asking.set({
      title: `Delete the ${p.kind} ${p.name}?`,
      text: `${p.kind === 'trigger' ? `From then on nothing happens by itself when ${p.table} changes.` : 'Its text goes with it.'}${uses} This cannot be undone.`,
      yes: 'Delete',
      run: async () => {
        try {
          await this.files.alter(file, p.database, DO.CODE_DROP, p.kind, p.name);
          const t = this.work.tabs().find((x) => x instanceof CodeTab && x.file === file && x.programKind === p.kind && x.stored() === p.name && x.database() === p.database);
          if (t) this.work.drop(t);
          await this.files.refresh(file, null);
          return null;
        } catch (e) {
          return `Nothing was deleted: ${messageOf(e)}`;
        }
      },
    });
  }

  /** One setting of the first lines: the engine changes only its words and leaves the rest letter by letter. */
  async setting(t: CodeTab, settings: Readonly<Record<string, unknown>>): Promise<void> {
    try {
      const said = await this.files.within<{ text: string }>(t.file, t.database(), DO.CODE_SET, t.text(), JSON.stringify(settings));
      if (said) t.write(said.text);
    } catch (e) {
      t.problem.set(messageOf(e));
    }
  }

  async addCommand(file: OpenFile, text: string): Promise<void> {
    await this.files.alter(file, '', DO.CODE_TEXT, JSON.stringify({ do: 'add', text }));
    await this.files.refresh(file, null);
    this.openCommands(file);
  }

  /* ---- running */

  /** Why nothing of this tab runs; null: it may. */
  readonly closed = computed<string | null>(() => {
    const t = this.tab();
    if (!t) return 'Open a program or the commands of the file first';
    if (!this.link.ready()) return 'No connection to the service';
    if (!t.file.no()) return t.file.far ? `No connection to ${t.file.folderName}` : 'No connection to the service';
    const fixed = this.files.fixed(t.file);
    if (fixed) return fixed;
    if (t.file.programs() && !t.file.programs()!.approved) return notApproved(t.file);
    if (t.problem() && t.kind === 'commands' && !t.commands()) return t.problem();
    if (t.errors().length) return `Line ${t.errors()[0]!.line}: ${t.errors()[0]!.message}`;
    return null;
  });

  private readonly waiting = (t: CodeTab): readonly Row[] => t.rows().filter((r) => r.state !== 'done');

  /** The rows that a button would run now. */
  rowsFor(t: CodeTab, how: How): readonly Row[] {
    const all = this.waiting(t);
    if (how === 'selected') return t.marked().filter((r) => r.state !== 'done');
    return all;
  }

  /** Why this button does nothing now; null: it does. */
  refusal(how: How): string | null {
    const no = this.closed();
    if (no) return no;
    const t = this.tab()!;
    if (this.runner.paused()) return how === 'next' ? null : 'A run stands still: go on with it or stop it';
    if (this.busy()) return 'A run is going on';
    if ((t.kind === 'commands' || t.programKind === 'script') && !t.known()) return null; // `run` waits for it
    if (t.kind === 'commands' || t.programKind === 'script') {
      if (!this.rowsFor(t, how).length) return how === 'selected' ? 'Mark the commands first' : 'No command waits';
    } else if (how === 'selected') return 'Only commands can be marked';
    return null;
  }

  async run(how: How): Promise<void> {
    if (this.refusal(how)) return;
    if (this.runner.paused()) return void this.runner.step('over');
    const t = this.tab()!;
    if (!t.known()) {
      await this.look(t);
      if (!t.known() || this.tab() !== t || this.refusal(how)) return;
    }
    if (t.kind === 'commands' && this.real()) return this.askText(t, how);
    const many = t.kind === 'commands' || t.programKind === 'script';
    if (many) {
      const rows = this.rowsFor(t, how);
      const text = only(t.text(), rows.map((r) => [r.from, r.to] as const));
      const title = `${t.name()}: ${plural(rows.length, 'command')}`;
      return this.ready(t, title, rows.length, () => void this.go(t, title, text, how));
    }
    // a program runs as it is saved
    if (t.dirty() || t.stored() === null) {
      this.work.asking.set({
        title: `Save ${t.name()} first?`,
        text: 'A run takes the text that is saved.',
        yes: 'Save and go on',
        run: async () => {
          if (await this.save(t)) this.call(t, how);
          return t.problem() ? `Nothing ran. ${t.problem()}` : t.theirs() ? 'Nothing ran. Somebody else has changed this program meanwhile.' : null;
        },
      });
      return;
    }
    this.call(t, how);
  }

  private call(t: CodeTab, how: How): void {
    const program = this.find(t);
    if (program) this.calling.set({ tab: t, program, how });
  }

  /** The values are known: this command calls the program, or changes a row so that the trigger runs. */
  async callWith(c: Calling, sql: string): Promise<void> {
    this.calling.set(null);
    const title = `${c.tab.name()}: ${sql.length > 80 ? `${sql.slice(0, 80)}…` : sql}`;
    this.ready(c.tab, title, 1, () => {
      void this.go(c.tab, title, sql, c.how).then(() => {
        // the first thing to see is the first line of the program, not the command that calls it
        const s = this.runner.now();
        if (s?.state === 'paused' && !s.calls.length) return this.runner.step('into');
        return undefined;
      });
    });
  }

  private ready(t: CodeTab, title: string, n: number, go: () => void): void {
    if (!this.real()) return go();
    this.work.asking.set({
      title: 'Run this for real?',
      text: `${title}. What ${n === 1 ? 'it changes' : 'they change'} in ${t.file.name} stays.`,
      yes: 'Run',
      run: () => {
        go();
        return Promise.resolve(null);
      },
    });
  }

  private go(t: CodeTab, title: string, text: string, how: How, stored?: Start['stored']): Promise<void> {
    this.origin.set(t);
    if (this.prefs.panels()) this.work.resultsOpen.set(true);
    const breaks = how === 'debug' ? this.breaks() : [];
    return this.runner.begin(t.file, { title, text, of: t.text(), database: t.database(), trial: !this.real() && !stored, pause: how === 'next' || (how === 'debug' && !breaks.length), breaks, ...(stored ? { stored } : {}) }).then(() =>
      how === 'next' && !this.runner.now()?.calls.length && (t.kind === 'commands' || t.programKind === 'script') ? this.runner.step('over') : undefined,
    );
  }

  readonly breaks = computed<readonly Break[]>(() => {
    const origin = this.origin() ?? this.tab();
    return this.work.tabs().flatMap((t) => {
      if (!(t instanceof CodeTab)) return [];
      if (t.kind === 'program' && t.programKind !== 'script') return t.stored() === null ? [] : [...t.breaks()].map((line) => ({ line, kind: t.programKind!, name: t.stored()! }));
      return t === origin ? [...t.breaks()].map((line) => ({ line })) : [];
    });
  });

  private askText(t: CodeTab, how: How): void {
    const rows = this.rowsFor(t, how);
    const open = rows.filter((r) => r.state === 'waiting');
    const first = open[0] ?? rows[0];
    const n = plural(rows.length, 'command');
    const words = {
      all: `${plural(open.length || rows.length, 'command')} of ${qvcol(t.file)}, one after the other, up to the end or the first mistake.`,
      selected: `The marked ${rows.length === 1 ? 'command' : n} of ${qvcol(t.file)}. Those before and between them that still wait are not run.`,
      next: `The next command of ${qvcol(t.file)}. Then the run stands still: each "Run next" carries out one more, for at most a minute between two.`,
      debug: `${n} of ${qvcol(t.file)}, up to the first breakpoint${this.breaks().length ? '' : ', or before the first command when there is none'}.`,
    }[how];
    this.work.asking.set({
      title: how === 'all' ? 'Run the file for real?' : 'Run this for real?',
      text: `${words}${t.dirty() ? ' The text is saved first.' : ''} What they change stays, and what is done is not run again.`,
      ...(first ? { sql: `${t.text().slice(first.from, Math.min(first.to, first.from + 400))}${rows.length > 1 && how !== 'next' ? '\n..' : ''}` } : {}),
      yes: 'Run',
      run: async () => {
        const text = t.text();
        if (t.dirty() && !(await this.save(t))) return `Nothing ran. ${t.problem() ?? 'Somebody else has changed the commands meanwhile.'}`;
        if (t.text() !== text) return 'Nothing ran. The text is another one now: look at it first.';
        const title = how === 'all' ? t.name() : `${t.name()}: ${how === 'next' ? 'one after the other' : n}`;
        void this.go(t, title, text, how, { name: 'main', revision: t.revision() ?? 0, commands: rows.map((r) => r.number) });
        return null;
      },
    });
  }

  runAgain(t: CodeTab, r: Row): void {
    this.work.asking.set({
      title: `Run command ${r.number} again?`,
      text: 'It is done already. A second run does the same once more.',
      sql: t.text().slice(r.from, Math.min(r.to, r.from + 400)),
      yes: 'Run again',
      run: async () => {
        if (t.dirty() && !(await this.save(t))) return `Nothing ran. ${t.problem() ?? 'Somebody else has changed the commands meanwhile.'}`;
        void this.runText(t, { do: 'again', command: r.number });
        return null;
      },
    });
  }

  private async runText(t: CodeTab, ask: { do: 'again'; command: number }): Promise<void> {
    if (this.busy()) return;
    this.running.set(true);
    this.origin.set(t);
    if (this.prefs.panels()) this.work.resultsOpen.set(true);
    const began = Date.now();
    const title = `${t.name()}, command ${ask.command} again`;
    try {
      await this.runner.reset();
      interface Said {
        readonly ok: boolean;
        readonly error: (Fault & { readonly code: number }) | null;
        readonly commands: readonly RunCommand[];
        readonly taken?: number;
      }
      const said = await this.files.alter<Said>(t.file, t.database(), DO.CODE_TEXT, JSON.stringify({ ...ask, rows: 100, ...(t.revision() ? { revision: t.revision() } : {}) }));
      if (!said) return;
      const commands = said.commands.map((c) => (c.state === 'error' && said.error ? { ...c, error: said.error.message } : c));
      const s: RunState = { run: '', seq: 0, state: 'done', reason: said.ok ? 'end' : 'error', pausing: false, left: 0, at: 0, trial: false, commands, calls: [], not_done: [] };
      this.runner.shown(t.file, { title, text: t.text(), database: t.database(), trial: false, pause: false, breaks: [] }, s, began, said.error?.message ?? null);
    } catch (e) {
      const lost = e instanceof VcolError && e.quiet;
      this.runner.problem.set(lost ? 'The connection was lost during the run. When it is back, the states on the left say what is done.' : messageOf(e));
    } finally {
      this.running.set(false);
      await this.files.refresh(t.file, null);
    }
  }

  /** At once and without a question, since it can be taken back. */
  async removeDone(t: CodeTab): Promise<void> {
    if (t.dirty() && !(await this.save(t))) {
      t.problem.set(`Nothing was removed. ${t.problem() ?? 'Somebody else has changed the commands meanwhile.'}`);
      return;
    }
    const was = t.commands();
    if (!was || was.text !== t.text()) return;
    const done = was.commands.filter((c) => c.state === 'done').map((c) => c.number);
    try {
      await this.files.alter(t.file, '', DO.CODE_TEXT, JSON.stringify({ do: 'clear', revision: t.revision() ?? 0 }));
      await this.files.refresh(t.file, null);
      await this.loadCommands(t);
      t.removed.set({ before: was.text, after: t.saved(), done });
    } catch (e) {
      t.problem.set(`Nothing was removed: ${messageOf(e)}`);
    }
  }

  /** The done commands stand there again, and still count as done: the engine is told so. */
  async takeBack(t: CodeTab): Promise<void> {
    const r = t.removed();
    if (!r || !t.canTakeBack()) return;
    try {
      await this.files.alter(t.file, '', DO.CODE_TEXT, JSON.stringify({ do: 'save', text: r.before, done: r.done, revision: t.revision() ?? 0 }));
      t.removed.set(null);
      await this.files.refresh(t.file, null);
    } catch (e) {
      t.problem.set(`They could not be put back: ${messageOf(e)}`);
    }
  }

  /* ---- while it stands still or goes on */

  step(word: StepWord): void {
    void this.runner.step(word);
  }

  toHere(): void {
    const t = this.tab();
    if (!t || !this.runner.paused()) return;
    const line = t.lines().length ? this.lineOf(t) : 1;
    const own = t.kind === 'commands' || t.programKind === 'script';
    void this.runner.step('go', own ? { line } : { line, kind: t.programKind!, name: t.stored() ?? t.name() });
  }

  lineOf(t: CodeTab): number {
    const at = t.caret()[0];
    return t.text().slice(0, at).split('\n').length;
  }

  toggleBreak(): void {
    const t = this.tab();
    if (t) t.toggle(this.lineOf(t));
  }

  /** What stands beside the lines of a tab, from 1. */
  marks(t: CodeTab): ReadonlyMap<number, Mark> {
    const out = new Map<number, Mark>();
    const s = this.runner.now();
    const mine = this.origin() === t;
    if (t.kind === 'commands') {
      let next = true;
      for (const r of t.shown()) {
        if (r.state === 'done') out.set(r.line, { word: 'Done', look: 'good' });
        else if (r.failed) out.set(r.line, { word: 'Failed', look: 'bad' });
        else if (r.state === 'always') out.set(r.line, { word: 'Every run', look: 'mid' });
        else out.set(r.line, next ? { word: 'Next', look: 'warn' } : { word: 'Waiting', look: 'mid' });
        if (r.state === 'waiting') next = false;
      }
    }
    if (s && mine && s.run && (s.state !== 'done' || this.runner.start()?.of === undefined || this.runner.start()!.of === t.text()) && (t.kind === 'commands' || t.programKind === 'script')) {
      const trial = s.trial && s.state === 'done';
      const looks = new Set(t.kind === 'commands' ? t.shown().filter((r) => r.state === 'always').map((r) => r.line) : []);
      for (const [k, c] of s.commands.entries()) {
        if (c.state === 'ok') out.set(c.line, !s.trial && s.state === 'done' && looks.has(c.line) ? { word: 'Every run', look: 'mid' } : { word: trial ? 'Tried' : 'Done', look: 'good' });
        else if (c.state === 'error') out.set(c.line, { word: 'Failed', look: 'bad' });
        else if (s.state === 'paused' && k === this.pausedAt(s)) out.set(c.line, { word: s.calls.length ? 'Inside' : 'Paused', look: 'warn' });
        else if (c.state === 'running') out.set(c.line, { word: 'Running', look: 'warn' });
        else if (s.state !== 'done') out.set(c.line, { word: 'Waiting', look: 'mid' });
      }
    }
    if (t.kind === 'program' && t.programKind !== 'script' && s) {
      const call = s.calls.find((c) => c.kind === t.programKind && c.name.toLowerCase() === (t.stored() ?? '').toLowerCase());
      if (s.state !== 'done') for (const x of this.runner.trace()) if (x.program === call?.name) out.set(x.line, { word: 'Done', look: 'good' });
      if (call && s.state === 'paused') out.set(call.line, { word: s.calls[0] === call ? 'Paused' : 'Inside', look: 'warn' });
      const bad = s.commands.find((c) => c.state === 'error')?.error;
      const at = bad && new RegExp(`${t.programKind} '${(t.stored() ?? '').replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}', line (\\d+)`, 'i').exec(bad);
      if (at) out.set(Number(at[1]), { word: 'Failed', look: 'bad' });
    }
    return out;
  }

  /** A run that stands still before a command: that is the first one that has not begun. */
  pausedAt(s: RunState): number {
    const k = s.commands.findIndex((c) => c.state === 'running');
    return k >= 0 ? k : s.commands.findIndex((c) => c.state === 'waiting');
  }

  /** The line where the run stands, in this tab. */
  here(t: CodeTab): number | null {
    const s = this.runner.paused();
    if (!s) return null;
    if (t.kind === 'commands' || t.programKind === 'script') return this.origin() === t ? (s.commands[this.pausedAt(s)]?.line ?? null) : null;
    return s.calls.find((c) => c.kind === t.programKind && c.name.toLowerCase() === (t.stored() ?? '').toLowerCase())?.line ?? null;
  }

  /** For the list at the left. */
  groups(file: OpenFile): readonly { readonly kind: ProgramKind; readonly programs: readonly ProgramInfo[] }[] {
    const all = file.programs()?.objects ?? [];
    return KINDS.map((kind) => ({ kind, programs: all.filter((p) => p.kind === kind) }));
  }

  /** The words below the text of the commands. */
  doneWords(t: CodeTab): string {
    const n = t.commands()?.done ?? 0;
    return `Takes the ${n === 1 ? 'done command' : `${count(n)} done commands`} out of ${qvcol(t.file)}. The data stays.`;
  }
}
