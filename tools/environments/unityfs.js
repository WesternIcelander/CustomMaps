// Minimal UnityFS bundle + SerializedFile reader (format 22), for analysis.
const fs = require('fs');
const COMMON = JSON.parse(fs.readFileSync(__dirname + '/commonstrings.json', 'utf8'));

function lz4(src, outSize) {
  const out = Buffer.alloc(outSize); let i = 0, o = 0;
  while (i < src.length) {
    const tok = src[i++]; let lit = tok >> 4;
    if (lit === 15) { let b; do { b = src[i++]; lit += b; } while (b === 255); }
    src.copy(out, o, i, i + lit); i += lit; o += lit;
    if (i >= src.length) break;
    const off = src[i] | (src[i + 1] << 8); i += 2;
    let ml = tok & 15;
    if (ml === 15) { let b; do { b = src[i++]; ml += b; } while (b === 255); }
    ml += 4; let p = o - off;
    for (let k = 0; k < ml; k++) out[o++] = out[p++];
  }
  return out;
}

class R {
  constructor(b, le = false) { this.b = b; this.p = 0; this.le = le; }
  u8() { return this.b[this.p++]; }
  bool() { return this.b[this.p++] !== 0; }
  i16() { const v = this.le ? this.b.readInt16LE(this.p) : this.b.readInt16BE(this.p); this.p += 2; return v; }
  u16() { const v = this.le ? this.b.readUInt16LE(this.p) : this.b.readUInt16BE(this.p); this.p += 2; return v; }
  i32() { const v = this.le ? this.b.readInt32LE(this.p) : this.b.readInt32BE(this.p); this.p += 4; return v; }
  u32() { const v = this.le ? this.b.readUInt32LE(this.p) : this.b.readUInt32BE(this.p); this.p += 4; return v; }
  i64() { const v = this.le ? this.b.readBigInt64LE(this.p) : this.b.readBigInt64BE(this.p); this.p += 8; return v; }
  u64() { const v = this.le ? this.b.readBigUInt64LE(this.p) : this.b.readBigUInt64BE(this.p); this.p += 8; return v; }
  f32() { const v = this.le ? this.b.readFloatLE(this.p) : this.b.readFloatBE(this.p); this.p += 4; return v; }
  f64() { const v = this.le ? this.b.readDoubleLE(this.p) : this.b.readDoubleBE(this.p); this.p += 8; return v; }
  cstr() { const e = this.b.indexOf(0, this.p); const s = this.b.toString('utf8', this.p, e); this.p = e + 1; return s; }
  bytes(n) { const s = this.b.slice(this.p, this.p + n); this.p += n; return s; }
  align(n = 4) { this.p = (this.p + n - 1) & ~(n - 1); }
}

function readBundle(file) {
  const b = fs.readFileSync(file); const r = new R(b);
  const sig = r.cstr(); if (sig !== 'UnityFS') throw new Error('not UnityFS: ' + sig);
  const fmt = r.u32(); const player = r.cstr(); const engine = r.cstr();
  const size = r.i64(); const csize = r.u32(); const usize = r.u32(); const flags = r.u32();
  if (fmt >= 7) r.align(16);
  let infoBuf;
  if (flags & 0x80) infoBuf = b.slice(b.length - csize, b.length); else infoBuf = r.bytes(csize);
  const ct = flags & 0x3f;
  const info = ct === 0 ? infoBuf : (ct === 2 || ct === 3) ? lz4(infoBuf, usize) : null;
  if (!info) throw new Error('blocks info compression ' + ct);
  if (flags & 0x200) r.align(16);
  const ir = new R(info); ir.bytes(16);
  const blocks = []; for (let n = ir.i32(), k = 0; k < n; k++) blocks.push({ u: ir.u32(), c: ir.u32(), f: ir.u16() });
  const nodes = []; for (let n = ir.i32(), k = 0; k < n; k++) nodes.push({ off: Number(ir.i64()), size: Number(ir.i64()), flags: ir.u32(), path: ir.cstr() });
  const parts = []; const comp = new Set();
  for (const bl of blocks) {
    const c = b.slice(r.p, r.p + bl.c); r.p += bl.c; const t = bl.f & 0x3f; comp.add(t);
    if (t === 0) parts.push(c); else if (t === 2 || t === 3) parts.push(lz4(c, bl.u)); else throw new Error('block compression ' + t);
  }
  const data = Buffer.concat(parts);
  return { fmt, player, engine, flags, compression: [...comp], files: nodes.map(n => ({ path: n.path, flags: n.flags, data: data.slice(n.off, n.off + n.size) })) };
}

function readTypeTree(r, common) {
  const nn = r.i32(), sl = r.i32(); const raw = [];
  for (let k = 0; k < nn; k++) raw.push({ version: r.u16(), level: r.u8(), typeFlags: r.u8(), typeOff: r.u32(), nameOff: r.u32(), size: r.i32(), index: r.i32(), meta: r.u32(), refHash: r.u64() });
  const sb = r.bytes(sl);
  const str = o => (o & 0x80000000) ? common.slice(o & 0x7fffffff, common.indexOf('\0', o & 0x7fffffff)) : sb.toString('utf8', o, sb.indexOf(0, o));
  return raw.map(n => ({ level: n.level, type: str(n.typeOff), name: str(n.nameOff), size: n.size, meta: n.meta, flags: n.typeFlags, version: n.version }));
}

function readSerialized(buf, commonKey) {
  const h = new R(buf);
  h.u32(); h.u32(); const version = h.u32(); h.u32();
  if (version < 22) throw new Error('serialized version ' + version);
  const bigEndian = h.u8(); h.bytes(3);
  const metaSize = h.u32(); const fileSize = Number(h.i64()); const dataOffset = Number(h.i64()); h.i64();
  const r = new R(buf, !bigEndian); r.p = h.p;
  const unityVersion = r.cstr(); const platform = r.i32(); const hasTT = r.bool();
  const common = COMMON[commonKey] || COMMON.pc;
  const readType = (isRef) => {
    const t = { classID: r.i32(), stripped: r.bool(), scriptIndex: r.i16() };
    if (isRef || t.classID === 114 || t.classID < 0) t.scriptID = r.bytes(16).toString('hex');
    t.hash = r.bytes(16).toString('hex');
    if (hasTT) {
      t.tree = readTypeTree(r, common);
      if (isRef) { t.klass = r.cstr(); t.ns = r.cstr(); t.asm = r.cstr(); }
      else { const n = r.i32(); t.deps = []; for (let k = 0; k < n; k++) t.deps.push(r.i32()); }
    }
    return t;
  };
  const types = []; for (let n = r.i32(), k = 0; k < n; k++) types.push(readType(false));
  const objects = []; const on = r.i32();
  for (let k = 0; k < on; k++) { r.align(4); objects.push({ pathID: r.i64(), start: Number(r.i64()), size: r.u32(), typeIndex: r.i32() }); }
  const scripts = []; for (let n = r.i32(), k = 0; k < n; k++) { const fi = r.i32(); r.align(4); scripts.push({ file: fi, id: r.i64() }); }
  const externals = []; for (let n = r.i32(), k = 0; k < n; k++) { r.cstr(); const guid = r.bytes(16).toString('hex'); const type = r.i32(); externals.push({ guid, type, path: r.cstr() }); }
  const refTypes = []; for (let n = r.i32(), k = 0; k < n; k++) refTypes.push(readType(true));
  const userInfo = r.cstr();
  for (const o of objects) { o.type = types[o.typeIndex]; o.classID = o.type.classID; o.data = buf.slice(dataOffset + o.start, dataOffset + o.start + o.size); }
  return { version, unityVersion, platform, hasTT, bigEndian, types, objects, scripts, externals, refTypes, userInfo, le: !bigEndian };
}

// Deserialize an object with its type tree into a JS value.
function readObject(obj, le = true) {
  const tree = obj.type.tree; if (!tree) throw new Error('no type tree');
  const r = new R(obj.data, le); let i = 0;
  function children(idx) { const out = []; const lvl = tree[idx].level; for (let j = idx + 1; j < tree.length && tree[j].level > lvl; j++) if (tree[j].level === lvl + 1) out.push(j); return out; }
  function skipEnd(idx) { let j = idx + 1; while (j < tree.length && tree[j].level > tree[idx].level) j++; return j; }
  function read(idx) {
    const n = tree[idx]; let v; let align = (n.meta & 0x4000) !== 0;
    switch (n.type) {
      case 'SInt8': v = r.b.readInt8(r.p++); break;
      case 'UInt8': case 'char': v = r.u8(); break;
      case 'bool': v = r.bool(); break;
      case 'SInt16': case 'short': v = r.i16(); break;
      case 'UInt16': case 'unsigned short': v = r.u16(); break;
      case 'SInt32': case 'int': v = r.i32(); break;
      case 'UInt32': case 'unsigned int': case 'Type*': v = r.u32(); break;
      case 'SInt64': case 'long long': v = r.i64(); break;
      case 'UInt64': case 'unsigned long long': case 'FileSize': v = r.u64(); break;
      case 'float': v = r.f32(); break;
      case 'double': v = r.f64(); break;
      case 'string': { const len = r.i32(); v = r.b.toString('utf8', r.p, r.p + len); r.p += len; const ch = children(idx); if (ch.length && (tree[ch[0]].meta & 0x4000)) align = true; break; }
      case 'TypelessData': { const len = r.i32(); v = { typeless: len, at: r.p }; r.p += len; break; }
      default: {
        const ch = children(idx);
        if (ch.length === 1 && tree[ch[0]].type === 'Array') {
          const arr = ch[0]; const ac = children(arr); const len = r.i32();
          if ((tree[arr].meta & 0x4000)) align = true;
          const el = ac[1]; const et = tree[el];
          if (['UInt8', 'char', 'SInt8'].includes(et.type) && !children(el).length) { v = r.bytes(len); }
          else { v = []; for (let k = 0; k < len; k++) v.push(read(el)); }
        } else if (n.type === 'Array' || (n.flags & 1)) {
          const ac = children(idx); const len = r.i32(); v = []; for (let k = 0; k < len; k++) v.push(read(ac[1]));
        } else { v = {}; for (const c of ch) v[tree[c].name] = read(c); }
      }
    }
    if (align) r.align(4);
    return v;
  }
  const value = read(0);
  return { value, consumed: r.p, size: obj.data.length };
}

module.exports = { readBundle, readSerialized, readObject, R, lz4 };
