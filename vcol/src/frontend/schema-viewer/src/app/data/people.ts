/** A user of the service as `vuc_list` gives it (backend/utils/users/ucred.h), as far as the page uses it. */
export interface AppUser {
  readonly idx: number;
  readonly name: string;
  readonly email: string | null;
  readonly oauth_issuer: string | null;
  readonly net_key: string | null;
  readonly password: boolean;
  readonly permissions: string | null;
  readonly status: 'active' | 'off';
  readonly must_change: boolean;
  readonly locked_until_ms: number | null;
  readonly login_ms: number | null;
}

export interface People {
  /** Whole paths: permissions name files by them. */
  readonly folders: readonly string[];
  readonly users: readonly AppUser[];
}

/** What is given most often. The last one is any other text. */
export const USUAL = [
  ['all, grant, users', 'Everything, also these users'],
  ['all, grant', 'Everything in all files'],
  ['select, insert, update, delete', 'Read and change rows in all files'],
  ['select', 'Only read all files'],
  ['', 'Nothing yet'],
] as const;

const ALL = 'select, insert, update, delete, create, alter, drop, execute';
/** The service writes the words of `all` out. */
const parts = (p: string): string => [...new Set(p.toLowerCase().replace(/\ball\b/, ALL).split(',').map((x) => x.trim()).filter(Boolean))].sort().join();

/** The number of a usual one; -1: another. */
export const usualOf = (permissions: string): number => USUAL.findIndex(([p]) => parts(p) === parts(permissions));

export const waysOf = (u: AppUser): string => [u.password ? 'password' : '', u.oauth_issuer ? hostOf(u.oauth_issuer) : '', u.net_key ? 'key of the network' : ''].filter(Boolean).join(', ') || 'no way yet';

function hostOf(url: string): string {
  try {
    return new URL(url).host;
  } catch {
    return url;
  }
}

export function stateOf(u: AppUser, now: number): string {
  if (u.status !== 'active') return 'switched off';
  if ((u.locked_until_ms ?? 0) > now) return 'locked after wrong passwords';
  return u.must_change ? 'has to change the password' : 'works';
}
