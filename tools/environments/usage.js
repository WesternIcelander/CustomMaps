// Per env: which NOT-ON-PS4 / class-without-bundle scripts it uses, with counts.
const U = require('./unityfs'); const fs = require('fs');
const PC = 'D:/Software/SteamLibrary/steamapps/common/Beat Saber/Beat Saber_Data/StreamingAssets/aa/StandaloneWindows64/';
const pc = JSON.parse(fs.readFileSync('pcidx.json'));
const bad = new Set(process.argv.slice(2));
const shared = {}; for (const b of Object.keys(pc.bundles).filter(b => /^(maincore|sharedassets|coretrackdefinitions|textmeshprofonts|theweekndenvironment)_/.test(b))) { const bu = U.readBundle(PC + b); for (const x of bu.files) if (!/\.res/.test(x.path)) shared[x.path] = U.readSerialized(x.data, 'pc'); }
for (const env of ['coldplay', 'grid', 'halloween2026', 'hiphopmixtape2', 'prism', 'prodigy', 'rockmixtape2']) {
  const all = { ...shared }; const own = [];
  for (const b of Object.keys(pc.bundles).filter(b => b.startsWith(env + 'environment_'))) { const bu = U.readBundle(PC + b); for (const x of bu.files) if (!/\.res/.test(x.path)) { all[x.path] = U.readSerialized(x.data, 'pc'); own.push(x.path); } }
  const ms = {}; for (const [cab, s] of Object.entries(all)) for (const o of s.objects) if (o.classID === 115) { const v = U.readObject(o, s.le).value; ms[cab + ':' + o.pathID] = (v.m_Namespace ? v.m_Namespace + '.' : '') + v.m_ClassName; }
  const cnt = {};
  for (const cab of own) { const s = all[cab]; for (const o of s.objects) if (o.classID === 114) { const r = new U.R(o.data, s.le); r.p = 16; const fid = r.i32(); const pid = r.i64(); const ext = fid === 0 ? cab : s.externals[fid - 1].path.replace(/^archive:\/[^/]+\//, ''); const n = ms[ext + ':' + pid]; if (bad.has(n)) cnt[n] = (cnt[n] || 0) + 1; } }
  console.log(env.padEnd(15), Object.entries(cnt).map(([k, v]) => k + ' ' + v).join(', ') || '-');
}
