// Find texture pairs (same CAB + pathID) in PC and PS4, check the tiling hypothesis per format and mip.
const U = require('./unityfs'); const fs = require('fs');
const PC = 'D:/Software/SteamLibrary/steamapps/common/Beat Saber/Beat Saber_Data/StreamingAssets/aa/StandaloneWindows64/';
const PS = 'D:/Siggi/Desktop/Projects/BeatSaberMods/PS4/GameDump/CUSA12878-patch0/Media/StreamingAssets/aa/PS4/';
const ps = JSON.parse(fs.readFileSync('ps4idx.json')), pc = JSON.parse(fs.readFileSync('pcidx.json'));
function texs(dir, bundle, key) { const bu = U.readBundle(dir + bundle); const res = {}; for (const x of bu.files) res[x.path] = x.data; const out = {};
  for (const x of bu.files) { if (/\.res/.test(x.path)) continue; const s = U.readSerialized(x.data, key);
    for (const o of s.objects) if (o.classID === 28) { const v = U.readObject(o, s.le).value; const sd = v.m_StreamData; const data = sd && sd.size ? res[sd.path.split('/').pop()].slice(Number(sd.offset), Number(sd.offset) + sd.size) : v['image data']; out[v.m_Name + ' ' + v.m_Width + 'x' + v.m_Height] = { v, data }; } }
  return out; }
const blockInfo = { 4: [1, 4], 5: [1, 4], 3: [1, 3], 1: [1, 1], 63: [1, 1], 10: [4, 8], 12: [4, 16], 25: [4, 16], 24: [4, 16], 26: [4, 8], 27: [4, 16], 17: [1, 8], 20: [1, 16], 15: [1, 2], 16: [1, 2], 9: [1, 2] };
function morton(x, y, bits) { let m = 0; for (let i = 0; i < bits; i++) { m |= ((x >> i) & 1) << (2 * i); m |= ((y >> i) & 1) << (2 * i + 1); } return m; }
function tileMip(src, W, H, bs, bpb) { // W,H in pixels -> blocks; returns tiled buffer with padding to 8 blocks
  const bw = Math.max(1, Math.ceil(W / bs)), bh = Math.max(1, Math.ceil(H / bs)); const pw = Math.ceil(bw / 8) * 8, ph = Math.ceil(bh / 8) * 8;
  const out = Buffer.alloc(pw * ph * bpb);
  for (let y = 0; y < bh; y++) for (let x = 0; x < bw; x++) { const t = (y >> 3) * (pw / 8) + (x >> 3); src.copy(out, (t * 64 + morton(x & 7, y & 7, 3)) * bpb, (y * bw + x) * bpb, (y * bw + x + 1) * bpb); }
  return { out, linear: bw * bh * bpb };
}
const results = {};
const pairs = Object.keys(pc.bundles).filter(b => /_(assets|scenes)_all_/.test(b)).filter(b => { const n = b.replace(/_(assets|scenes)_all_.*/, '') + b.match(/_(assets|scenes)_/)[0]; return Object.keys(ps.bundles).some(p => p.startsWith(n)); }).slice(0, 60);
for (const b of pairs) {
  const n = b.replace(/_all_.*/, ''); const pb = Object.keys(ps.bundles).find(p => p.startsWith(n + '_all_'));
  let A, B; try { A = texs(PC, b, 'pc'); B = texs(PS, pb, 'ps4'); } catch (e) { continue; }
  for (const k of Object.keys(A)) { if (!B[k]) continue; const a = A[k], z = B[k]; const f = a.v.m_TextureFormat; if (f !== z.v.m_TextureFormat) { (results['fmt change ' + f + '->' + z.v.m_TextureFormat] ||= []).push(k); continue; }
    const bi = blockInfo[f]; if (!bi) { (results['unknown fmt ' + f] ||= []).push(k); continue; }
    // walk mips
    let pa = 0, pz = 0, W = a.v.m_Width, H = a.v.m_Height, good = 0;
    for (let m = 0; m < a.v.m_MipCount; m++) { const { out, linear } = tileMip(a.data.slice(pa), W, H, bi[0], bi[1]);
      if (z.data.slice(pz, pz + linear).equals(out.slice(0, linear)) ) good++; else { const t = z.data.indexOf(out.slice(0, Math.min(64, linear)), pz); if (m < 3) (results['mip mismatch fmt ' + f] ||= []).push(`${k} mip${m} ${W}x${H} found-at ${t - pz}`); break; }
      pa += linear; pz += out.length; W = Math.max(1, W >> 1); H = Math.max(1, H >> 1); }
    (results[`fmt ${f}: mips matched`] ||= []).push(`${k} ${good}/${a.v.m_MipCount} psSize ${z.data.length} pcSize ${a.data.length} usedPs ${pz}`);
  }
}
for (const [k, v] of Object.entries(results)) { console.log(k, v.length); for (const s of v.slice(0, 5)) console.log('   ', s); }
