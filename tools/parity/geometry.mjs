#!/usr/bin/env node
// Geometry self-test: does every profile produce the right scaler immediates
// for stock modes *and* for the scope modes?
//
//   node tools/parity/geometry.mjs            # assert the working tree
//   node tools/parity/geometry.mjs --page docs/index.html
//
// Rules (NTSC 5.9K family, QID 0xF1 = CinemaScope 24p slot, 0x9B = CinemaScope 48p):
//   * QID 0xF1 with scope24 on   -> 5952 / 2432   (the configured scope size)
//   * any other QID, or scope24 off -> 5888 / 3312  (stock 5.9K 30p)
//   * QID 0x9B with scope48 on   -> 1600 / 800    (2.40:1)
//   * any other QID, or scope48 off -> 2160 / 1080 (stock 4K 60p)
//
// v2.1 fails this for every QID != 0xF1: the 5.9K immediates are patched
// statically, so stock 5.9K 30p inherits the scope geometry (issue #12).
import { loadInstaller } from './lib/page.mjs';
import { GeometryModel, QID_SWEEP, SITES_4K } from './lib/geometry.mjs';
import * as P from './lib/profiles.mjs';
import path from 'path';

const argv = process.argv.slice(2);
const pageArg = argv.includes('--page') ? argv[argv.indexOf('--page') + 1] : null;
const page = pageArg || path.resolve(path.dirname(new URL(import.meta.url).pathname), '../../docs/index.html');
const quick = argv.includes('--quick');
const verbose = argv.includes('--verbose');

const api = loadInstaller(page);
const SCOPE_QID24 = 0xF1;
const SCOPE_QID48 = 0x9B;

let checked = 0;
const failures = [];
const seen = new Set();

for (const p of P.all({ quick })) {
  const opts = P.toOptions(p);
  const k = JSON.stringify(opts);
  if (seen.has(k)) continue;          // PAL collapses the scope axes
  seen.add(k);

  let patched;
  try {
    patched = api.collectV21Patches(opts);
  } catch (e) {
    failures.push({ profile: P.key(p), qid: '-', want: 'buildable', got: e.message });
    continue;
  }
  const model = new GeometryModel({
    all16: patched.all16,
    hooksBlob: patched.hooksBlob,
    copyDst: api.COPY_DST_UNCACHED,
    hooksOff: api.HOOKS_OFF_IN_BLOB,
  });

  const scope24 = !!opts.scope24;
  const scope48 = !!opts.scope48;
  const [fw, fh] = scope24 ? api.SCOPE24_RES[opts.scope24_res].slice(0, 2) : [5888, 3312];
  const fh48 = opts.scope48_exact ? 1600 : 1600;   // both 48p variants are 3840x1600
  const h4k = scope48 ? fh48 : 2160;

  for (const qid of QID_SWEEP) {
    const g = model.snapshot(qid);
    const isScope24 = scope24 && qid === SCOPE_QID24;
    const isScope48 = scope48 && qid === SCOPE_QID48;
    const want = {
      w59: isScope24 ? fw : 5888,
      h59: isScope24 ? fh : 3312,
      h4k: SITES_4K.map(s => (isScope48 ? s.scope : s.stock)),
    };
    const got = { w59: g.w59[0], h59: g.h59[0], h4k: g.h4k[0] };
    const ok = g.w59.every(v => v === want.w59) &&
               g.h59.every(v => v === want.h59) &&
               g.h4k.every((v, i) => v === want.h4k[i]);
    checked++;
    if (!ok) {
      failures.push({
        profile: P.key(p),
        qid: '0x' + qid.toString(16).toUpperCase(),
        want: `w59=${want.w59} h59=${want.h59} h4k=${want.h4k.join('/')}`,
        got: `w59=${g.w59.join('/')} h59=${g.h59.join('/')} h4k=${g.h4k.join('/')}`,
      });
    } else if (verbose) {
      console.log('ok', P.key(p), 'qid', qid.toString(16), JSON.stringify(g));
    }
  }
}

const uniq = new Map();
for (const f of failures) {
  const k = f.want + ' => ' + f.got;
  if (!uniq.has(k)) uniq.set(k, { ...f, n: 1 });
  else uniq.get(k).n++;
}

console.log(`geometry: ${checked} (profile, QID) checks, ${failures.length} failed`);
for (const [, f] of [...uniq].slice(0, 12)) {
  console.log(`  FAIL ${f.profile}  qid ${f.qid}`);
  console.log(`       want ${f.want}`);
  console.log(`       got  ${f.got}   (${f.n} similar)`);
}
process.exit(failures.length ? 1 : 0);
