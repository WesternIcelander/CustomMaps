// For one PC environment: deserialize every object, check PPtrs into shared CABs exist on PS4, list scripts.
const U = require('./unityfs'); const fs = require('fs');
const PC = 'D:/Software/SteamLibrary/steamapps/common/Beat Saber/Beat Saber_Data/StreamingAssets/aa/StandaloneWindows64/';
const PS = 'D:/Siggi/Desktop/Projects/BeatSaberMods/PS4/GameDump/CUSA12878-patch0/Media/StreamingAssets/aa/PS4/';
const ps = JSON.parse(fs.readFileSync('ps4idx.json')), pc = JSON.parse(fs.readFileSync('pcidx.json'));
const cache = {};
function file(dir, idx, cab, key) {
  const k = dir + cab; if (cache[k]) return cache[k];
  const b = idx.cabs[cab]; if (!b) return null;
  const bu = U.readBundle(dir + b); for (const x of bu.files) if (!/\.res/.test(x.path)) cache[dir + x.path] = U.readSerialized(x.data, key);
  return cache[k];
}
const env = process.argv[2];
const own = Object.keys(pc.bundles).filter(b => b.replace(/_(assets|scenes)_all_.*/, '') === env + 'environment');
const ownFiles = own.flatMap(b => pc.bundles[b].files.filter(f => !/\.res/.test(f.path)).map(f => f.path));
const missingRefs = {}, scripts = {}; let bad = 0, total = 0, refsOut = 0;
const scriptName = {};
function pptrs(v, out) { if (v && typeof v === 'object') { if ('m_FileID' in v && 'm_PathID' in v) { out.push(v); return; } for (const x of Object.values(v)) pptrs(x, out); } }
for (const cab of ownFiles) {
  const s = file(PC, pc, cab, 'pc');
  for (const o of s.objects) {
    total++; let val;
    try { const r = U.readObject(o, s.le); val = r.value; if (r.consumed !== r.size) { bad++; } } catch (e) { bad++; continue; }
    const ps_ = []; pptrs(val, ps_);
    for (const p of ps_) {
      if (p.m_FileID === 0 || p.m_PathID === 0n) continue;
      const ext = s.externals[p.m_FileID - 1].path.replace(/^archive:\/[^/]+\//, '');
      if (ownFiles.includes(ext) || ext.startsWith('Library/')) continue;
      refsOut++;
      const tf = file(PS, ps, ext, 'ps4');
      const ok = tf && tf.objects.some(x => x.pathID === p.m_PathID);
      if (!ok) { const src = file(PC, pc, ext, 'pc'); const so = src && src.objects.find(x => x.pathID === p.m_PathID);
        let nm = so ? so.classID : '?'; try { if (so) nm += ' ' + (U.readObject(so, src.le).value.m_Name || ''); } catch {}
        missingRefs[ext.slice(0, 14) + ' ' + p.m_PathID + ' ' + nm] = 1; }
    }
    if (o.classID === 115) scriptName[o.pathID] = `${val.m_AssemblyName}:${val.m_Namespace ? val.m_Namespace + '.' : ''}${val.m_ClassName}`;
    if (o.classID === 114) { const sp = val.m_Script; const key = (sp.m_FileID === 0 ? '' : s.externals[sp.m_FileID - 1].path.slice(-12) + ':') + sp.m_PathID; scripts[key] = (scripts[key] || 0) + 1; }
  }
}
console.log(env, 'objects', total, 'parse mismatches', bad, 'outgoing refs', refsOut, 'missing on PS4', Object.keys(missingRefs).length);
for (const k of Object.keys(missingRefs).slice(0, 30)) console.log('  missing', k);
const names = Object.entries(scripts).map(([k, n]) => [scriptName[k] || k, n]).sort();
fs.writeFileSync(env + '.scripts.json', JSON.stringify(names));
console.log('scripts', names.length);
