#!/usr/bin/env node
// Disassemble methods of the PS4 Il2cppUserAssemblies.prx (CUSA12878 2.04) with labels from the
// Il2CppInspectorRedux dump: call targets, MethodInfo*/TypeInfo* slots and string literals.
//
//   node tools/disasm.js <target> [<target> ...]
//
// A target is a hex VA ("0x9875A0"), a VA range ("0x9875A0-0x987620"), or a search string matched
// (case-insensitive substring) against "Namespace/Class::Method(Args)" labels, e.g.
// "BeatmapLevelsModel::ReloadCustomLevelPackCollectionAsync". A search that matches several methods lists them
// (up to 40) instead of disassembling, unless the target ends in "!" (disassemble every match, max 10).
// Also: `node tools/disasm.js --find <text>` lists matching labels with addresses.
//
// Needs Docker with the ps4-goldhen-build image (GNU objdump). The first run builds an address index
// (addr-index.tsv next to il2cpp.json, ~1 min); later runs read that.

const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const PS4 = path.resolve(__dirname, '..', '..');
const DUMP = path.join(PS4, 'Analysis', 'CUSA12878-2.04', 'il2cpp', 'redux');
const JSON_PATH = path.join(DUMP, 'il2cpp.json');
const INDEX = path.join(DUMP, 'addr-index.tsv');
const PRX_REL = 'GameDump/CUSA12878-patch0/Media/Modules/Il2cppUserAssemblies.prx';
const TEXT_FILE_OFFSET = 0x4000;

function clean(s) { return String(s).replace(/[\t\r\n]/g, ' '); }

function methodLabel(m) {
  // group: "Assembly.dll/Ns/Parts/Class"; dotNetSignature: "Ret Name(Args)" or "Name(Args)" for ctors
  const grp = m.group.replace(/^[^/]*\//, '');
  const sig = m.dotNetSignature;
  const paren = sig.indexOf('(');
  const head = sig.slice(0, paren).trim().split(' ');
  const name = head[head.length - 1];
  return `${grp}::${name}${sig.slice(paren)}`;
}

function buildIndex() {
  process.stderr.write('Building address index from il2cpp.json ...\n');
  const j = JSON.parse(fs.readFileSync(JSON_PATH, 'utf8')).addressMap;
  const rows = [];
  for (const m of j.methodDefinitions) rows.push(['M', m.virtualAddress, methodLabel(m)]);
  for (const m of j.constructedGenericMethods) rows.push(['G', m.virtualAddress, methodLabel(m)]);
  for (const m of j.methodInfoPointers) rows.push(['MI', m.virtualAddress, `MethodInfo* ${m.dotNetSignature} @${m.methodAddress}`]);
  for (const t of j.typeInfoPointers) rows.push(['TI', t.virtualAddress, `TypeInfo* ${t.dotNetType}`]);
  for (const t of j.typeRefPointers) rows.push(['TR', t.virtualAddress, `TypeRef* ${t.dotNetType}`]);
  for (const s of j.stringLiterals) rows.push(['S', s.virtualAddress, `"${clean(s.string).slice(0, 120)}"`]);
  for (const a of j.functionAddresses) rows.push(['F', a, '']);
  fs.writeFileSync(INDEX, rows.map(r => r.map(clean).join('\t')).join('\n'));
}

function loadIndex() {
  if (!fs.existsSync(INDEX)) buildIndex();
  const labels = new Map();   // addr -> label (methods win over others)
  const methods = [];         // [addr, label]
  const funcStarts = [];
  for (const line of fs.readFileSync(INDEX, 'utf8').split('\n')) {
    const [kind, hex, label] = line.split('\t');
    const a = parseInt(hex, 16);
    if (kind === 'F') { funcStarts.push(a); continue; }
    if (kind === 'M' || kind === 'G') methods.push([a, label]);
    const prev = labels.get(a);
    if (!prev || kind === 'M') labels.set(a, prev && kind !== 'M' ? prev : (prev && kind === 'M' ? `${label} | ${prev}` : label));
  }
  for (const [a] of methods) funcStarts.push(a);
  const starts = [...new Set(funcStarts)].sort((x, y) => x - y);
  return { labels, methods, starts };
}

function nextStart(starts, a) {
  let lo = 0, hi = starts.length;
  while (lo < hi) { const mid = (lo + hi) >> 1; if (starts[mid] <= a) lo = mid + 1; else hi = mid; }
  return starts[lo] ?? a + 0x200;
}

const hex = n => '0x' + n.toString(16).toUpperCase().padStart(8, '0');

function main() {
  const args = process.argv.slice(2);
  if (!args.length) { console.error('usage: node tools/disasm.js <0xVA | 0xA-0xB | search[!]> ... | --find <text>'); process.exit(1); }
  const idx = loadIndex();
  if (args[0] === '--find') {
    const q = args.slice(1).join(' ').toLowerCase();
    const hits = idx.methods.filter(([, l]) => l.toLowerCase().includes(q));
    for (const [a, l] of hits.slice(0, 200)) console.log(`${hex(a)}  ${l}`);
    if (hits.length > 200) console.log(`... ${hits.length - 200} more`);
    return;
  }
  const ranges = [];
  for (const t of args) {
    let m;
    if ((m = t.match(/^(0x[0-9a-f]+)-(0x[0-9a-f]+)$/i))) ranges.push([parseInt(m[1], 16), parseInt(m[2], 16)]);
    else if (/^0x[0-9a-f]+$/i.test(t)) { const a = parseInt(t, 16); ranges.push([a, nextStart(idx.starts, a)]); }
    else {
      const all = t.endsWith('!');
      const q = (all ? t.slice(0, -1) : t).toLowerCase();
      const hits = idx.methods.filter(([, l]) => l.toLowerCase().includes(q));
      const uniq = [...new Map(hits.map(h => [h[0], h])).values()];
      if (!uniq.length) { console.log(`# no method matches "${t}"`); continue; }
      if (uniq.length > 1 && !all) {
        console.log(`# "${t}" matches ${uniq.length} methods (append ! to disassemble all, max 10):`);
        for (const [a, l] of uniq.slice(0, 40)) console.log(`#   ${hex(a)}  ${l}`);
        continue;
      }
      for (const [a] of uniq.slice(0, 10)) ranges.push([a, nextStart(idx.starts, a)]);
    }
  }
  if (!ranges.length) return;
  // One docker run for all ranges.
  const cmds = ranges.map(([s, e]) =>
    `echo '@@@ ${hex(s)}'; objdump -D -b binary -m i386:x86-64 -M intel --no-show-raw-insn ` +
    `--start-address=${s + TEXT_FILE_OFFSET} --stop-address=${e + TEXT_FILE_OFFSET} /work/${PRX_REL} | tail -n +8`).join('; ');
  const out = execFileSync('docker', ['run', '--rm', '-v', `${PS4.replace(/\\/g, '/')}:/work`, 'ps4-goldhen-build', 'sh', '-c', cmds],
    { encoding: 'utf8', maxBuffer: 256 << 20, env: { ...process.env, MSYS_NO_PATHCONV: '1' } });
  for (let line of out.split('\n')) {
    if (line.startsWith('@@@ ')) { const a = parseInt(line.slice(4), 16); console.log(`\n=== ${hex(a)}  ${idx.labels.get(a) || '(no label)'}`); continue; }
    if (!line.trim() || /^[0-9a-f]+ <\.data/.test(line)) continue;
    // objdump works in file offsets: turn the address column, branch targets and rip-relative "# 0x..." comments into VAs.
    const toVa = h => (parseInt(h, 16) - TEXT_FILE_OFFSET).toString(16);
    line = line
      .replace(/^\s*([0-9a-f]+):/, (_, a) => ` ${toVa(a)}:`)
      .replace(/^(\s*[0-9a-f]+:\s+(?:call|jmp|j[a-z]+)\s+)0x([0-9a-f]+)/, (_, p, a) => `${p}0x${toVa(a)}`)
      .replace(/# 0x([0-9a-f]+)/, (_, a) => `# 0x${toVa(a)}`)
      .replace(/ <\.data\+0x[0-9a-f]+>/g, '');
    const notes = [];
    for (const m of line.matchAll(/0x([0-9a-f]{3,})/gi)) {
      const a = parseInt(m[1], 16);
      const l = idx.labels.get(a);
      if (l && !notes.includes(l)) notes.push(l);
    }
    console.log(notes.length ? `${line}    ; ${notes.join(' ; ')}` : line);
  }
}

main();
