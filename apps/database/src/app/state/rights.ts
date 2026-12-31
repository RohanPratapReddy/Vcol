import { Injectable, computed, inject, signal } from '@angular/core';
import { EVERYBODY, EVERYTHING, Grant, Pending, Person, Place, PlaceKind, RightsTable, RightsText, placeKey, placeOf, rightsOf, rightsTexts, stillOpen } from '../data/rights';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';
import { DO } from '../wire/messages';
import { Files, OpenFile, Programs } from './files';

interface Known {
  readonly persons: readonly Person[];
  readonly grants: readonly Grant[];
  /** Of the .qvcol when this was read; saving names it. */
  readonly revision: number;
  /** Why only the own rights are here. */
  readonly only: string | null;
}

/** A window about a user or a role. */
export interface AboutPerson {
  readonly file: OpenFile;
  readonly what: 'user' | 'role' | 'password' | 'roles';
  readonly person: Person | null;
}

const NOTHING: Pending = new Map();

/** Users, roles and rights of the open files (backend/db/code/rights.c). */
@Injectable({ providedIn: 'root' })
export class Rights {
  private readonly link = inject(Connection);
  private readonly files = inject(Files);
  private readonly known = signal<ReadonlyMap<string, Known>>(new Map());
  private readonly pending = signal<ReadonlyMap<string, Pending>>(new Map());
  private readonly rounds = new Map<string, number>();
  readonly problem = signal<string | null>(null);
  readonly saving = signal(false);
  readonly window = signal<AboutPerson | null>(null);
  /** The file that somebody logs in to. */
  readonly entering = signal<OpenFile | null>(null);
  /** How the table is turned, and what is chosen in each. */
  readonly by = signal<'person' | 'object'>('person');
  readonly who = signal('public');
  readonly place = signal<Place>(EVERYTHING);

  constructor() {
    this.files.wantsLogin = (f) => this.entering.set(f);
  }

  of(f: OpenFile | null): Known | null {
    return (f && this.known().get(f.key)) ?? null;
  }

  changes(f: OpenFile | null): Pending {
    return (f && this.pending().get(f.key)) ?? NOTHING;
  }

  /** Of all files, for whoever closes the page. */
  readonly open = computed(() => [...this.pending().values()].reduce((n, p) => n + p.size, 0));

  table(f: OpenFile): RightsTable {
    const k = this.of(f);
    return new RightsTable(k?.persons ?? [], k?.grants ?? [], this.changes(f));
  }

  /** Everything a right can be given on. */
  places(f: OpenFile): readonly Place[] {
    const databases = (f.databases() ?? []).map((d) => d.name);
    const of = (kind: PlaceKind): Place[] => (f.programs()?.objects ?? []).filter((o) => o.kind === (kind as string)).map((o) => ({ kind, database: o.database ?? '', name: o.name }));
    const all: Place[] = [
      EVERYTHING,
      ...databases.map((database): Place => ({ kind: 'database', database, name: '' })),
      ...databases.flatMap((database) => (f.contents().get(database)?.tables ?? []).map((t): Place => ({ kind: 'table', database, name: t.name }))),
      ...of('function'),
      ...of('procedure'),
    ];
    const there = new Set(all.map(placeKey));
    // a right on something that this person does not see otherwise
    for (const g of this.of(f)?.grants ?? []) if (!there.has(placeKey(g.place))) (all.push(g.place), there.add(placeKey(g.place)));
    return all;
  }

  set(f: OpenFile, p: Pending): void {
    this.problem.set(null);
    this.pending.update((m) => {
      const next = new Map(m);
      if (p.size) next.set(f.key, p);
      else next.delete(f.key);
      return next;
    });
  }

  forget(f: OpenFile): void {
    this.set(f, NOTHING);
    this.known.update((m) => new Map([...m].filter(([k]) => k !== f.key)));
  }

  private async rows(no: number, sql: string): Promise<readonly (readonly (string | null)[])[]> {
    const a = await this.link.query(no, sql, { first: 100_000 });
    return a.batches.flatMap((b) => Array.from({ length: b.rows }, (_, r) => b.columns.map((c) => (c.values[r] == null ? null : String(c.values[r])))));
  }

  async load(f: OpenFile): Promise<void> {
    const no = f.no();
    if (!no || f.locked()) return;
    const round = (this.rounds.get(f.key) ?? 0) + 1;
    this.rounds.set(f.key, round);
    try {
      // the revision first: when something changes in between, saving is refused and this is read again
      const revision = (await this.link.do<Programs>(no, DO.CODE_LIST))?.revision ?? 0;
      const databases = (f.databases() ?? []).map((d) => d.name);
      await Promise.all(databases.filter((d) => !f.contents().has(d)).map((d) => this.files.loadDatabase(f, d)));
      let only: string | null = null;
      const grants = (await this.rows(no, 'SHOW GRANTS')).map(([who, on, object, rights]): Grant => ({ who: who!, place: placeOf(on!, object ?? null, databases), rights: rightsOf(rights ?? '') }));
      const persons = await Promise.all([this.rows(no, 'SHOW USERS'), this.rows(no, 'SHOW ROLES')])
        .then((all) => all.flatMap((rows, role) => rows.map(([name, by, roles]): Person => ({ name: name!, role: !!role, knownBy: by ?? '', roles: (roles ?? '').split(/,\s*/).filter(Boolean) }))))
        .catch((e: unknown): Person[] => {
          if (!(e instanceof VcolError) || e.code !== CODE.PERM) throw e;
          only = 'Only what counts for you is shown: what was given to you, to your roles and to everybody. Seeing and changing the rights of others needs the right grant.';
          const said = f.login() ?? f.whose()?.user ?? '';
          const like = (a: string, b: string): boolean => a.toLowerCase() === b.toLowerCase();
          const me = grants.find((g) => like(g.who, said))?.who ?? said;
          // names that are neither the own one nor everybody are those of the roles one has
          const roles = [...new Set(grants.map((g) => g.who))].filter((w) => !like(w, me) && !like(w, EVERYBODY));
          if (!roles.includes(this.who())) this.who.set(me);
          return [...(me ? [{ name: me, role: false, knownBy: '', roles }] : []), ...roles.map((name): Person => ({ name, role: true, knownBy: '', roles: [] }))];
        });
      if (f.no() !== no || this.rounds.get(f.key) !== round) return;
      this.known.update((m) => new Map(m).set(f.key, { persons, grants, revision, only }));
      const p = this.changes(f);
      if (p.size) this.set(f, stillOpen(p, persons, grants, new Set(this.places(f).map(placeKey))));
      this.problem.set(null);
    } catch (e) {
      if (this.rounds.get(f.key) === round && !(e instanceof VcolError && e.quiet)) this.problem.set(messageOf(e));
    }
  }

  texts(f: OpenFile): readonly RightsText[] {
    const p = this.changes(f);
    return p.size ? rightsTexts(p, f.databases()?.[0]?.name ?? 'main') : [];
  }

  async save(f: OpenFile): Promise<void> {
    const texts = this.texts(f);
    let revision = this.of(f)?.revision ?? 0;
    if (!texts.length || this.saving()) return;
    this.saving.set(true);
    let done = 0;
    let problem: string | null = null;
    try {
      for (const t of texts) {
        await this.files.alter(f, t.database, DO.CODE_RIGHTS, t.commands.map((c) => c.sql).join('\n'), String(revision));
        revision++;
        done += t.keys.length;
        this.set(f, new Map([...this.changes(f)].filter(([k]) => !t.keys.includes(k))));
      }
    } catch (e) {
      const before = done ? `${done} changes are saved. The others are not: ` : 'Nothing was saved: ';
      if (e instanceof VcolError && e.code === CODE.CONFLICT) problem = `${done ? before : ''}Somebody else has changed the rights meanwhile. What is there now is shown, together with your changes: look at them and save again.`;
      else problem = `${before}${messageOf(e)}`;
    } finally {
      this.saving.set(false);
    }
    await this.files.refresh(f, null);
    await this.load(f);
    this.problem.set(problem);
  }

  /** One command that is done at once: users, roles, and who belongs to them. */
  async run(f: OpenFile, sql: string): Promise<void> {
    await this.files.change(f, '', (run) => run(sql));
    await this.files.refresh(f, null);
    await this.load(f);
  }
}
