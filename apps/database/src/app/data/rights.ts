import { nameWord } from './code';

/** The rights that the engine knows, in the order of the table. */
export const RIGHTS = ['select', 'insert', 'update', 'delete', 'create', 'alter', 'drop', 'execute', 'grant'] as const;
export type Right = (typeof RIGHTS)[number];

export type PlaceKind = 'all' | 'database' | 'table' | 'function' | 'procedure';
/** Where a right holds. */
export interface Place {
  readonly kind: PlaceKind;
  /** '' for everything. */
  readonly database: string;
  /** '' for a whole database. */
  readonly name: string;
}

export interface Person {
  readonly name: string;
  readonly role: boolean;
  /** password, account, key: how it is known, as the engine says it. */
  readonly knownBy: string;
  readonly roles: readonly string[];
}

export interface Grant {
  readonly who: string;
  readonly place: Place;
  readonly rights: readonly Right[];
}

/** Users who may give rights on everything, by themselves or through a role. */
export function whoCanGrant(persons: readonly Person[], grants: readonly Grant[]): readonly Person[] {
  const able = new Set(grants.filter((g) => g.place.kind === 'all' && g.rights.includes('grant')).map((g) => g.who.toLowerCase()));
  const has = (name: string, seen: ReadonlySet<string>): boolean => {
    const n = name.toLowerCase();
    if (seen.has(n)) return false;
    return able.has(n) || (persons.find((p) => p.name.toLowerCase() === n)?.roles ?? []).some((r) => has(r, new Set([...seen, n])));
  };
  return persons.filter((p) => !p.role && (able.has('public') || has(p.name, new Set())));
}

export const EVERYBODY = 'public';
export const EVERYTHING: Place = { kind: 'all', database: '', name: '' };

export const placeKey = (p: Place): string => JSON.stringify([p.kind, p.database, p.name]);
const tickKey = (who: string, p: Place, r: Right): string => JSON.stringify([who.toLowerCase(), p.kind, p.database, p.name, r]);
const same = (a: string, b: string): boolean => a.toLowerCase() === b.toLowerCase();

/** Not every right makes sense everywhere. */
export function fits(p: Place, r: Right): boolean {
  if (p.kind === 'table') return r !== 'create' && r !== 'execute';
  if (p.kind === 'function' || p.kind === 'procedure') return r === 'execute' || r === 'grant';
  return true;
}

/** `SHOW GRANTS` names an object `database.name`, and both may have dots. */
export function placeOf(on: string, object: string | null, databases: readonly string[]): Place {
  if (on === 'all' || object === null) return EVERYTHING;
  if (on === 'database') return { kind: 'database', database: object, name: '' };
  const database = databases.filter((d) => object.startsWith(`${d}.`)).sort((a, b) => b.length - a.length)[0] ?? object.slice(0, Math.max(0, object.indexOf('.')));
  return { kind: on as PlaceKind, database, name: object.slice(database.length + 1) };
}

export const rightsOf = (words: string): readonly Right[] => RIGHTS.filter((r) => words.split(/,\s*/).includes(r));

/** Changes that are not saved: what is ticked now where it was not, and the other way round. */
export type Pending = ReadonlyMap<string, { readonly who: string; readonly place: Place; readonly right: Right; readonly give: boolean }>;

export interface Tick {
  readonly own: boolean;
  /** Not saved yet. */
  readonly change: 'new' | 'removed' | null;
  /** It has the right anyhow, through this: a role, everybody, or a wider place. */
  readonly from: string | null;
}

export class RightsTable {
  private readonly own: ReadonlySet<string>;
  constructor(
    readonly persons: readonly Person[],
    readonly grants: readonly Grant[],
    readonly pending: Pending,
  ) {
    this.own = new Set(grants.flatMap((g) => g.rights.map((r) => tickKey(g.who, g.place, r))));
  }

  private has(who: string, p: Place, r: Right): boolean {
    const k = tickKey(who, p, r);
    return this.pending.get(k)?.give ?? this.own.has(k);
  }

  tick(who: string, place: Place, r: Right): Tick {
    const k = tickKey(who, place, r);
    const was = this.own.has(k);
    const own = this.pending.get(k)?.give ?? was;
    return { own, change: own === was ? null : own ? 'new' : 'removed', from: own ? null : this.from(who, place, r) };
  }

  private from(who: string, place: Place, r: Right): string | null {
    const wider: readonly (readonly [Place, string])[] = [
      ...(place.name ? [[{ kind: 'database', database: place.database, name: '' }, place.database] as const] : []),
      ...(place.kind === 'all' ? [] : [[EVERYTHING, 'everything'] as const]),
    ];
    for (const [p, word] of wider) if (fits(p, r) && this.has(who, p, r)) return word;
    const others = [...(this.persons.find((x) => same(x.name, who))?.roles ?? []), ...(same(who, EVERYBODY) ? [] : [EVERYBODY])];
    for (const o of others) for (const p of [place, ...wider.map((w) => w[0])]) if (this.has(o, p, r)) return same(o, EVERYBODY) ? 'everybody' : o;
    return null;
  }

  /** The changes after one more click. */
  turned(who: string, place: Place, right: Right): Pending {
    const k = tickKey(who, place, right);
    const next = new Map(this.pending);
    const give = !this.has(who, place, right);
    if (give === this.own.has(k)) next.delete(k);
    else next.set(k, { who, place, right, give });
    return next;
  }
}

/** Changes that the file has meanwhile, and those of names or places that are gone, fall away. */
export function stillOpen(pending: Pending, persons: readonly Person[], grants: readonly Grant[], there: ReadonlySet<string>): Pending {
  const own = new Set(grants.flatMap((g) => g.rights.map((r) => tickKey(g.who, g.place, r))));
  const names = new Set([EVERYBODY, ...persons.map((p) => p.name.toLowerCase())]);
  return new Map([...pending].filter(([k, c]) => own.has(k) !== c.give && names.has(c.who.toLowerCase()) && there.has(placeKey(c.place))));
}

const whoWord = (who: string): string => (same(who, EVERYBODY) ? 'PUBLIC' : nameWord(who));

function onWord(p: Place, home: string): string {
  switch (p.kind) {
    case 'all':
      return '*';
    case 'database':
      return `DATABASE ${nameWord(p.database)}`;
    case 'table':
      return p.database === home ? nameWord(p.name) : `${nameWord(p.database)}.${nameWord(p.name)}`;
    default:
      return `${p.kind.toUpperCase()} ${nameWord(p.name)}`; // of the database in use: the engine takes no other name for it
  }
}

export interface RightsText {
  /** The database that is in use meanwhile. */
  readonly database: string;
  readonly commands: readonly { readonly give: boolean; readonly sql: string }[];
  readonly keys: readonly string[];
}

/** The commands of all changes. One text is done as a whole or not at all; programs of several databases need several. */
export function rightsTexts(pending: Pending, first: string): readonly RightsText[] {
  const isProgram = (p: Place): boolean => p.kind === 'function' || p.kind === 'procedure';
  const homes = [...new Set([...pending.values()].filter((c) => isProgram(c.place)).map((c) => c.place.database))];
  const main = homes[0] ?? [...pending.values()].find((c) => c.place.database)?.place.database ?? first;
  return [main, ...homes.filter((h) => h !== main)].map((database) => {
    const mine = [...pending].filter(([, c]) => (isProgram(c.place) ? c.place.database : main) === database);
    const groups = new Map<string, { who: string; place: Place; give: boolean; rights: Set<Right> }>();
    for (const [, c] of mine) {
      const k = JSON.stringify([c.give, c.who.toLowerCase(), placeKey(c.place)]);
      const g = groups.get(k) ?? { who: c.who, place: c.place, give: c.give, rights: new Set<Right>() };
      g.rights.add(c.right);
      groups.set(k, g);
    }
    return {
      database,
      keys: mine.map(([k]) => k),
      // what is given comes first: nobody shall lose the last way in between
      commands: [...groups.values()]
        .sort((a, b) => Number(b.give) - Number(a.give))
        .map((g) => ({ give: g.give, sql: `${g.give ? 'GRANT' : 'REVOKE'} ${RIGHTS.filter((r) => g.rights.has(r)).join(', ')} ON ${onWord(g.place, database)} ${g.give ? 'TO' : 'FROM'} ${whoWord(g.who)};` })),
    };
  });
}

/** How a new user is known. */
export interface Knowing {
  readonly password?: string;
  readonly account?: string;
  readonly key?: string;
}

const text = (s: string): string => `'${s.replaceAll("'", "''")}'`;

/** `shown`: with dots for the password. */
export function userCommand(verb: 'CREATE' | 'ALTER' | 'AS', name: string, by: Knowing, shown = false): string {
  const parts = [
    by.account ? ` ACCOUNT ${text(by.account)}` : '',
    by.key ? ` KEY ${text(by.key)}` : '',
    by.password ? ` PASSWORD ${shown ? "'••••••••'" : text(by.password)}` : '',
  ];
  return `${verb === 'AS' ? 'SET RIGHTS passwords AS' : `${verb} USER`} ${nameWord(name)}${parts.join('')}`;
}

export const roleCommand = (name: string): string => `CREATE ROLE ${nameWord(name)}`;
export const memberCommand = (give: boolean, role: string, user: string): string => `${give ? 'GRANT' : 'REVOKE'} ${nameWord(role)} ${give ? 'TO' : 'FROM'} ${nameWord(user)}`;
export const dropCommand = (p: Person): string => `DROP ${p.role ? 'ROLE' : 'USER'} ${nameWord(p.name)}`;

/** Who may do what: what `SET RIGHTS` knows. */
export const RIGHTS_MODES = [
  ['off', 'Off', 'Everybody may do everything.'],
  ['network', 'Network', 'Keys of the network. Whoever works on this computer may do everything.'],
  ['accounts', 'Accounts', 'Keys of the network and accounts of this computer.'],
  ['passwords', 'Passwords', 'Users log in with a name and a password.'],
] as const;
