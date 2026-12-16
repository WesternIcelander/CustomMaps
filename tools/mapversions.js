// Usage: node mapversions.js <CustomLevels dir>
// Summarises Info.dat versions, beatmap file versions, characteristics and environments.
const fs = require('fs'), path = require('path');
const root = process.argv[2];
const strip = s => s.replace(/^\uFEFF/, '');
const ver = j => j.version || j._version || '?';
const byInfo = {}, byMap = {}, chars = {}, envs = {}, examples = {};
let bad = 0;
for (const d of fs.readdirSync(root)) {
  const dir = path.join(root, d);
  const infoName = fs.existsSync(path.join(dir, 'Info.dat')) ? 'Info.dat' : (fs.existsSync(path.join(dir, 'info.dat')) ? 'info.dat' : null);
  if (!infoName) { bad++; continue; }
  let info;
  try { info = JSON.parse(strip(fs.readFileSync(path.join(dir, infoName), 'utf8'))); } catch { bad++; continue; }
  const iv = ver(info);
  byInfo[iv] = (byInfo[iv] || 0) + 1;
  const diffs = [];
  if (info._difficultyBeatmapSets) for (const s of info._difficultyBeatmapSets) for (const b of s._difficultyBeatmaps) diffs.push([s._beatmapCharacteristicName, b._beatmapFilename]);
  if (info.difficultyBeatmaps) for (const b of info.difficultyBeatmaps) diffs.push([b.characteristic, b.beatmapDataFilename]);
  const env = info._environmentName || (info.environmentNames || [])[0] || '?';
  envs[env] = (envs[env] || 0) + 1;
  const mapVers = new Set();
  for (const [c, f] of diffs) {
    chars[c] = (chars[c] || 0) + 1;
    try {
      const txt = strip(fs.readFileSync(path.join(dir, f), 'utf8'));
      const m = txt.slice(0, 400).match(/"_?version"\s*:\s*"([^"]+)"/);
      mapVers.add(m ? m[1] : 'none');
    } catch { mapVers.add('missing'); }
  }
  for (const v of mapVers) {
    const key = `info ${iv} / map ${v}`;
    byMap[key] = (byMap[key] || 0) + 1;
    (examples[key] = examples[key] || []).length < 3 && examples[key].push(d);
  }
  for (const [c] of diffs) if (/90|360/.test(c)) ((examples['char ' + c] = examples['char ' + c] || []).length < 3) && examples['char ' + c].push(d);
}
const sorted = o => Object.entries(o).sort((a, b) => b[1] - a[1]);
console.log('unreadable/no Info.dat:', bad);
console.log('Info.dat versions:', sorted(byInfo));
console.log('Info/map version combos:'); for (const [k, n] of sorted(byMap)) console.log(`  ${n}\t${k}\te.g. ${examples[k].join(' | ')}`);
console.log('characteristics:', sorted(chars));
console.log('environments:', sorted(envs).slice(0, 40));
for (const k of Object.keys(examples).filter(k => k.startsWith('char '))) console.log(k, examples[k]);
