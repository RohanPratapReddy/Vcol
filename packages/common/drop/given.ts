import type { Data } from '../wire/desk';

/** One file that a person gave to the page. path: with the folder that it came in, if it was one. */
export interface Given {
  readonly path: string;
  readonly data: Data;
}
/** So many files of one drop are looked at here; the service has a limit of its own. */
export const MOST = 20_000;

/** Whether there are files in it, not a text or a tab that is moved. */
export const hasFiles = (t: DataTransfer | null): boolean => !!t && [...t.types].includes('Files');

const fileOf = (e: FileSystemFileEntry): Promise<File> => new Promise((ok, no) => e.file(ok, no));
const someOf = (r: FileSystemDirectoryReader): Promise<FileSystemEntry[]> => new Promise((ok, no) => r.readEntries(ok, no));

/** All files of a drop, those of its folders too. It has to be called while the drop is handled: later the browser has forgotten them. */
export async function ofDrop(t: DataTransfer): Promise<readonly Given[]> {
  const entries = [...t.items].flatMap((i) => (i.kind === 'file' ? [i.webkitGetAsEntry()] : [])).filter((e) => !!e);
  const plain = [...t.files];
  const out: Given[] = [];
  const add = async (e: FileSystemEntry): Promise<void> => {
    if (out.length > MOST) return;
    if (e.isFile) {
      out.push({ path: e.fullPath.replace(/^\/+/, ''), data: await fileOf(e as FileSystemFileEntry) });
      return;
    }
    // a reader gives a hundred at a time, and nothing at the end
    const r = (e as FileSystemDirectoryEntry).createReader();
    for (let some = await someOf(r); some.length && out.length <= MOST; some = await someOf(r)) for (const x of some) await add(x);
  };
  if (!entries.length) return plain.map((f) => ({ path: f.name, data: f }));
  for (const e of entries) await add(e);
  return out;
}

/** The window of the browser for files, or for a whole folder. Nothing: it was closed. */
export function ofPicker(folder: boolean, many = true): Promise<readonly Given[]> {
  return new Promise((ok) => {
    const i = document.createElement('input');
    i.type = 'file';
    i.multiple = many;
    i.webkitdirectory = folder;
    i.addEventListener('change', () => ok([...(i.files ?? [])].map((f) => ({ path: f.webkitRelativePath || f.name, data: f }))));
    i.addEventListener('cancel', () => ok([]));
    i.click();
  });
}
