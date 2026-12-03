// The profile space the installer can actually produce.
//
// Mirrors selectedProfile() in docs/index.html: PAL forces scope24/scope48 off,
// fhd120 off and open_gate_true24 off. Those constraints are re-applied here so
// the sweep never asks for a combination the UI cannot generate.
export const REGIONS = ['ntsc', 'pal'];
export const OG_RES = ['6k', '46k', '42k', '384k', '288k'];
export const OG_FPS = ['23.98p', '24.00p'];
export const BITRATES = ['200m', '150m', '100m', '72m'];
export const SC24_RES = ['6k_scope', '4k_scope', 'uhd_scope', '288k_scope'];
export const SC24_FPS = ['23.98p', '24.00p'];
export const SC48_FPS = ['47.95p', '48.00p'];

export function toOptions(p) {
  const pal = p.region === 'pal';
  const scope24 = !pal && p.scope24;
  const scope48 = !pal && p.scope48;
  return {
    mode: pal ? 'pal_standard' : 'standard',
    res_key: p.resKey,
    bitrate: p.bitrate,
    cinema: p.cinema,
    open_gate_true24: !pal && p.ogFps === '24.00p',
    hdmi1080: p.hdmi1080,
    fhd120: !pal,
    scope24,
    ...(scope24 && {
      scope24_mode: p.sc24Fps === '24.00p' ? 'scope_2400' : 'scope_2398',
      scope24_res: p.sc24Res,
      scope24_bitrate: p.bitrate,
    }),
    scope48,
    ...(scope48 && {
      scope48_exact: p.sc48Fps === '48.00p',
      scope48_bitrate: p.bitrate,
    }),
    lv_letterbox: true,
    t4_labels: true,
  };
}

export function key(p) {
  return [
    p.region, p.resKey, p.ogFps, p.cinema ? 'nr0' : 'std',
    p.scope24 ? 'sc24:' + p.sc24Res + '/' + p.sc24Fps : 'sc24:off',
    p.scope48 ? 'sc48:' + p.sc48Fps : 'sc48:off',
    p.hdmi1080 ? 'hdmi1080' : 'hdmi4k',
    p.bitrate,
  ].join('|');
}

// Full cross product. 7,680 profiles; PAL rows collapse the scope axes, so the
// distinct-option count is lower than the loop count.
export function* all({ quick = false } = {}) {
  const res = quick ? ['6k', '42k'] : OG_RES;
  const sc24 = quick ? ['6k_scope', '288k_scope'] : SC24_RES;
  const brs = quick ? ['200m'] : BITRATES;
  for (const region of REGIONS)
    for (const resKey of res)
      for (const ogFps of (region === 'pal' ? ['23.98p'] : OG_FPS))
        for (const cinema of [false, true])
          for (const scope24 of [false, true])
            for (const sc24Res of (scope24 ? sc24 : ['6k_scope']))
              for (const sc24Fps of (scope24 ? SC24_FPS : ['23.98p']))
                for (const scope48 of [false, true])
                  for (const sc48Fps of (scope48 ? SC48_FPS : ['47.95p']))
                    for (const hdmi1080 of [false, true])
                      for (const bitrate of brs)
                        yield { region, resKey, ogFps, cinema, scope24, sc24Res, sc24Fps, scope48, sc48Fps, hdmi1080, bitrate };
}
