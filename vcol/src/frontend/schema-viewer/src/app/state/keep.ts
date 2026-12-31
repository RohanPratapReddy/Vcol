import { DESK } from '../wire/desk';

/**
 * Small things for the next start, such as sizes and colours. In a browser in a cookie, because the address has another port each time; every
 * program on 127.0.0.1 can read and write those, so nothing about files goes there, and nothing in them is believed. The desktop program has
 * a storage that belongs to it.
 */
export function keep(name: string, value: string): void {
  try {
    if (DESK) localStorage.setItem(name, value);
    else document.cookie = `${name}=${encodeURIComponent(value)}; path=/; max-age=31536000; samesite=strict`;
  } catch {
    // switched off: then it lasts until the end
  }
}

export function kept(name: string): string | null {
  try {
    if (DESK) return localStorage.getItem(name);
    const raw = document.cookie.split('; ').find((c) => c.startsWith(`${name}=`));
    return raw ? decodeURIComponent(raw.slice(name.length + 1)) : null;
  } catch {
    return null;
  }
}
