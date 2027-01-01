import { computed, signal } from '@angular/core';
import { Shell } from '../frame/shell';
import { ask, askText } from '../ui/ask';
import { CODE, VcolError } from '../wire/connection';
import { Link, Place } from '../wire/link';

/** What is described: an archive, the versions of a file, or a file system. */
export type NotesOf = 'archive' | 'versions' | 'files';
export type NoteText = Readonly<Record<string, unknown>>;
/** One description, one kept search, one way to show a folder. */
export interface Note {
  readonly number: number;
  readonly kind: string;
  readonly name: string;
  readonly text: NoteText;
}
interface Listed {
  readonly revision: number;
  /** They were made for another file, and this is perhaps a copy of it. */
  readonly other_file?: boolean;
  /** Left out is what the person may not know of. */
  readonly filtered?: boolean;
  readonly objects: readonly (Omit<Note, 'text'> & { readonly text?: NoteText })[];
  readonly missing?: readonly Omit<Note, 'text'>[];
}
/** So many are asked for one by one, when the service cannot give all texts at once. */
const SINGLY = 200;

export const textOf = (n: Note | undefined, key: string): string => {
  const v = n?.text[key];
  return typeof v === 'string' ? v : '';
};
/** The files say `tags`, the pages say keywords: the Git window uses the other word. */
export const wordsOf = (n: Note | undefined): readonly string[] => {
  const v = n?.text['tags'];
  return Array.isArray(v) ? v.filter((x): x is string => typeof x === 'string' && !!x) : [];
};
export const sameText = (a: NoteText | undefined, b: NoteText | undefined): boolean => JSON.stringify(a ?? null) === JSON.stringify(b ?? null);
/** `was` with other values for some members. What a page does not know stays. null: nothing is left. */
export function textWith(was: NoteText | undefined, more: NoteText): NoteText | null {
  const out = Object.fromEntries(Object.entries({ ...was, ...more }).filter(([, v]) => v !== '' && v !== null && v !== undefined && !(Array.isArray(v) && !v.length)));
  return Object.keys(out).length ? out : null;
}

/** The title of a whole archive or file system, for lists of files that are not open. */
export async function titlesOf(link: Link, places: readonly Place[], of: 'archive' | 'files'): Promise<ReadonlyMap<Place, string>> {
  const all = await Promise.all(places.map((p) => link.use<Listed>('descriptions', p, { do: 'list', of, kind: of, texts: true }).then((l) => textOf(l.objects[0] as Note | undefined, 'title'), () => '')));
  return new Map(places.flatMap((p, k) => (all[k] ? [[p, all[k]] as const] : [])));
}

/** What people say about one file and what is in it (utils/notes). It lies beside the data; nothing in it runs or gives a right. */
export class Notes {
  readonly all = signal<readonly Note[]>([]);
  /** They could be read. Before that nothing is offered. */
  readonly ready = signal(false);
  readonly filtered = signal(false);
  private other = false;
  private revision = 0;
  private readonly link: Link;
  private readonly by = computed(() => new Map(this.all().map((n) => [`${n.kind}\n${n.name}`, n])));
  /** Keywords in use, the most used first. */
  readonly words = computed(() => {
    const m = new Map<string, number>();
    for (const n of this.all()) for (const w of wordsOf(n)) m.set(w, (m.get(w) ?? 0) + 1);
    return [...m].sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0])).map(([w]) => w);
  });

  constructor(
    private readonly shell: Shell,
    link: Link,
    readonly place: Place,
    readonly of: NotesOf,
  ) {
    this.link = link;
  }
  private ask<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>): Promise<R> {
    return this.link.use<R>('descriptions', this.place, { of: this.of, ...q });
  }
  /** A file without descriptions has none; one where they cannot be read simply does not offer them. */
  async load(): Promise<void> {
    try {
      const l = await this.listed();
      this.revision = l.revision;
      this.other = !!l.other_file;
      this.filtered.set(!!l.filtered);
      this.all.set(l.objects.map((o) => ({ number: o.number, kind: o.kind, name: o.name, text: o.text ?? {} })));
      this.ready.set(true);
    } catch {
      this.all.set([]);
      this.ready.set(false);
    }
  }
  private async listed(): Promise<Listed> {
    try {
      return await this.ask<Listed>({ do: 'list', texts: true });
    } catch (e) {
      if (!(e instanceof VcolError) || e.code !== CODE.ARG) throw e;
    }
    // a service from before `texts`
    const l = await this.ask<Listed>({ do: 'list' });
    const objects: Note[] = [];
    for (let k = 0; k < Math.min(l.objects.length, SINGLY); k += 8) objects.push(...(await Promise.all(l.objects.slice(k, Math.min(k + 8, SINGLY)).map((o) => this.ask<Note>({ do: 'get', number: o.number })))));
    return { ...l, objects };
  }
  find(kind: string, name: string): Note | undefined {
    return this.by().get(`${kind}\n${name}`);
  }
  kind(kind: string): readonly Note[] {
    return this.all().filter((n) => n.kind === kind);
  }
  /** Descriptions in which a word stands, and where. */
  matching(kind: string, word: string): readonly { readonly note: Note; readonly where: string }[] {
    const w = word.toLowerCase();
    const has = (t: string): boolean => t.toLowerCase().includes(w);
    return this.kind(kind).flatMap((note) => {
      const where = has(textOf(note, 'title')) ? `title: ${textOf(note, 'title')}` : wordsOf(note).some(has) ? `keyword: ${wordsOf(note).find(has)}` : has(textOf(note, 'about')) ? 'the text about it' : '';
      return where ? [{ note, where }] : [];
    });
  }
  /**
   * Writes one of them, or takes it away with null. `seen` is what was looked at: when somebody has changed exactly this one since then, nothing
   * is written and the answer is false. Changes of others in between do no harm.
   */
  async save(kind: string, name: string, text: NoteText | null, seen?: Note, newName = name): Promise<boolean> {
    for (let k = 0; ; k++) {
      const now = this.find(kind, name);
      if (!sameText(now?.text, seen?.text)) return false;
      if (!now && !text) return true;
      if (this.other && (await ask(this.shell, 'Do these descriptions belong to this file?', ['They were made for another file. Perhaps this one is a copy of it.'], [['No'], ['Yes, they belong to it', true]])) !== 1) throw new VcolError(CODE.STOPPED, 'Nothing was saved');
      const more = { revision: this.revision, ...(this.other ? { belongs: true } : {}) };
      try {
        await this.ask(text ? { do: 'save', ...more, objects: [{ ...(now ? { number: now.number } : {}), kind, name: newName, text }] } : { do: 'drop', ...more, numbers: [now!.number] });
        await this.load();
        return true;
      } catch (e) {
        if (!(e instanceof VcolError) || e.code !== CODE.CONFLICT || k === 4) throw e;
        await this.load();
      }
    }
  }
  /** What is about something that is not there any more. */
  async missing(): Promise<readonly Note[]> {
    const l = await this.ask<Listed>({ do: 'list', check: true });
    return (l.missing ?? []).flatMap((m) => this.all().find((n) => n.number === m.number) ?? []);
  }
  /** Keeps something under a name that the person gives: a search, a comparison. */
  async keep(kind: string, title: string, text: NoteText, value = ''): Promise<void> {
    const name = await askText(this.shell, { title, word: 'Name', value: value.slice(0, 200), button: 'Keep it' });
    if (!name) return;
    const was = this.find(kind, name);
    if (was && (await ask(this.shell, `"${name}" is there already`, [], [['Leave it'], ['Replace it', true]])) !== 1) return;
    await this.told(() => this.save(kind, name, text, was), `"${name}" is kept`);
  }
  async rename(n: Note): Promise<void> {
    const name = await askText(this.shell, { title: `Rename "${n.name}"`, word: 'New name', value: n.name, button: 'Rename' });
    if (name && name !== n.name) await this.told(() => this.save(n.kind, n.name, n.text, n, name), `It is called "${name}" now`);
  }
  async drop(n: Note): Promise<void> {
    await this.told(() => this.save(n.kind, n.name, null, n), `"${textOf(n, 'title') || n.name}" is deleted`);
  }
  async told(f: () => Promise<boolean>, said: string): Promise<boolean> {
    const ok = await this.shell.try(f);
    if (ok !== undefined) this.shell.say(ok ? said : 'Somebody changed it meanwhile. Look at it again first');
    return !!ok;
  }
}
