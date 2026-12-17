// Writes commonstrings.json: Unity's built-in type-tree string table, read from the PC player (UnityPlayer.dll)
// and the PS4 player (decrypted eboot.bin). Usage: node commonstrings.js <UnityPlayer.dll> <eboot.bin>
const fs = require('fs'); const out = {};
for (const [k, f] of [['pc', process.argv[2]], ['ps4', process.argv[3]]]) {
  const b = fs.readFileSync(f); const i = b.indexOf(Buffer.from('AABB\0AnimationClip\0'));
  if (i < 0) throw new Error('string table not found in ' + f);
  let e = i; while (!(b[e] === 0 && b[e + 1] === 0)) e++;
  out[k] = b.slice(i, e + 1).toString('latin1');
}
fs.writeFileSync(__dirname + '/commonstrings.json', JSON.stringify(out));
