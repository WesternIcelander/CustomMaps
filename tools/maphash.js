#!/usr/bin/env node
// Custom level hash, as SongCore computes it on PC (levelID = "custom_level_" + hash). Reference implementation
// for the plugin's C code, and a checker against SongCore's own cache.
//
//   node tools/maphash.js <map folder> [...]                 print HASH  folder
//   node tools/maphash.js --check <CustomLevels dir> <SongHashData.dat>
//                                                            compare with SongCore's cached hashes (by folder name)
//
// Algorithm (SongCore master, Utilities/Hashing.cs): one SHA-1 over the raw bytes of, in order,
//   v2/v3 Info.dat: Info.dat, then every _difficultyBeatmapSets[]._difficultyBeatmaps[]._beatmapFilename
//   v4 Info.dat:    Info.dat, audio.audioDataFilename, then per difficultyBeatmaps[]: beatmapDataFilename,
//                   lightshowDataFilename (no dedupe: a shared lightshow is hashed every time)
// Missing files (other than Info.dat) are skipped. Output is 40 upper-case hex digits. Bytes are hashed as stored
// (no BOM or newline changes); only the JSON is parsed with a BOM stripped, to read the file names.

const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

function infoPath(dir) {
  for (const n of ['Info.dat', 'info.dat']) { const p = path.join(dir, n); if (fs.existsSync(p)) return p; }
  return null;
}

function mapHash(dir) {
  const info = infoPath(dir);
  if (!info) throw new Error('no Info.dat');
  const raw = fs.readFileSync(info);
  const j = JSON.parse(raw.toString('utf8').replace(/^\uFEFF/, ''));
  let files;
  if (Array.isArray(j.difficultyBeatmaps)) { // v4
    files = [j.audio && j.audio.audioDataFilename];
    for (const d of j.difficultyBeatmaps) files.push(d.beatmapDataFilename, d.lightshowDataFilename);
  } else {
    files = [];
    for (const s of j._difficultyBeatmapSets || []) for (const d of s._difficultyBeatmaps || []) files.push(d._beatmapFilename);
  }
  const h = crypto.createHash('sha1');
  h.update(raw);
  for (const f of files) {
    if (typeof f !== 'string' || !f) continue;
    const p = path.join(dir, f);
    if (fs.existsSync(p) && fs.statSync(p).isFile()) h.update(fs.readFileSync(p));
  }
  return h.digest('hex').toUpperCase();
}

function main() {
  const a = process.argv.slice(2);
  if (a[0] === '--check') {
    const [root, cacheFile] = a.slice(1);
    const cache = JSON.parse(fs.readFileSync(cacheFile, 'utf8').replace(/^\uFEFF/, ''));
    const byFolder = new Map(Object.entries(cache).map(([k, v]) => [k.split(/[\\/]/).pop(), v.songHash]));
    let same = 0, diff = 0, missing = 0;
    for (const d of fs.readdirSync(root)) {
      const want = byFolder.get(d);
      if (!want) { missing++; continue; }
      let got;
      try { got = mapHash(path.join(root, d)); } catch (e) { got = 'ERR ' + e.message; }
      if (got === want) same++; else { diff++; if (diff <= 20) console.log(`DIFF ${d}: ours ${got}, SongCore ${want}`); }
    }
    console.log(`match ${same}, differ ${diff}, not in cache ${missing}`);
    return;
  }
  for (const d of a) {
    try { console.log(`${mapHash(d)}  ${d}`); } catch (e) { console.log(`ERROR ${e.message}  ${d}`); }
  }
}

if (require.main === module) main();
module.exports = { mapHash };
