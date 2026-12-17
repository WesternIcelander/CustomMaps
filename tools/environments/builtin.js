const U = require('./unityfs'); const fs = require('fs');
const PC = 'D:/Software/SteamLibrary/steamapps/common/Beat Saber/Beat Saber_Data/StreamingAssets/aa/StandaloneWindows64/';
const PS = 'D:/Siggi/Desktop/Projects/BeatSaberMods/PS4/GameDump/CUSA12878-patch0/Media/StreamingAssets/aa/PS4/';
const ps = JSON.parse(fs.readFileSync('ps4idx.json')), pc = JSON.parse(fs.readFileSync('pcidx.json'));
function trees(dir, idx, key, filter) { const t = {}; for (const b of Object.keys(idx.bundles).filter(filter)) { const bu = U.readBundle(dir + b); for (const x of bu.files) if (!/\.res/.test(x.path)) { const s = U.readSerialized(x.data, key); for (const ty of s.types) if (ty.classID !== 114 && ty.tree) t[ty.classID] ||= ty.tree; } } return t; }
const a = trees(PC, pc, 'pc', b => /^(coldplay|grid|halloween2026|hiphopmixtape2|prism|prodigy|rockmixtape2)environment_/.test(b));
const b = trees(PS, ps, 'ps4', b => /environment_/.test(b));
const sig = t => t.map(n => '  '.repeat(n.level) + n.type + ' ' + n.name);
for (const id of Object.keys(a).sort((x, y) => x - y)) {
  if (!b[id]) { console.log(id, a[id][0].type, ': NO PS4 TREE in env bundles'); continue; }
  const A = sig(a[id]), B = sig(b[id]); const sa = new Set(A), sb = new Set(B);
  const add = A.filter(x => !sb.has(x)), rem = B.filter(x => !sa.has(x));
  console.log(id, a[id][0].type, add.length || rem.length ? `: PC-only ${add.length} [${add.slice(0, 6).map(s => s.trim()).join(', ')}] PS4-only ${rem.length} [${rem.slice(0, 6).map(s => s.trim()).join(', ')}]` : ': same');
}
