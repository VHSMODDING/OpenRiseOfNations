// Annotate a Ghidra disassembly (DisasmFunctions output) with the internal strings its `ADD reg,0xOFF` after an
// int_str_array load refers to (Data/internal_strings.xml element OFF/0x14), and loc strings (loc_str_array) offsets.
//   node re/tools/annotate-asm-intstr.mjs <file.asm>... [--install <game dir>]
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const args = process.argv.slice(2);
const ii = args.indexOf('--install');
const install = ii >= 0 ? args.splice(ii, 2)[1] : path.join(os.homedir(), 'Games/RiseOfNations');
const xml = fs.readFileSync(path.join(install, 'Data/internal_strings.xml'), 'utf8');
const strs = [...xml.matchAll(/<STRING\b[^>]*?(?:\/>|>([\s\S]*?)<\/STRING>)/g)].map(m => m[1] ?? '');
for (const f of args) {
  const lines = fs.readFileSync(f, 'utf8').split('\n');
  const intReg = new Map();  // register -> true when it holds int_str_array->field_0x10
  for (let i = 0; i < lines.length; i++) {
    const l = lines[i];
    const m = l.match(/^\S+\s+MOV (E[A-Z]{2}),dword ptr \[(E[A-Z]{2}) \+ 0x10\].*int_str_array/);
    if (m) intReg.set(m[1], true);
    const a = l.match(/^\S+\s+(?:ADD|LEA) (E[A-Z]{2}),(?:0x([0-9a-f]+)|\[(E[A-Z]{2}) \+ 0x([0-9a-f]+)\])/);
    if (a) {
      const reg = a[1], src = a[3] ?? a[1], hex = a[2] ?? a[4];
      if (intReg.get(src) && hex) {
        const off = parseInt(hex, 16);
        if (off % 0x14 === 0 && strs[off / 0x14] !== undefined) lines[i] += `    ; "${strs[off / 0x14]}"`;
        intReg.delete(src);
      }
    }
  }
  process.stdout.write(lines.join('\n'));
}
