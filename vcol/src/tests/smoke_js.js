// The Node.js package from outside: tables, databases, an archive, versions, permissions, tasks. Run: node smoke_js.js FOLDER_OF_THE_PACKAGE
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const v = require(path.resolve(process.argv[2]));
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'vcol-js-'));
const at = (...p) => path.join(dir, ...p);
const ids = (t) => { try { return t.readSync().id.toArray().map(Number); } finally { t.close(); } };

async function table() {
  const p = at('t.vcol');
  const w = await v.Writer.open(p);
  await w.write({ id: [1, 2, 3], name: ['one', null, 'three'] });
  assert.equal((await w.finish()).rows, 3);
  const t = await v.Table.open(p);
  const c = await t.read();
  assert.deepEqual(c.id.toArray().map(Number), [1, 2, 3]);
  assert.deepEqual(c.name.toArray(), ['one', null, 'three']);
  await t.verify();
  t.close();
  await assert.rejects(v.Table.open(at('missing.vcol')));
  fs.writeFileSync(at('bad.vcol'), 'no table');
  await assert.rejects(v.Table.openSafe(at('bad.vcol')));
}

async function database() {
  const d = await v.Database.open(at('d.vcol'), { create: true });
  await d.exec('CREATE TABLE a (id int PRIMARY KEY, t text)');
  await d.exec("INSERT INTO a VALUES (1, 'x'), (2, 'y')");
  assert.equal((await d.exec('SELECT id, t FROM a WHERE id = 2')).rows.length, 1);
  await assert.rejects(d.exec('SELECT nothing FROM nowhere'));
  assert.equal((await d.checkProgram('CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END')).ok, true);
  assert.equal((await d.lookAtProgram('SELECT x FROM nowhere')).missing[0].name, 'nowhere');
  assert.match(d.setProgramSync('CREATE FUNCTION f() RETURNS int BEGIN RETURN 1; END', { name: 'g' }), /FUNCTION g\(\)/);
  assert.equal((await d.programChanges()).objects.length + (await d.programUses('table', 't')).length, 0);
  assert.deepEqual((await d.sheet({ do: 'list' })).sheets, []); assert.throws(() => d.sheetSync({ do: 'get', name: 'none' }));
  await d.texts({ do: 'save', text: 'KEY set written 1; KEY get written' }); assert.equal((await d.texts({ do: 'run' })).done, 2); await d.texts({ do: 'drop' });
  await d.sheet({ do: 'save', name: 'Late', table: 'a', sheet: { parameters: { n: 1 }, steps: [{ do: 'filter', where: '=[id]>n' }] } });
  assert.deepEqual((await v.blocks({ sheet: 'Late' }, at('d.vcol'))).rows, [[2, 'y']]); await d.sheet({ do: 'drop', name: 'Late' });
  await assert.rejects(d.alterProgram({ kind: 'function', name: 'f', to: 'g' })); await assert.rejects(d.importPrograms('SELECT 1')); await assert.rejects(d.changeRights('GRANT select ON * TO nobody'), /command 1/);
  await d.beginTrial(); assert.deepEqual(await d.endTrial(), []);
  assert.deepEqual((await d.step({ do: 'start', text: 'SELECT 7', ms: 5000 })).commands[0].rows, [[7]]);
  assert.equal(d.checkProgramSync('CREATE FUNCTION f() RETURNS int BEGIN RETRUN 1; END').ok, false);
  assert.equal((await d.programs(true)).objects.length, 0);
  await assert.rejects(d.approvePrograms('00')); await assert.rejects(d.dropProgram('function', 'f')); await assert.rejects(d.login('a', 'b')); await d.logout();
  assert.equal((await d.exec('SELECT t FROM a WHERE id = ?', [1])).rows.length, 1);
  await d.doc({ insert: 'o', documents: [{ _id: 1, a: 'x' }] });
  assert.match(JSON.stringify(await d.doc({ find: 'o' })), /"a":"x"/);
  const k = await d.keys();
  const c = k.connect();
  await c.run('SET', 'k', 'v');
  assert.equal(String(await c.run('GET', 'k')), 'v');
  await k.close();
  await d.close();
}

async function archive() {
  fs.mkdirSync(at('in', 'sub'), { recursive: true });
  fs.writeFileSync(at('in', 'a.txt'), 'first line\nneedle here\n');
  fs.writeFileSync(at('in', 'sub', 'b.bin'), Buffer.alloc(100000, 7));
  const p = at('a.vcola');
  const packed = await v.Archive.pack(at('in'), p);
  assert.equal(packed.files, 2); assert.equal(packed.notes.length, 0);
  assert.equal(await v.Archive.isArchive(p), true);
  assert.equal(v.Archive.isArchiveSync(at('t.vcol')), false);
  const a = await v.Archive.open(p, { write: true });
  assert.equal(Buffer.from(await a.read('a.txt')).toString(), 'first line\nneedle here\n');
  assert.deepEqual([...await a.read('sub/b.bin', { start: 99998, count: 10 })], [7, 7]);
  assert.equal((await a.grep('needle'))[0].line, 2);
  assert.equal(a.findSync('**/*.bin').length, 1);
  await a.put('new.txt', 'new');
  await assert.rejects(a.change(async (x) => { await x.put('never.txt', 'x'); throw new Error('stop'); }), /stop/);
  await assert.rejects(a.stat('never.txt'));
  await a.move('new.txt', 'sub/moved.txt');
  await a.remove('a.txt');
  assert.equal((await a.test()).notes.length, 0);
  await a.unpack(at('out'));
  await a.close();
  assert.equal(fs.readFileSync(at('out', 'sub', 'moved.txt'), 'utf8'), 'new');
  assert.equal(fs.existsSync(at('out', 'a.txt')), false);
}

async function versions() {
  const p = at('v.vcol');
  const put = async (file, rows, options) => { const w = await v.Writer.open(file, options); await w.write({ id: rows }); await w.finish(); };
  await put(p, [1, 2, 3]);
  assert.equal(await v.Versions.exist(p), false);
  const f = await v.Versions.init(p, { author: 'smoke' });
  assert.equal(f.path, p); assert.equal(v.Versions.existSync(p), true);
  await f.branch('dev');
  await put(await f.work('dev'), [4], { mode: v.WriteMode.Append });
  const made = await f.commit('a row more', { branch: 'dev' });
  assert.equal(made.changed, true);
  assert.deepEqual(ids(v.Table.openSync(p + '@dev')), [1, 2, 3, 4]);
  assert.deepEqual(ids(v.Table.openSync(p)), [1, 2, 3]);
  assert.equal((await f.diff('main', 'dev')).same, false);
  assert.equal((await f.merge('dev', 'main')).waits, false);
  assert.deepEqual(ids(v.Table.openSync(p + '@main')), [1, 2, 3, 4]);
  assert.equal((await f.verify('dev')).bad, 0);
  assert.equal((await f.branches()).length, 2);
  await assert.rejects(f.show('no-such-name'));
  // what may be done with a file
  const r = at('r.vcol');
  await put(r, [1]);
  assert.equal((await v.setPermissions(r, 'readonly')).name, 'readonly');
  await assert.rejects(put(r, [2], { mode: v.WriteMode.Append }));
  assert.equal(v.setPermissionsSync(r, 'all').name, 'all');
}

async function disk() {
  const p = at('disk.vcol'); await v.FileSystem.make(p); const f = await v.FileSystem.open(p);
  await f.folder('/notes'); await f.keepVersions(5); await f.put('/notes/a.txt', Buffer.from('hello')); f.putSync('/notes/a.txt', Buffer.from('hello again')); await f.put('/notes/none', Buffer.alloc(0));
  await f.write('/notes/a.txt', 0, Buffer.from('H')); assert.equal(Buffer.from(await f.read('/notes/a.txt')).toString(), 'Hello again'); assert.equal((await f.read('/notes/none')).length, 0);
  assert.deepEqual((await f.list('/notes')).map((e) => e.name), ['a.txt', 'none']); assert.ok(f.versionsSync('/notes/a.txt').length >= 1);
  assert.equal((await f.git({ do: 'state' })).name, 'Git'); assert.ok((await f.code({ do: 'tools' })).some((x) => x.name === 'rust')); await assert.rejects(f.git({ do: 'log', folder: '/notes' })); await f.close();
  fs.writeFileSync(at('note.md'), '# Title\n\nSome *text*.\n'); assert.equal((await v.view('kind', { path: at('note.md') })).kind, 'markdown');
  const { view } = await v.view('open', { path: p, place: 'notes/a.txt', kind: 'text' }); await v.view('ask', { view, ask: { do: 'find', find: 'again' } }); await v.view('close', { view });
  fs.writeFileSync(at('find.log'), 'a\nneedle 12\n'); const r = await v.search('find', { pattern: 'needle \\d+', path: at('find.log') }); assert.equal(r.hits.length, 1); assert.equal(r.hits[0].line, 2);
  {
    const c = (await v.channel('new', { size: 2 })).channel, late = v.channel('receive', { channel: c });
    await v.channel('send', { channel: c, value: { a: [1, null] } }); assert.deepEqual(await late, { value: { a: [1, null] } }); await v.channel('free', { channel: c });
    assert.equal((await v.folder('name', { values: { day: '2026-12-30' } })).name, 'day=2026-12-30'); assert.equal(typeof (await v.users('place')).exists, 'boolean');
    await assert.rejects(v.far('close', { far: 99 }), /no far/); assert.deepEqual(await v.replica('list'), []); assert.deepEqual((await v.tidy('.', [{ files: 'nothing', days: 1 }])).files, []);
  }
  assert.equal((await v.office('state')).name, 'LibreOffice'); assert.equal((await v.ffmpeg('state')).name, 'FFmpeg');
}
async function tasks() {
  const r = await v.work('sql', { path: at('d.vcol'), sql: 'SELECT count(*) AS n FROM a' });
  assert.match(JSON.stringify(r), /2/);
  assert.ok((await v.blocks({ do: 'catalog' })).functions.length > 600);
  assert.deepEqual((await v.blocks({ do: 'run', table: 'a', steps: [{ do: 'group', values: [{ formula: '=COUNTA([' + (await v.blocks({ do: 'columns', table: 'a' }, at('d.vcol'))).columns[0].name + '])*2', name: 'n' }] }] }, at('d.vcol'))).rows, [[4]]);
  await v.excel('export', { path: at('d.vcol'), to: at('book.xlsx') });
  assert.ok((await v.excel('sheets', { from: at('book.xlsx') })).length >= 1);
  assert.equal((await v.excel('import', { from: at('book.xlsx'), path: at('book.vcol'), noNames: true })).sheets.length, 1);
  await v.write(v.tableAddress(at('many.vcol'), 'main', 'a'), { id: [1, 2] });
  await v.tables('add', at('many.vcol'), { table: 'A', rows: [{ id: 3 }] });
  assert.deepEqual(await v.tables('list', at('many.vcol')), { tables: [{ name: 'a', id: 0, rows: 2 }, { name: 'A', id: 1, rows: 1 }], named: true });
  assert.deepEqual(await v.history('state', at('many.vcol')), { on: false, exists: false });
  assert.deepEqual((await v.dataset('save', at('many.vcol'), { revision: 0, objects: [{ number: 0, kind: 'input', name: 'rate', text: { value: 1.5 } }] })).numbers, [1]);
  assert.equal((await v.dataset('get', at('many.vcol'), { number: 1 })).text.value, 1.5); await assert.rejects(v.dataset('drop', at('many.vcol'), { revision: 0, numbers: [1] }));
  assert.equal((await v.history('on', at('many.vcol'), { most: 300 })).index_bytes, 2);
  assert.equal((await v.history('list', at('many.vcol'))).entries[0].how, 'switched on');
  assert.equal((await v.history('off', at('many.vcol'))).on, false);
  assert.equal((await v.identity('show', at('many.vcol'))).uid.length, 128); assert.equal((await v.filelog('state', at('many.vcol'))).on, false); assert.equal((await v.descriptions('list', at('many.vcol'))).of, 'versions');
  assert.ok((await v.config('list', at('many.vcol'))).files.length >= 2); assert.equal((await v.config('check', at('many.vcol'))).wrong, 0);
  await v.pack('pack', { what: [at('many.vcol')], to: at('many.pkg.vcol') }); assert.equal((await v.pack('check', { path: at('many.pkg.vcol') })).wrong, 0);
  assert.equal((await v.autosave('set', { path: at('many.vcol'), after_ms: 4000 })).after_ms, 4000); assert.equal((await v.autosave('reset', { path: at('many.vcol') })).own, false);
  assert.equal((await v.nested('info', { path: at('many.pkg.vcol') })).use, 'package'); assert.equal((await v.nested('verify', { path: at('many.pkg.vcol') })).wrong.length, 0);
  await v.partitions('write', at('s.ptn.lku'), { table: 't', rows: [{ id: 1, x: 'a' }, { id: 2, x: 'b' }, { id: 3, x: 'c' }], split: { rows: 2 }, columnSets: [['id']] });
  assert.deepEqual((await v.partitions('read', at('s.ptn.lku'), { table: 't', ids: [2, 0] })).data, [{ id: 3, x: 'c' }, { id: 1, x: 'a' }]);
  await assert.rejects(v.blocks({ do: 'run', steps: [{ do: 'nothing' }], table: 'a' }, at('d.vcol')));
  await assert.rejects(async () => v.work('no such task', {}));
  assert.equal(await v.work.drain(5000), 0);
}

(async () => {
  for (const f of [table, database, archive, versions, disk, tasks]) { try { await f(); } catch (e) { e.message = f.name + ': ' + e.message; throw e; } }
  fs.rmSync(dir, { recursive: true });
  console.log('smoke_js: OK ' + process.version);
})().catch((e) => { console.error(e); process.exit(1); });
