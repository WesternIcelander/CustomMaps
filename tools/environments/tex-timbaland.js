const U = require('./unityfs'); const fs = require('fs'); const crypto = require('crypto');
const files = [['pc', 'D:/Software/SteamLibrary/steamapps/common/Beat Saber/Beat Saber_Data/StreamingAssets/aa/StandaloneWindows64/', 'timbalandenvironment_scenes_all_'], ['ps4', 'D:/Siggi/Desktop/Projects/BeatSaberMods/PS4/GameDump/CUSA12878-patch0/Media/StreamingAssets/aa/PS4/', 'timbalandenvironment_scenes_all_d4d55']];
const out = {};
for (const [key, dir, pre] of files) {
  const f = fs.readdirSync(dir).find(x => x.startsWith(pre) && fs.statSync(dir + x).size > 0);
  const bu = U.readBundle(dir + f); const res = {}; for (const x of bu.files) res[x.path] = x.data;
  for (const x of bu.files) { if (/\.res/.test(x.path)) continue; const s = U.readSerialized(x.data, key);
    for (const o of s.objects) if (o.classID === 28) { const v = U.readObject(o, s.le).value; const sd = v.m_StreamData; let data = v['image data']; if (sd && sd.size) data = res[sd.path.split('/').pop()].slice(Number(sd.offset), Number(sd.offset) + sd.size);
      out[key + ':' + o.pathID] = { name: v.m_Name, w: v.m_Width, h: v.m_Height, fmt: v.m_TextureFormat, mips: v.m_MipCount, size: data.length, md5: crypto.createHash('md5').update(data).digest('hex').slice(0, 8), blob: v.m_PlatformBlob ? v.m_PlatformBlob.length : '-' }; } }
}
const byName = {}; for (const [k, v] of Object.entries(out)) (byName[v.name] ||= {})[k.split(":")[0]] = v; console.log(Object.keys(out).length, "textures");
let same = 0, n = 0;
for (const nm of Object.keys(byName)) { const a = byName[nm].pc, b = byName[nm].ps4; if (!a || !b) continue; n++; if (a.md5 === b.md5) same++;
  if (n <= 12) console.log(a.name.padEnd(28), `pc ${a.w}x${a.h} fmt${a.fmt} mips${a.mips} ${a.size} ${a.md5} blob${a.blob} | ps4 ${b.w}x${b.h} fmt${b.fmt} mips${b.mips} ${b.size} ${b.md5} blob${b.blob}`); }
console.log(n, 'textures in both,', same, 'identical bytes');
