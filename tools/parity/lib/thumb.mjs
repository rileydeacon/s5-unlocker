// Minimal Thumb-2 interpreter for the installer's runtime hooks.
//
// It executes the *installed output* (the patched halfwords in `all16` plus the
// hook blob at HOOKS_CACHED_BASE) rather than the generator source, so it checks
// the same bytes the camera executes. Only the instruction subset the hooks use
// is implemented; anything else throws with the offending address.
//
// Address aliasing: the installer patches the 0x86xxxxxx alias of code while the
// CPU executes 0x06xxxxxx, and it installs the hook blob at 0x070DD510 while the
// copy destination is 0x870DD200. Both pairs are the same memory, so every access
// is normalised by masking bit 31.

const MASK = 0x7FFFFFFF;

export class Memory {
  constructor() { this.w = new Map(); }
  static phys(a) { return a & MASK; }
  set16(a, v) { this.w.set(Memory.phys(a) & ~1, v & 0xFFFF); }
  get16(a) {
    const p = Memory.phys(a) & ~1;
    return this.w.has(p) ? this.w.get(p) : 0;
  }
  set32(a, v) {
    this.set16(a, v & 0xFFFF);
    this.set16(a + 2, (v >>> 16) & 0xFFFF);
  }
  get32(a) { return (this.get16(a) | (this.get16(a + 2) << 16)) >>> 0; }
}

export class Thumb {
  constructor(mem) {
    this.mem = mem;
    this.r = new Uint32Array(16);
    this.z = false; this.n = false; this.c = false; this.v = false;
    this.writes = [];
    this.movw = [];
    this.steps = 0;
    this.trace = false;
    this.log = [];
  }

  readReg(i) { return this.r[i] >>> 0; }
  setReg(i, v) { if (i < 15) this.r[i] = v >>> 0; }
  setNZ(v, bits) {
    if (bits === 32) { this.n = (v & 0x80000000) !== 0; this.z = (v >>> 0) === 0; }
    else { this.n = (v & 0x8000) !== 0; this.z = (v & 0xFFFF) === 0; }
  }

  step() {
    const pc = this.r[15] >>> 0;
    const hw1 = this.mem.get16(pc);
    const hw2 = this.mem.get16(pc + 2);
    const t = (s) => { if (this.trace) this.log.push('  ' + s); };

    // --- 32-bit prefixes ---------------------------------------------------
    const top = hw1 & 0xF800;
    if ((hw1 & 0xFE00) === 0xE800) {                  // 32-bit load/store multiple
      const rn = hw1 & 0xF, list = hw2;
      if ((hw1 & 0xFFF0) === 0xE920) {                // stmdb rn!, {...}  (push.w)
        let n = 0; for (let i = 0; i < 16; i++) if (list & (1 << i)) n++;
        let a = (this.r[rn] - n * 4) >>> 0;
        for (let i = 0; i < 16; i++) if (list & (1 << i)) {
          this.store32(a, i === 15 ? this.r[15] + 4 : this.r[i]); a += 4;
        }
        this.r[rn] = (this.r[rn] - n * 4) >>> 0;
        this.r[15] = pc + 4; return;
      }
      if ((hw1 & 0xFFF0) === 0xE8B0) {                // ldmia rn!, {...}  (pop.w)
        let a = this.r[rn];
        for (let i = 0; i < 16; i++) if (list & (1 << i)) {
          const v = this.mem.get32(a); a += 4;
          if (i === 15) { this.r[15] = v & ~1; return; }
          this.setReg(i, v);
        }
        this.r[rn] = a; this.r[15] = pc + 4; return;
      }
      throw new Error('unsupported 0xE8xx at 0x' + pc.toString(16));
    }
    // movw/movt vs B.W are ambiguous on hw1 alone; hw2 bit 15 is 0 only for movw/movt.
    if (((hw1 & 0xFBF0) === 0xF240 || (hw1 & 0xFBF0) === 0xF2C0) && (hw2 & 0x8000) === 0) { // movw / movt
      const imm4 = hw1 & 0xF, i = (hw1 >> 10) & 1;
      const imm3 = (hw2 >> 12) & 7, rd = (hw2 >> 8) & 0xF, imm8 = hw2 & 0xFF;
      const imm16 = (imm4 << 12) | (i << 11) | (imm3 << 8) | imm8;
      const isMovt = (hw1 & 0x0080) !== 0;
      if (isMovt) this.setReg(rd, (this.r[rd] & 0xFFFF) | (imm16 << 16));
      else { this.setReg(rd, imm16); this.movw.push({ rd, imm: imm16, pc }); }
      t('movw/movt r' + rd + ' = 0x' + imm16.toString(16));
      this.r[15] = pc + 4; return;
    }
    if ((hw1 & 0xFE00) === 0xF800) {                   // 32-bit load/store
      const op = (hw1 >> 4) & 0x1F, rn = hw1 & 0xF, rt = (hw2 >> 12) & 0xF;
      const imm12 = hw2 & 0xFFF;
      const regForm = (hw1 & 0x0080) === 0;            // ...0 0xxx = register offset
      const rm = hw2 & 0xF, imm2 = (hw2 >> 4) & 3;
      const off = regForm ? (this.r[rm] << imm2) : imm12;
      const addr = (this.r[rn] + off) >>> 0;
      const isLoad = (hw1 & 0x0010) !== 0;
      const size = (hw1 & 0x0060) === 0x00 ? 1 : (hw1 & 0x0060) === 0x40 ? 2 : 4;
      void op;
      if (size === 1) { if (isLoad) this.setReg(rt, this.load8(addr)); else this.store8(addr, this.r[rt]); }
      else if (size === 2) { if (isLoad) this.setReg(rt, this.mem.get16(addr)); else this.store16(addr, this.r[rt]); }
      else { if (isLoad) this.setReg(rt, this.mem.get32(addr)); else this.store32(addr, this.r[rt]); }
      t((isLoad ? 'ldr' : 'str') + size * 8 + ' r' + rt + ',[r' + rn + '+0x' + off.toString(16) + ']');
      this.r[15] = pc + 4; return;
    }
    if (hw1 === 0xF3EF) {                              // mrs
      this.setReg((hw2 >> 8) & 0xF, 0); this.r[15] = pc + 4; return;
    }
    if (hw1 === 0xF381) {                              // msr PRIMASK
      this.r[15] = pc + 4; return;
    }
    if (top === 0xF000 || top === 0xF400) {            // B.W / BL
      const s = (hw1 >> 10) & 1, imm10 = hw1 & 0x3FF;
      const j1 = (hw2 >> 13) & 1, j2 = (hw2 >> 11) & 1, imm11 = hw2 & 0x7FF;
      const i1 = 1 - (j1 ^ s), i2 = 1 - (j2 ^ s);
      let imm = (s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1);
      if (s) imm -= 0x2000000;
      const target = (pc + 4 + imm) >>> 0;
      t('b.w 0x' + target.toString(16));
      this.r[15] = target; return;
    }
    if (hw1 === 0x4780) { this.r[15] = pc + 4; return; }         // blx r0 (leaf, not emulated)
    if (hw1 === 0x4770) { this.r[15] = this.r[14] & ~1; t('bx lr'); return; }

    // --- 16-bit ------------------------------------------------------------
    const hi = hw1 >> 12;
    switch (hi) {
      case 0x0: case 0x1: {                             // shifts / add-sub (reg)
        const op = (hw1 >> 11) & 3;
        const imm5 = (hw1 >> 6) & 0x1F, rm = (hw1 >> 3) & 7, rd = hw1 & 7;
        let v;
        if (op === 0) v = (this.r[rm] << imm5) >>> 0;                    // LSL #0 = no shift
        else if (op === 1) v = imm5 ? (this.r[rm] >>> imm5) : 0;         // LSR #32 when imm5=0
        else if (op === 2) v = (this.r[rm] | 0) >> (imm5 || 31);         // ASR, 32-bit

        else {                                          // add/sub reg (3-bit)
          const rn = (hw1 >> 3) & 7, rd2 = hw1 & 7, sub = (hw1 & 0x0200) !== 0;
          const x = this.r[rn], y = this.r[rm];
          this.setReg(rd2, sub ? (x - y) >>> 0 : (x + y) >>> 0);
          this.setNZ(this.r[rd2]); this.r[15] = pc + 2; return;
        }
        this.setReg(rd, v >>> 0); this.setNZ(v); this.r[15] = pc + 2; return;
      }
      case 0x2: {
        if ((hw1 & 0xF800) === 0x2000) {                // movs rd,#imm8
          const rd = (hw1 >> 8) & 7, v = hw1 & 0xFF;
          this.setReg(rd, v); this.setNZ(v); this.r[15] = pc + 2; return;
        }
        if ((hw1 & 0xF800) === 0x2800) {                // cmp rn,#imm8
          const rn = (hw1 >> 8) & 7, imm = hw1 & 0xFF;
          const res = ((this.r[rn] & 0xFFFF) - imm) >>> 0;
          this.setNZ(res, 16); t('cmp r' + rn + ',#' + imm + ' -> z=' + this.z);
          this.r[15] = pc + 2; return;
        }
        throw new Error('unsupported 0x2xxx at 0x' + pc.toString(16));
      }
      case 0x3: {
        const sub = (hw1 & 0x0800) !== 0, rn = (hw1 >> 8) & 7, imm = hw1 & 0xFF;
        const v = sub ? (this.r[rn] - imm) : (this.r[rn] + imm);
        this.setReg(rn, v >>> 0); this.setNZ(v); this.r[15] = pc + 2; return;
      }
      case 0x4: {
        if ((hw1 & 0xF800) === 0x4800) {                // ldr rt,[pc,#imm8*4]
          const rt = (hw1 >> 8) & 7, imm = (hw1 & 0xFF) * 4;
          const v = this.mem.get32(((pc + 4) & ~3) + imm);
          this.setReg(rt, v); t('ldr r' + rt + ',[pc] = 0x' + v.toString(16));
          this.r[15] = pc + 2; return;
        }
        if ((hw1 & 0xFF00) === 0x4200) {                // cmp (reg)
          const rm = (hw1 >> 3) & 7, rn = hw1 & 7;
          const res = ((this.r[rn] & 0xFFFF) - (this.r[rm] & 0xFFFF)) >>> 0;
          this.setNZ(res, 16); t('cmp r' + rn + ',r' + rm + ' -> z=' + this.z);
          this.r[15] = pc + 2; return;
        }
        if ((hw1 & 0xFF00) === 0x4600) {                // mov (hi regs)
          const rm = (hw1 >> 3) & 0xF, rd = (hw1 & 7) | ((hw1 >> 4) & 8);
          this.setReg(rd, this.r[rm]); this.r[15] = pc + 2; return;
        }
        if ((hw1 & 0xFF00) === 0x4400) {                // add (hi regs)
          const rm = (hw1 >> 3) & 0xF, rd = (hw1 & 7) | ((hw1 >> 4) & 8);
          this.setReg(rd, this.r[rd] + this.r[rm]); this.r[15] = pc + 2; return;
        }
        throw new Error('unsupported 0x4xxx at 0x' + pc.toString(16));
      }
      case 0x5: {
        const op = (hw1 >> 9) & 7, rm = (hw1 >> 6) & 7, rn = (hw1 >> 3) & 7, rd = hw1 & 7;
        const addr = (this.r[rn] + this.r[rm]) >>> 0;
        if (op === 0) { this.store16(addr, this.r[rd]); }
        else if (op === 3) { const v = this.mem.get16(addr); this.setReg(rd, v); }
        else if (op === 4) { this.store8(addr, this.r[rd]); }
        else if (op === 5) { this.setReg(rd, this.load8(addr)); }
        else if (op === 1) { this.store32(addr, this.r[rd]); }
        else if (op === 2) { this.setReg(rd, this.mem.get32(addr)); }
        else throw new Error('unsupported 0x5xxx at 0x' + pc.toString(16));
        this.r[15] = pc + 2; return;
      }
      case 0x6: case 0x7: case 0x8: case 0x9: {
        const load = (hw1 & 0x0800) !== 0, byte = (hw1 & 0x1000) !== 0;
        const imm5 = (hw1 >> 6) & 0x1F, rn = (hw1 >> 3) & 7, rt = hw1 & 7;
        const addr = (this.r[rn] + (byte ? imm5 : imm5 * 2)) >>> 0;
        if (byte) { if (load) this.setReg(rt, this.load8(addr)); else this.store8(addr, this.r[rt]); }
        else if (hw1 & 0x8000) { if (load) this.setReg(rt, this.mem.get16(addr)); else this.store16(addr, this.r[rt]); }
        else { if (load) this.setReg(rt, this.mem.get32(addr)); else this.store32(addr, this.r[rt]); }
        this.r[15] = pc + 2; return;
      }
      case 0xA: throw new Error('unsupported 0xAxxx at 0x' + pc.toString(16));
      case 0xB: {
        if ((hw1 & 0xFF00) === 0xB400) {                // push
          this.pushList(hw1 & 0xFF); this.r[15] = pc + 2; return;
        }
        if ((hw1 & 0xFF00) === 0xBC00) {                // pop
          this.popList(hw1 & 0xFF); this.r[15] = pc + 2; return;
        }
        if ((hw1 & 0xF000) === 0xB000) {                // add/sub sp
          const imm = (hw1 & 0x7F) * 4;
          this.r[13] = ((hw1 & 0x80) ? this.r[13] - imm : this.r[13] + imm) >>> 0;
          this.r[15] = pc + 2; return;
        }
        throw new Error('unsupported 0xBxxx at 0x' + pc.toString(16));
      }
      case 0xC: {
        const load = (hw1 & 0x0800) !== 0, rn = (hw1 >> 8) & 7, list = hw1 & 0xFF;
        let addr = this.r[rn];
        for (let i = 0; i < 8; i++) if (list & (1 << i)) {
          if (load) this.setReg(i, this.mem.get32(addr));
          else this.store32(addr, this.r[i]);
          addr += 4;
        }
        if (!load) this.setReg(rn, addr);
        this.r[15] = pc + 2; return;
      }
      case 0xD: {
        const cond = (hw1 >> 8) & 0xF;
        if (cond === 0xE || cond === 0xF) throw new Error('unsupported 0xDExx at 0x' + pc.toString(16));
        const imm = ((hw1 & 0xFF) << 24) >> 24;
        const take = this.testCond(cond);
        t('b' + cond.toString(16) + ' ' + (take ? 'taken' : 'not-taken'));
        this.r[15] = take ? (pc + 4 + imm * 2) >>> 0 : pc + 2; return;
      }
      case 0xE: {
        const imm = ((hw1 & 0x7FF) << 21) >> 20;
        this.r[15] = (pc + 4 + imm) >>> 0; return;
      }
      case 0xF: {
        if ((hw1 & 0xFF00) === 0xBF00) { this.r[15] = pc + 2; return; }  // nop/hints
        throw new Error('unsupported 0xFxxx at 0x' + pc.toString(16));
      }
      default: throw new Error('unsupported 0x' + hw1.toString(16) + ' at 0x' + pc.toString(16));
    }
  }

  testCond(cond) {
    switch (cond) {
      case 0: return this.z;
      case 1: return !this.z;
      case 2: return this.c;
      case 3: return !this.c;
      case 4: return this.n;
      case 5: return !this.n;
      case 8: return !this.z && this.n === this.v;
      case 9: return this.z || this.n !== this.v;
      case 10: return this.n === this.v;
      case 11: return this.n !== this.v;
      case 12: return !this.z && this.n === this.v;
      case 13: return this.z || this.n !== this.v;
      case 14: return true;
      default: throw new Error('cond ' + cond);
    }
  }

  pushList(list) {
    for (let i = 7; i >= 0; i--) if (list & (1 << i)) { this.r[13] -= 4; this.store32(this.r[13], this.r[i]); }
    if (list & 0x100) { this.r[13] -= 4; this.store32(this.r[13], this.r[14]); }
  }
  popList(list) {
    for (let i = 0; i < 8; i++) if (list & (1 << i)) { this.setReg(i, this.mem.get32(this.r[13])); this.r[13] += 4; }
    if (list & 0x100) { this.r[15] = this.mem.get32(this.r[13]) & ~1; this.r[13] += 4; }
    else this.r[15] = this.r[15];
  }

  store16(a, v) { this.mem.set16(a, v); this.writes.push({ a: Memory.phys(a) & ~1, v: v & 0xFFFF, size: 2 }); }
  store32(a, v) { this.store16(a, v & 0xFFFF); this.writes.push({ a: (Memory.phys(a) + 2) & ~1, v: (v >>> 16) & 0xFFFF, size: 2 }); }
  store8(a, v) { this.mem.set16(a & ~1, (this.mem.get16(a & ~1) & ~(0xFF << ((a & 1) * 8))) | ((v & 0xFF) << ((a & 1) * 8))); }
  load8(a) { return (this.mem.get16(a & ~1) >> ((a & 1) * 8)) & 0xFF; }

  run(startPc, stopPc, limit = 20000) {
    this.r[15] = startPc >>> 0;
    this.r[13] = 0x070DD000;
    this.r[14] = (stopPc >>> 0);
    const stop = (stopPc & MASK) >>> 0;
    for (let i = 0; i < limit; i++) {
      if (((this.r[15] & MASK) >>> 0) === stop) return this.writes;
      this.step();
      if (++this.steps > limit) throw new Error('step limit');
    }
    throw new Error('did not reach stop pc 0x' + stop.toString(16));
  }
}
