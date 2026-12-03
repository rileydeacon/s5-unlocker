#!/usr/bin/env node
// Ground-truth check for patch sites.
//
//   node tools/parity/anchors.mjs
//
// Every entry in the installer's patch tables carries a "stock" value that the
// preflight verifies on the camera before writing. If that value is wrong the
// install aborts (safe, but useless). This tool answers, for the addresses that
// issue #12 needs, "do we have on-camera evidence for this stock value?".
//
// Evidence sources, in order of strength:
//   1. SIG_CHECKS in docs/index.html  (read live by the installer itself)
//   2. logs/*.txt dumps from mac-cli/extract.sh (read-only probe, op 0x9B)
import fs from 'fs';
import path from 'path';
import { loadInstaller } from './lib/page.mjs';

const here = path.dirname(new URL(import.meta.url).pathname);
const repo = path.resolve(here, '../..');
const api = loadInstaller(path.join(repo, 'docs/index.html'));

// the six shared 5.9K scaler immediates + the readout/label addresses touched by
// CinemaScope 24p (see docs/plan-issue-12.md §3)
const SITES = [
  ['s3 w', 0x8656E0E4, 0xF241, 0x7000],
  ['s3 w ', 0x8656E0E6, null, null],
  ['s3 h', 0x8656E0EA, 0xF640, 0x40F0],
  ['s3 h ', 0x8656E0EC, null, null],
  ['s4 w', 0x866DF896, 0xF241, 0x7000],
  ['s4 w ', 0x866DF898, null, null],
  ['s4 h', 0x866DF89C, 0xF640, 0x40F0],
  ['s4 h ', 0x866DF89E, null, null],
  ['vcl w', 0x877C1E9E, 0xF241, 0x7E00],
  ['vcl w ', 0x877C1EA0, null, null],
  ['vcl h', 0x877C1EA2, 0xF640, 0x4BF0],
  ['vcl h ', 0x877C1EA4, null, null],
];

// ---- evidence 1: SIG_CHECKS ------------------------------------------------
const anchors = new Map();
for (const [addr, allowed, name] of api.SIG_CHECKS) {
  anchors.set(addr >>> 0, { allowed: allowed.map(v => v & 0xFFFF), name });
}

// ---- evidence 2: probe logs ------------------------------------------------
const probe = new Map();
const logDir = path.join(repo, 'logs');
if (fs.existsSync(logDir)) {
  for (const f of fs.readdirSync(logDir)) {
    if (!f.endsWith('.txt')) continue;
    const text = fs.readFileSync(path.join(logDir, f), 'utf8');
    for (const line of text.split('\n')) {
      const m = /^\s{2,}([0-9A-Fa-f]{8}):\s*(.*)$/.exec(line);
      if (!m) continue;
      let base = parseInt(m[1], 16);
      const body = m[2];
      const hws = (body.replace(/\|/g, ' ').match(/\b[0-9A-Fa-f]{4}\b/g) || []).map(h => parseInt(h, 16));
      if (!hws.length) continue;
      // the `pipeline` dump prints 8 halfwords starting at (anchor - 4); hex/table
      // dumps print 8 starting at the printed address.
      if (body.includes('|')) base -= 4;
      hws.forEach((v, i) => {
        const a = base + i * 2;
        if (!probe.has(a)) probe.set(a, []);
        probe.get(a).push({ v, file: f });
      });
    }
  }
}

function evidence(addr) {
  const out = [];
  const a = anchors.get(addr);
  if (a) out.push('SIG_CHECKS:' + a.name);
  const p = probe.get(addr);
  if (p) out.push('log:' + [...new Set(p.map(x => x.file))].join(','));
  return out;
}

function probeValue(addr) {
  const p = probe.get(addr);
  return p && p.length ? p[0].v : null;
}

let missing = 0;
console.log('addr        site   stock   evidence');
for (const [name, addr, hw1, hw2] of SITES) {
  const want = hw1 === null ? '      ' : (hw1.toString(16).toUpperCase() + ' ' + hw2.toString(16).toUpperCase());
  const ev = evidence(addr);
  if (!ev.length && hw1 !== null) missing++;
  let mark = '';
  if (hw1 !== null) {
    const a = probeValue(addr), b = probeValue(addr + 2);
    if (a === hw1 && b === hw2) mark = ' PAIR OK';
    else if (a === hw1) mark = ' hw1 OK';
    else if (a !== null) mark = ' value=0x' + a.toString(16).toUpperCase();
    else if (b === hw2) mark = ' hw2 OK (0x' + b.toString(16).toUpperCase() + ')';
  }
  console.log(`0x${addr.toString(16).toUpperCase()}  ${name.padEnd(6)} ${want.padEnd(8)} ${(ev.join(' ') || 'MISSING') + mark}`);
}

const total = SITES.filter(s => s[2] !== null).length;
console.log(`\n${total - missing}/${total} patchable sites have any on-camera evidence.`);
if (missing) {
  console.log('Read-only probe runs still needed for the remaining sites:');
  for (const [lo] of [[0x8656E0E0], [0x866DF890], [0x877C1E90]]) {
    console.log(`  ./s5_raw_probe hex 0x${lo.toString(16).toUpperCase()} 0x30`);
  }
}
process.exit(0);
