// Effective geometry of the shared ISP scalers, as the camera would see it.
//
// For each known movw site we decode what the installed image will actually put
// in the register: either a static immediate (the v2.1 behaviour that breaks
// issue #12) or the result of the QID-guarded hook that replaced it.
import { Thumb, Memory } from './thumb.mjs';

// stage -> { width, height } movw sites for the 5.9K (16:9 <=> scope) family
export const SITES_59K = [
  { name: 's3', w: 0x8656E0E4, h: 0x8656E0EA },
  { name: 's4', w: 0x866DF896, h: 0x866DF89C },
  { name: 'vcl', w: 0x877C1E9E, h: 0x877C1EA2 },
];

// 48p writes the full 4K frame height only
export const SITES_4K = [
  { name: 's3', h: 0x8656E026, stock: 2160, scope: 1600 },
  { name: 's4', h: 0x866DF866, stock: 2160, scope: 1600 },
  { name: 'sel', h: 0x86794EB4, stock: 2160, scope: 1600 },
  { name: 'vcl', h: 0x877C1820, stock: 1080, scope: 800 },
];

// Stock immediates for sites that a given profile does not patch at all.
export const STOCK_59K = { w: 5888, h: 3312 };

const phys = (a) => (a & 0x7FFFFFFF) >>> 0;

// A patched halfword pair that forms a 32-bit branch = a runtime hook site.
export function findHookSites(all16) {
  const byAddr = new Map(all16.map(([a, , p]) => [a >>> 0, p & 0xFFFF]));
  const sites = [];
  for (const [a, , p] of all16) {
    const hw1 = p & 0xFFFF, hw2 = byAddr.get((a + 2) >>> 0);
    if (hw2 === undefined) continue;
    const isBw = (hw1 & 0xF800) === 0xF000 &&
                 ((hw2 & 0xD000) === 0x9000 || (hw2 & 0xD000) === 0xB000);
    if (isBw) sites.push({ site: a >>> 0, phys: phys(a) });
  }
  return sites;
}

function isBw(mem, a) {
  const hw1 = mem.get16(a), hw2 = mem.get16(a + 2);
  return (hw1 & 0xF800) === 0xF000 && ((hw2 & 0xD000) === 0x9000 || (hw2 & 0xD000) === 0xB000);
}

function decodeMovw(mem, a) {
  const hw1 = mem.get16(a), hw2 = mem.get16(a + 2);
  const imm4 = hw1 & 0xF, i = (hw1 >> 10) & 1;
  const imm3 = (hw2 >> 12) & 7, rd = (hw2 >> 8) & 0xF, imm8 = hw2 & 0xFF;
  return { rd, imm: (imm4 << 12) | (i << 11) | (imm3 << 8) | imm8 };
}

export class GeometryModel {
  constructor({ all16, hooksBlob, copyDst, hooksOff }) {
    this.mem = new Memory();
    for (const [a, , p] of all16) this.mem.set16(a, p);
    for (let i = 0; i < hooksBlob.length; i += 2) {
      this.mem.set16(copyDst + hooksOff + i, hooksBlob[i] | (hooksBlob[i + 1] << 8));
    }
    this.hooks = new Set(findHookSites(all16).map(s => s.phys));
  }

  // What value does `siteAddr` load into its register while QID is active?
  effective(siteAddr, qid, fallback) {
    const a = phys(siteAddr);
    if (!isBw(this.mem, a)) {
      const hw1 = this.mem.get16(a);
      if (hw1 === 0 || hw1 === 0xFFFF) return fallback;   // address never patched
      return decodeMovw(this.mem, a).imm;
    }
    this.mem.set16(0x08CC553A, qid & 0xFFFF);
    this.mem.set16(0x08A9288C, 0);
    const t = new Thumb(this.mem);
    t.r[14] = (a + 4) >>> 0;
    t.run(a, (a + 4) >>> 0);
    const last = t.movw[t.movw.length - 1];
    if (!last) throw new Error('hook at 0x' + a.toString(16) + ' executed no movw');
    return last.imm;
  }

  snapshot(qid) {
    const out = { w59: [], h59: [], h4k: [] };
    for (const s of SITES_59K) {
      out.w59.push(this.effective(s.w, qid, STOCK_59K.w));
      out.h59.push(this.effective(s.h, qid, STOCK_59K.h));
    }
    for (const s of SITES_4K) out.h4k.push(this.effective(s.h, qid, s.stock));
    return out;
  }
}

// QIDs we assert on: the two scope QIDs plus stock/unknown ones.
export const QID_SWEEP = [0x9B, 0xF1, 0xED, 0xF3, 0xF4, 0x00, 0x7F, 0xFF];
