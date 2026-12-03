#!/usr/bin/env node
/*
 * Budget checker for the S5 Unlocker v2 patch image (issue #12 work).
 *
 *   node tools/parity/budget.mjs [profile]
 *
 * Extracts the real tables/functions from docs/index.html and prints the three
 * hard limits the installer has to respect:
 *   - u32 patch entries   <= MAX_U32_ENTRIES (113)
 *   - u16 patch entries   <= MAX_U16_ENTRIES (131)
 *   - runtime hook bytes  <= HOOKS_MAX_LEN   (0x120 = 288)
 *
 * No camera, no network. Pure static analysis.
 */
import fs from 'fs';
import path from 'path';
import { fileURLToPath } from 'url';

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, '../..', 'docs/index.html'), 'utf8');

// slice the IIFE up to the end of collectV21Patches
const open = html.indexOf('(() => {');
const m = /function collectV21Patches\([^)]*\)\s*\{/.exec(html);
let k = m.index + m[0].length - 1, depth = 0;
while (true) {
  if (html[k] === '{') depth++;
  else if (html[k] === '}') { depth--; if (depth === 0) break; }
  k++;
}
const body = html.slice(open + '(() => {'.length, k + 1) +
  '\nreturn { collectV21Patches, buildRuntimeHooks, HOOKS_MAX_LEN };\n';

const mod = new Function(body)();

const profiles = {
  'issue-12': {
    mode: 'true_cinema', res_key: '6k', bitrate: '200m', cinema: false, hdmi1080: false, fhd120: true,
    scope24: true, scope24_mode: 'scope_2400', scope24_res: '6k_scope', scope24_bitrate: '200m',
    scope48: false, scope48_exact: false, open_gate_true24: true, lv_letterbox: true, t4_labels: true,
  },
  'max-24p-48p': {
    mode: 'cinema', res_key: '6k', bitrate: '200m', cinema: true, hdmi1080: true, fhd120: true,
    scope24: true, scope24_mode: 'scope_2398', scope24_res: '6k_scope', scope24_bitrate: '200m',
    scope48: true, scope48_exact: true, open_gate_true24: false, lv_letterbox: true, t4_labels: true,
  },
  'pal-open-gate': {
    mode: 'pal_standard', res_key: '42k', bitrate: '100m', cinema: false, hdmi1080: false, fhd120: false,
    scope24: false, scope48: false, lv_letterbox: true, t4_labels: true,
  },
  'og-42k + scope24': {
    mode: 'standard', res_key: '42k', bitrate: '100m', cinema: false, hdmi1080: false, fhd120: true,
    scope24: true, scope24_mode: 'scope_2398', scope24_res: '4k_scope', scope24_bitrate: '150m',
    scope48: false, scope48_exact: false, lv_letterbox: true, t4_labels: true,
  },
};

const pad = (s, n) => String(s).padStart(n);
console.log('profile                  u32/113  u16/131  hooks/288');
for (const [name, opts] of Object.entries(profiles)) {
  if (process.argv[2] && process.argv[2] !== name) continue;
  try {
    const r = mod.collectV21Patches(opts);
    const used = r.hooksBlob.filter(v => v !== 0xFF).length;
    console.log(name.padEnd(22), pad(r.all32.length, 4), '   ', pad(r.all16.length, 4), '   ', pad(used, 4));
  } catch (e) {
    console.log(name.padEnd(22), 'ERROR:', e.message);
  }
}
