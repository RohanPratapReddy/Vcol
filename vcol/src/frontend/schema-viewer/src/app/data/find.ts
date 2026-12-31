import type { OpenFile } from '../state/files';
import type { ProgramInfo } from './code';
import { count } from './format';

export interface Found {
  readonly file: OpenFile;
  readonly database: string;
  readonly name: string;
  readonly view: boolean;
  readonly program?: ProgramInfo;
  readonly note: string;
}

/** Tables, views and programs of all open files whose names have all of these words (in small letters); those that begin with the first one come first. */
export function find(files: readonly OpenFile[], words: readonly string[], most: number): readonly Found[] {
  const out: (Found & { readonly rank: number })[] = [];
  const add = (f: Found): void => {
    const name = f.name.toLowerCase();
    if (words.every((w) => name.includes(w))) out.push({ ...f, rank: words[0] && !name.startsWith(words[0]) ? 1 : 0 });
  };
  for (const file of files) {
    for (const p of file.programs()?.objects ?? []) add({ file, database: p.database, name: p.name, view: false, program: p, note: files.length > 1 ? `${file.name}, ${p.kind}` : p.kind });
    for (const [database, c] of file.contents()) {
      const where = files.length > 1 ? `${file.name}, ${database}` : database;
      for (const t of c.tables) add({ file, database, name: t.name, view: false, note: `${where}, ${count(t.rows)}` });
      for (const v of c.views) add({ file, database, name: v, view: true, note: `${where}, view` });
    }
  }
  return out.sort((a, b) => a.rank - b.rank || a.name.localeCompare(b.name)).slice(0, most);
}
