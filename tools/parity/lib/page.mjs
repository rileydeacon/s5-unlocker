// Loads the installer's pure builder code out of docs/index.html.
//
// The page is one big IIFE. Everything we need for static analysis is defined in
// the first part of it (constants, Thumb encoders, hook/copy/command builders,
// collectV21Patches, buildPostboot2V21Image, sha256Hex) and is free of DOM access. We slice
// exactly that region and evaluate it with a small `return` epilogue, so the
// analysis never touches `document`, `navigator` or USB.
import fs from 'fs';
import path from 'path';

const SLICE_END = 'function sha256Hex';

function endOfFunction(src, start) {
  let i = start, depth = 0;
  for (; i < src.length; i++) {
    const c = src[i];
    if (c === '{') depth++;
    else if (c === '}') {
      depth--;
      if (depth === 0) return i + 1;
    }
  }
  throw new Error('unbalanced braces');
}

export function loadInstaller(htmlPath) {
  const src = fs.readFileSync(htmlPath, 'utf8');

  const open = src.indexOf('(() => {');
  if (open < 0) throw new Error('installer IIFE not found');
  const from = open + '(() => {'.length;

  const fStart = src.indexOf(SLICE_END, from);
  if (fStart < 0) throw new Error(SLICE_END + ' not found');
  const to = endOfFunction(src, src.indexOf('{', fStart));

  const body = src.slice(from, to) + `
    return {
      collectV21Patches, buildRuntimeHooks, buildCopyBlob, buildRamCommandBuffer,
      buildPostboot2V21Image, computeV21Digest, sha256Hex,
      HOOKS_MAX_LEN, HOOKS_OFF_IN_BLOB, HOOKS_CACHED_BASE, COPY_BLOB_LEN,
      COPY_DST_UNCACHED, V21_IMG_SIZE, V21_OFF_U16, V21_OFF_U32,
      SIG_CHECKS, MAX_U32_ENTRIES, MAX_U16_ENTRIES,
      DESC24_BASE, DESC2398_BASE, DESC59K_2398_BASE, DESC59K_2400_BASE,
      TILE59K_2398_BASE, TILE59K_2400_BASE, TILE1_BASE, TILE2_BASE,
      T4_STR_59K_ADDR, T4_STR_59K_STOCK,
      OG_RES, SCOPE24_RES,
    };`;

  // eslint-disable-next-line no-new-func
  return new Function(body)();
}

// Every profile name we analyse: <file>@<rev> is only used in reports.
export const defaultPage = path.resolve(
  path.dirname(new URL(import.meta.url).pathname),
  '../../docs/index.html'
);
