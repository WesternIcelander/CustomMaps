// Script classes used by MonoBehaviours: PS4 vs PC (field layout from type trees).
const U = require('./unityfs'); const fs = require('fs');
const PC = 'D:/Software/SteamLibrary/steamapps/common/Beat Saber/Beat Saber_Data/StreamingAssets/aa/StandaloneWindows64/';
const PS = 'D:/Siggi/Desktop/Projects/BeatSaberMods/PS4/GameDump/CUSA12878-patch0/Media/StreamingAssets/aa/PS4/';
const ps = JSON.parse(fs.readFileSync('ps4idx.json')), pc = JSON.parse(fs.readFileSync('pcidx.json'));
const files = {};
function load(dir, idx, key) { const out = {}; for (const b of Object.keys(idx.bundles)) { const bu = U.readBundle(dir + b); for (const x of bu.files) if (!/\.res/.test(x.path)) out[x.path] = U.readSerialized(x.data, key); } return out; }
function scriptClasses(all) {
  // MonoScript pathID per CAB -> name; then per serialized type with scriptIndex -> tree signature
  const ms = {};
  for (const [cab, s] of Object.entries(all)) for (const o of s.objects) if (o.classID === 115) { try { const v = U.readObject(o, s.le).value; ms[cab + ':' + o.pathID] = (v.m_Namespace ? v.m_Namespace + '.' : '') + v.m_ClassName; } catch {} }
  const trees = {};
  for (const [cab, s] of Object.entries(all)) for (const o of s.objects) if (o.classID === 114 && o.type.tree) {
    // m_Script pptr is at fixed position after m_GameObject(12) m_Enabled(1+3 align)
    const r = new U.R(o.data, s.le); r.p = 12 + 4; const fid = r.i32(); const pid = r.i64();
    const ext = fid === 0 ? cab : s.externals[fid - 1].path.replace(/^archive:\/[^/]+\//, '');
    const name = ms[ext + ':' + pid]; if (!name) continue;
    const sig = o.type.tree.map(n => ' '.repeat(n.level) + n.type + ' ' + n.name).join('\n');
    (trees[name] ||= new Set()).add(sig);
  }
  return trees;
}
const psAll = load(PS, ps, 'ps4');
const pcEnv = {}; for (const b of Object.keys(pc.bundles).filter(b => /^(coldplay|grid|halloween2026|hiphopmixtape2|prism|prodigy|rockmixtape2)environment_/.test(b))) { const bu = U.readBundle(PC + b); for (const x of bu.files) if (!/\.res/.test(x.path)) pcEnv[x.path] = U.readSerialized(x.data, 'pc'); }
const pcShared = {}; for (const b of Object.keys(pc.bundles).filter(b => /^(maincore|sharedassets|coretrackdefinitions|textmeshprofonts|theweekndenvironment)_/.test(b))) { const bu = U.readBundle(PC + b); for (const x of bu.files) if (!/\.res/.test(x.path)) pcShared[x.path] = U.readSerialized(x.data, 'pc'); }
const psT = scriptClasses(psAll), pcT = scriptClasses({ ...pcShared, ...pcEnv });
const dump = fs.readFileSync('D:/Siggi/Desktop/Projects/BeatSaberMods/PS4/Analysis/CUSA12878-2.04/il2cpp/redux/cs/il2cpp.cs', 'utf8');
// classes used by the env files only
const used = new Set(); const pcEnvOnly = scriptClasses(pcEnv); for (const k of Object.keys(pcEnvOnly)) used.add(k);
const rows = [];
for (const c of [...used].sort()) {
  const simple = c.split('.').pop();
  const inDump = new RegExp('(class|struct) ' + simple.replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + '\\b').test(dump);
  const a = pcEnvOnly[c], b = psT[c];
  let state;
  if (!b) state = inDump ? 'class on PS4, no PS4 bundle uses it' : 'NOT ON PS4';
  else state = [...a].every(x => b.has(x)) ? 'same fields' : 'FIELDS DIFFER';
  rows.push([state, c]);
}
rows.sort(); for (const r of rows) console.log(r[0].padEnd(40), r[1]);
fs.writeFileSync('trees.json', JSON.stringify({ ps: Object.fromEntries(Object.entries(psT).map(([k, v]) => [k, [...v]])), pc: Object.fromEntries(Object.entries(pcT).map(([k, v]) => [k, [...v]])) }));
