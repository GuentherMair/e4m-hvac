'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

const root = path.resolve(__dirname, '../..');
const dirs = [path.join(root, 'web/src'), __dirname];

const files = dirs.flatMap((d) =>
  fs.readdirSync(d).filter((f) => f.endsWith('.js')).map((f) => path.join(d, f)));

test('there are JS files to check', () => {
  assert.ok(files.some((f) => f.endsWith('app.js')));
  assert.ok(files.some((f) => f.endsWith('temp.js')));
});

for (const f of files) {
  test(`node --check ${path.relative(root, f)}`, () => {
    execFileSync(process.execPath, ['--check', f], { stdio: 'pipe' });
  });
}

test('sources never use dynamic HTML or code sinks', () => {
  const bad = /innerHTML|outerHTML|insertAdjacentHTML|document\.write|\beval\s*\(|new Function|javascript:/;
  for (const f of files.filter((x) => x.includes('web/src'))) {
    assert.doesNotMatch(fs.readFileSync(f, 'utf8'), bad, f);
  }
});
