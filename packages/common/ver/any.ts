import type { Shell } from '../frame/shell';
import { CODE, VcolError } from '../wire/connection';
import { Link, Place, nameOf } from '../wire/link';
import type { Brief } from './family';
import { VersionsPlace } from './place';

/** What the service says about the versions of a file, whatever kind of file it is. */
export async function briefOf(link: Link, at: Place): Promise<Brief> {
  try {
    return await link.use<Brief>('versions', at, { do: 'brief' });
  } catch (e) {
    if (!(e instanceof VcolError) || e.code !== CODE.UNSUPPORTED || /\.vcolx?$/i.test(at.path)) throw e;
    throw new VcolError(e.code, `This program of Vcol is older than the page: it keeps versions only of files that end in .vcol, not of ${nameOf(at.path)}.`);
  }
}

/** The versions of a file in the app that one is in. An app that holds versions of its own shows them there. `keep`: to keep the file of now. */
export async function showVersions(shell: Shell, link: Link, at: Place, keep = false): Promise<void> {
  const own = shell.uses().find((u) => u.id === 'versions') as unknown as { take(at: Place): Promise<VersionsPlace> } | undefined;
  let f: VersionsPlace;
  if (own) f = await own.take(at);
  else {
    const use = shell.use() ?? shell.uses()[0]!;
    const there = shell.pages().map((p) => p.inputs['f']).find((x): x is VersionsPlace => x instanceof VersionsPlace && x.place.folder === at.folder && x.place.path === at.path);
    f = there ?? new VersionsPlace(use, (await briefOf(link, at)).sort, { folder: at.folder, path: at.path });
    if (there) void there.again();
  }
  if (!keep) return f.all();
  await f.settled;
  await f.keepNow();
}
