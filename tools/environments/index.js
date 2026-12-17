// Index CAB name -> bundle, plus per-file externals, for a folder of bundles.
const U = require('./unityfs'); const fs = require('fs'); const path = require('path');
const [dir, key, out] = process.argv.slice(2);
const idx = { cabs: {}, bundles: {} };
for (const f of fs.readdirSync(dir)) {
  const full = path.join(dir, f); if (!f.endsWith('.bundle') || fs.statSync(full).size === 0) continue;
  let bu; try { bu = U.readBundle(full); } catch (e) { console.error(f, e.message); continue; }
  const b = idx.bundles[f] = { engine: bu.engine, files: [] };
  for (const x of bu.files) {
    idx.cabs[x.path] = f; const e = { path: x.path, size: x.data.length };
    if (!/\.res[S]?$|\.resource$/.test(x.path)) {
      try { const s = U.readSerialized(x.data, key); e.externals = s.externals.map(z => z.path.replace(/^archive:\/[^/]+\//, ''));
        e.classes = {}; for (const o of s.objects) e.classes[o.classID] = (e.classes[o.classID] || 0) + 1; e.objects = s.objects.length; } catch (err) { e.err = err.message; }
    }
    b.files.push(e);
  }
}
fs.writeFileSync(out, JSON.stringify(idx));
console.log(Object.keys(idx.bundles).length, 'bundles,', Object.keys(idx.cabs).length, 'files');
