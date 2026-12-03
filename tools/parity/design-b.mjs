// Design B (issue #12) prototype + hook-window size measurement.
//
//   node docs/design-b-prototype.mjs
//
// Pulls the real Thumb encoders out of docs/index.html, emits each candidate
// hook layout, and prints the resulting HOOKS_MAX_LEN (288 B) usage.
// Nothing here is installed on a camera; it is a size/layout model only.

// Prototype + size measurement for Design B (issue #12), round 2.
import fs from 'fs';

import { fileURLToPath } from 'url';
import path from 'path';
const here = path.dirname(fileURLToPath(import.meta.url));
const src = fs.readFileSync(path.join(here, '../..', 'docs/index.html'), 'utf8');
function grab(name) {
  const i = src.search(new RegExp('function ' + name + '\\s*\\('));
  let j = i, d = 0;
  while (true) { if (src[j] === '{') d++; else if (src[j] === '}') { d--; if (!d) break; } j++; }
  return src.slice(i, j + 1);
}
const E = new Function(grab('encodeMovw') + grab('encodeBw') + grab('encBcond') + grab('encB') +
  grab('encLdrPc') + 'return {encodeMovw,encodeBw,encBcond,encB,encLdrPc};')();
const { encodeMovw, encodeBw, encBcond, encB, encLdrPc } = E;

const BASE = 0x070DD510, LIMIT = 0x120;
const QID_ADDR = 0x08CC553A;

// 24p: width+height immediates of the three scaler stages (0x86.. alias)
const SITES24 = [
  [0x8656E0E4,  0, 5888, 5952], [0x8656E0EA,  0, 3312, 2432],
  [0x866DF896,  0, 5888, 5952], [0x866DF89C,  0, 3312, 2432],
  [0x877C1E9E, 14, 5888, 5952], [0x877C1EA2, 11, 3312, 2432],
];
const SITES48 = [
  [0x8656E026,  7, 2160, 1600], [0x866DF866, 10, 2160, 1600],
  [0x86794EB4, 11, 2160, 1600], [0x877C1820,  2, 1080,  800],
];

class Emitter {
  constructor() { this.hw = []; this.labels = {}; }
  get pc() { return BASE + this.hw.length * 2; }
  mark(n) { this.labels[n] = this.pc; }
  lbl(n) { return (n in this.labels) ? this.labels[n] : ((this.pc + 8) & ~3); }
  e(v) { this.hw.push(v & 0xFFFF); }
  e32(a, b) { this.hw.push(a & 0xFFFF, b & 0xFFFF); }
  eU32(v) { this.hw.push(v & 0xFFFF, (v >>> 16) & 0xFFFF); }
  align() { while (this.pc & 3) this.e(0xBF00); }
  size() { return this.hw.length * 2; }
}

// ---------------------------------------------------------------------------
// B1  one hook, table-driven, self-patching (writes the uncached 0x86.. alias,
//     then invalidates I-cache once).
// ---------------------------------------------------------------------------
function buildB1(sites) {
  const x = new Emitter(); const L = x.labels;
  const ldr = (name, rt) => x.e(encLdrPc(x.pc, x.lbl(name), rt));

  x.mark('geom');
  x.e(0xB50F);                              // push {r0-r3,lr}
  ldr('c_qid', 2);  x.e(0x8812);            // ldr r2,=QID ; ldrh r2,[r2]
  ldr('c_last', 3); x.e(0x8819);            // ldr r3,=last ; ldrh r1,[r3]
  x.e(0x428A);                              // cmp r2,r1
  x.e(encBcond(x.pc, x.lbl('ret'), 0));     // beq ret
  x.e(0x801A);                              // strh r2,[r3]
  ldr('c_sqid', 1); x.e(0x8809);            // ldr r1,=scope_qid ; ldrh r1,[r1]
  x.e(0x428A);                              // cmp r2,r1
  x.e(encBcond(x.pc, x.lbl('stk'), 1));     // bne stk
  ldr('t_scope', 0);
  x.e(encB(x.pc, x.lbl('loop')));
  x.mark('stk');
  ldr('t_stock', 0);
  x.mark('loop');
  ldr('t_sites', 1);
  x.e(0x2200 | (sites.length & 0xFF));      // movs r2,#N
  x.mark('l2');
  x.e32(0x680B, 0xF810);                    // ldr r3,[r1] ; ldrh r0,[r0]  (post-inc form below)
  x.e(0x3104);                              // add r1,#4
  x.e(0x3002);                              // add r0,#2
  x.e(0x8018);                              // strh r0,[r3]
  x.e(0x3A01);                              // subs r2,#1
  x.e(0xD1F7);                              // bne l2
  ldr('c_icache', 0);                       // ldr r0,=&icache_inval
  x.e32(0x4780, 0xBF00);                    // blx r0 ; nop
  x.mark('ret');
  x.e(0xBD0F);                              // pop {r0-r3,pc}
  x.align();
  x.mark('c_qid');   x.eU32(QID_ADDR);
  x.mark('c_last');  x.eU32(0x070DD5F0);    // 1 halfword of scratch
  x.mark('c_sqid');  x.eU32(QID_ADDR + 0x12);
  x.mark('c_icache');x.eU32(0x06410027);    // icache_inval, Thumb
  x.mark('t_sites'); x.eU32(0x070DD600);
  x.mark('t_stock'); x.eU32(0x070DD650);
  x.mark('t_scope'); x.eU32(0x070DD6A0);
  // the tables themselves, appended to the blob
  x.mark('data_sites'); for (const s of sites) x.eU32((s[0] & 0x7FFFFFFF) >>> 0);
  x.mark('data_stock'); for (const s of sites) x.e(s[2]);
  x.mark('data_scope'); for (const s of sites) x.e(s[3]);
  return x;
}

// ---------------------------------------------------------------------------
// B2  per-site selector: ldr qid, cmp, movw stock, it eq, movw scope, b.w back
// ---------------------------------------------------------------------------
function buildB2(sites) {
  const x = new Emitter();
  sites.forEach(([site, rd, stock, scope], i) => {
    const n = 's' + i;
    x.mark(n);
    x.e(encLdrPc(x.pc, x.lbl('c_qid'), 3));
    x.e(0x881B);                                        // ldrh r3,[r3]
    x.e(0x2B00 | (0x9B & 0xFF));                        // cmp r3,#scopeQID
    x.e32(...encodeMovw(rd, stock));                    // movw rD,stock
    x.e(0xBF08);                                        // it eq
    x.e32(...encodeMovw(rd, scope));                    // movweq rD,scope
    x.e32(...encodeBw(x.pc, ((site & 0x7FFFFFFF) + 4) >>> 0)); // b.w site+4
    x.align();
  });
  x.mark('c_qid');
  x.eU32(QID_ADDR);
  return x;
}

const show = a => (a.length * 2);
console.log('per-site selector (B2):', show(buildB2([SITES24[0]]).hw), 'B\n');
const r = [
  ['B1  24p only          ', 87 + buildB1(SITES24).size()],
  ['B1  24p + 48p         ', 87 + buildB1(SITES24.concat(SITES48)).size()],
  ['B2  24p only (6 sites)', 87 + buildB2(SITES24).size()],
  ['B2  24p + 48p (10)    ', 87 + buildB2(SITES24.concat(SITES48)).size()],
  ['A   24p compact (6)   ', 243],
  ['A   24p + 48p         ', 368],
];
for (const [n, v] of r) console.log(n, String(v).padStart(4), '/ 288 ', v <= 288 ? 'FITS' : 'OVERFLOW');
