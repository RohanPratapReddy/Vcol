import { DESK } from '../../../packages/common/wire/desk';
import type { Use } from '../../../packages/common/frame/use';
import type { Place } from '../../../packages/common/wire/link';

const KEY = 'vcol-git';
/** The place goes along with the copy of the session that a new window gets, so no name of a file stands in an address. */
function brought(): Place | null {
  const t = sessionStorage.getItem(KEY);
  sessionStorage.removeItem(KEY);
  if (location.hash !== '#git' || !t) return null;
  history.replaceState(null, '', location.pathname);
  try {
    const p = JSON.parse(t) as Partial<Place>;
    return typeof p.folder === 'number' && typeof p.path === 'string' ? { folder: p.folder, path: p.path } : null;
  } catch {
    return null;
  }
}
/** This window was opened for the code in a file system. */
export const FOR_GIT = brought();

/** Code in a file system, in a window of its own. The desktop program has one connection for one window: there it takes a place beside this one. */
export function openGit(from: Use, at: Place): void {
  if (!DESK) {
    sessionStorage.setItem(KEY, JSON.stringify(at));
    const w = open(`${location.pathname}#git`, '_blank', 'popup,width=1440,height=900');
    sessionStorage.removeItem(KEY);
    if (w) return;
  }
  void import('./git').then((m) => m.besideOf(from, at));
}
