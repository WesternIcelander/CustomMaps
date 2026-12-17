const fs = require('fs');
const ps = JSON.parse(fs.readFileSync('ps4idx.json')), pc = JSON.parse(fs.readFileSync('pcidx.json'));
const missing = ['coldplay', 'grid', 'halloween2026', 'hiphopmixtape2', 'prism', 'prodigy', 'rockmixtape2'];
const name = b => b.replace(/_(assets|scenes)_all_.*/, '');
// all PC env bundles, transitively
for (const m of missing) {
  const own = Object.keys(pc.bundles).filter(b => name(b) === m + 'environment');
  const ownCabs = new Set(own.flatMap(b => pc.bundles[b].files.map(f => f.path)));
  const ext = new Set();
  for (const b of own) for (const f of pc.bundles[b].files) for (const e of f.externals || []) if (!ownCabs.has(e)) ext.add(e);
  const res = [...ext].map(e => { const onPs4 = ps.cabs[e]; return `${e.slice(0, 16)} pc:${name(pc.cabs[e] || '?')} ps4:${onPs4 ? name(onPs4) : 'MISSING'}`; });
  const classes = {}; for (const b of own) for (const f of pc.bundles[b].files) for (const [k, v] of Object.entries(f.classes || {})) classes[k] = (classes[k] || 0) + v;
  const size = own.reduce((s, b) => s + fs.statSync('D:/Software/SteamLibrary/steamapps/common/Beat Saber/Beat Saber_Data/StreamingAssets/aa/StandaloneWindows64/' + b).size, 0);
  console.log(`\n${m}: ${own.length} bundles, ${(size / 1e6).toFixed(1)} MB; CAB on PS4 already: ${[...ownCabs].some(c => ps.cabs[c])}`);
  console.log('  externals:', res.join('\n             '));
  console.log('  classes:', Object.entries(classes).map(([k, v]) => k + ':' + v).join(' '));
}
