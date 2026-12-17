const U = require('./unityfs'); const fs = require('fs');
function get(key, dir, pre, name) {
  const f = fs.readdirSync(dir).find(x => x.startsWith(pre) && fs.statSync(dir + x).size > 0);
  const bu = U.readBundle(dir + f); const res = {}; for (const x of bu.files) res[x.path] = x.data;
  for (const x of bu.files) { if (/\.res/.test(x.path)) continue; const s = U.readSerialized(x.data, key);
    for (const o of s.objects) if (o.classID === 28) { const v = U.readObject(o, s.le).value; if (v.m_Name !== name) continue; const sd = v.m_StreamData; return sd && sd.size ? res[sd.path.split('/').pop()].slice(Number(sd.offset), Number(sd.offset) + sd.size) : v['image data']; } }
}
const pc = get('pc', 'D:/Software/SteamLibrary/steamapps/common/Beat Saber/Beat Saber_Data/StreamingAssets/aa/StandaloneWindows64/', 'timbalandenvironment_scenes_all_', 'TimbalandLogo');
const ps = get('ps4', 'D:/Siggi/Desktop/Projects/BeatSaberMods/PS4/GameDump/CUSA12878-patch0/Media/StreamingAssets/aa/PS4/', 'timbalandenvironment_scenes_all_d4d55', 'TimbalandLogo');
const W = 512, H = 64, bpp = 4;
// locate PC pixels in PS4 data: for some pixels, find index
const px = (x, y) => pc.readUInt32LE((y * W + x) * bpp);
const ps32 = []; for (let i = 0; i < 131072; i += 4) ps32.push(ps.readUInt32LE(i));
function morton(x, y) { let m = 0; for (let i = 0; i < 3; i++) { m |= ((x >> i) & 1) << (2 * i); m |= ((y >> i) & 1) << (2 * i + 1); } return m; }
let ok = 0, tot = 0;
const tilesX = W / 8;
for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) { const t = (y >> 3) * tilesX + (x >> 3); const idx = t * 64 + morton(x & 7, y & 7); tot++; if (ps32[idx] === px(x, y)) ok++; }
console.log('8x8 morton, row-major tiles:', ok, '/', tot);
// distinct-value check
const uniq = new Set(); for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) uniq.add(px(x, y)); console.log('distinct colors', uniq.size);
// first row of pc pixels: where are they in ps4?
const pos = []; for (let x = 0; x < 16; x++) { const v = px(x + 200, 30); pos.push(ps32.indexOf(v)); } console.log(pos.join(' '));
