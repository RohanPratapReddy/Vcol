'use strict';
/* fs.js: a file system inside one .vcol file. index.js gives it what it needs (see the end of this file): only shapes are here. All options and results: porting/tools/fs/fs.h
 * Every call is there twice: read() gives a promise, readSync() waits. */

/* name: [what it is called in C, the names of its arguments, what the answer is: 'bytes', one field of it, or all of it]. 'data': the bytes; '...': an object with further options */
const calls = {
  stat: ['stat', ['path']], list: ['list', ['path', '...']], folder: ['folder', ['path', '...']], remove: ['remove', ['path', '...']], move: ['move', ['path', 'to', '...']],
  link: ['link', ['path', 'target']], name: ['name', ['path', 'to']], time: ['time', ['path', 'mtime_ms']],
  read: ['read', ['path', '...'], 'bytes'], put: ['put', ['path', 'data']], write: ['write', ['path', 'start', 'data']], cut: ['cut', ['path', 'size']],
  attrs: ['attrs', ['path']], attr: ['attr', ['path', 'name'], 'bytes'], setAttr: ['attr_set', ['path', 'name', 'data']], removeAttr: ['attr_remove', ['path', 'name']],
  versions: ['versions', ['path']], keepVersions: ['versions_keep', ['most', 'gap_ms']], saveVersion: ['version_save', ['path'], 'no'], readVersion: ['version_read', ['path', 'no', '...'], 'bytes'],
  restoreVersion: ['version_restore', ['path', 'no']], dropVersion: ['version_drop', ['path', 'no']],
  perm: ['perm', ['path', 'mode', 'perm']], owner: ['owner', ['path', 'owner', 'group']], policy: ['policy', ['path', 'policy', '...']], rules: ['rules', ['path']],
  addRule: ['rule_add', ['path', '...'], 'id'], removeRule: ['rule_remove', ['path', 'id']], why: ['why', ['path', 'who']],
  users: ['users', []], addUser: ['user_add', ['name', '...'], 'id'], suspendUser: ['user_suspend', ['who', 'suspended']],
  members: ['members', []], addMember: ['member_add', ['member', 'of', '...']], removeMember: ['member_remove', ['member', 'of']],
  tenants: ['tenants', []], addTenant: ['tenant_add', ['name', '...'], 'id'], limitTenant: ['tenant_limits', ['id', 'bytes_most', 'entries_most']], suspendTenant: ['tenant_suspend', ['id', 'suspended']],
  removeTenant: ['tenant_remove', ['id']],
  log: ['log', ['what']], dataFiles: ['data_files', ['most']], check: ['check', ['...']], clean: ['clean', []], join: ['join', []], alike: ['alike', []],
  git: ['git', ['ask']],
  code: ['code', ['ask']],
};

module.exports = ({ native, json, options, Turns, bad, dispose, asyncDispose }) => {
  const utf8 = new TextDecoder('utf-8', { ignoreBOM: true }), KEY = {};
  const args = (what, o, data) => [json({ ...options(o), do: what }), data];
  const answer = (b, as) => {
    if (as === 'bytes') return b ?? new Uint8Array(0);
    const x = b?.length ? JSON.parse(utf8.decode(b)) : null;
    return as && x ? x[as] : x;
  };
  const now = (what, o, as, data) => answer(native.fs(...args(what, o, data)), as);
  const later = async (what, o, as, data) => answer(await native.fsAsync(...args(what, o, data)), as);

  /** The task of FileSystem.care. */
  class Care {
    constructor(id) { this.id = id; }
    state() { return later('care_state', { care: this.id }); }
    /** Ends it between two steps, and waits for that. */
    async stop() { const care = this.id; this.id = 0; if (care) await later('care_stop', { care }); }
  }
  /** Folders and files in one file, with rights, older versions and tenants. user: who asks, a name or a number; none: the administrator. Whoever writes this must have checked who it is. */
  class FileSystem {
    constructor(key, handle) {
      if (key !== KEY) throw new TypeError('use FileSystem.open');
      this.handle = handle;
      this.turns = new Turns();
    }
    static make(file, o) { return later('make', { ...o, file }); }
    static makeSync(file, o) { return now('make', { ...o, file }); }
    static async open(file, o) { return new FileSystem(KEY, await later('open', { ...o, file }, 'handle')); }
    static openSync(file, o) { return new FileSystem(KEY, now('open', { ...o, file }, 'handle')); }
    /** A task that looks after the file by itself. o: every_s (0: once), alike, join, clean, check. */
    static async care(file, o) { return new Care(await later('care', { ...o, file }, 'care')); }
    async close() { const handle = this.handle; if (!handle) return; this.handle = 0; await this.turns.next(() => later('close', { handle })); }
    closeSync() { const handle = this.handle; if (!handle) return; this.handle = 0; now('close', { handle }); }
    async [asyncDispose]() { await this.close(); }
    [dispose]() { this.closeSync(); }
  }
  for (const [name, [what, names, as]] of Object.entries(calls)) {
    const call = (self, a) => {
      if (!self.handle) throw bad('the file system is closed');
      let o = {}, data;
      names.forEach((key, k) => {
        if (key === 'data') { if (a[k] == null) throw bad(`${name} needs bytes or a text`); data = a[k]; }
        else if (key === '...') o = { ...a[k], ...o };
        else if (a[k] !== undefined) o[key] = a[k];
      });
      return [what, { ...o, handle: self.handle }, as, data];
    };
    const hidden = (value) => ({ value, writable: true, configurable: true });
    Object.defineProperty(FileSystem.prototype, name, hidden(async function (...a) { const c = call(this, a); return this.turns.next(() => later(...c)); }));
    Object.defineProperty(FileSystem.prototype, name + 'Sync', hidden(function (...a) { return now(...call(this, a)); }));
  }
  return { FileSystem, Care };
};
