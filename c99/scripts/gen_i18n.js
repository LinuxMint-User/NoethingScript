#!/usr/bin/env node
// 从 TS 解释器的 LANG_PACKS 生成 c99/src/i18n_packs.inc（zh/en 逐字对齐，C-022）。
// 用法: node c99/scripts/gen_i18n.js [--check]
//   --check  只校验磁盘上的生成结果是否与当前 LANG_PACKS 一致（不写文件）
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = path.resolve(__dirname, '..', '..');
const TS_FILE = path.join(ROOT, 'noethingScript-Interpreter.ts');
const OUT_FILE = path.join(ROOT, 'c99', 'src', 'i18n_packs.inc');

// 从 TS 源码中截取 LANG_PACKS 的纯 JS 对象字面量（跳开字符串与注释，按花括号配平）
function extractObjectLiteral(src) {
  const at = src.indexOf('const LANG_PACKS');
  if (at === -1) throw new Error('未找到 `const LANG_PACKS`');
  const eq = src.indexOf('= {', at);
  if (eq === -1) throw new Error('未找到 LANG_PACKS 的 `= {`');
  let i = eq + 2;
  const start = i;
  let depth = 0;
  let state = 'code';
  for (; i < src.length; i++) {
    const c = src[i];
    const n = src[i + 1];
    if (state === 'code') {
      if (c === "'") state = 'sq';
      else if (c === '"') state = 'dq';
      else if (c === '`') throw new Error('LANG_PACKS 中出现模板字符串，生成器需要扩展');
      else if (c === '/' && n === '/') { state = 'lc'; i++; }
      else if (c === '/' && n === '*') { state = 'bc'; i++; }
      else if (c === '{') depth++;
      else if (c === '}') {
        depth--;
        if (depth === 0) { i++; break; }
      }
    } else if (state === 'sq' || state === 'dq') {
      if (c === '\\') i++;
      else if ((state === 'sq' && c === "'") || (state === 'dq' && c === '"')) state = 'code';
    } else if (state === 'lc') {
      if (c === '\n') state = 'code';
    } else if (state === 'bc') {
      if (c === '*' && n === '/') { state = 'code'; i++; }
    }
  }
  if (depth !== 0) throw new Error('LANG_PACKS 花括号不配平');
  return src.slice(start, i);
}

// JS 字符串 → C 字符串字面量（全部非 ASCII 与控制字节用三位八进制转义，生成物纯 ASCII，
// C 编译后还原为与 TS 完全相同的 UTF-8 字节序列）
function cstr(s) {
  if (s === undefined || s === null) return 'NULL';
  const bytes = Buffer.from(String(s), 'utf8');
  let out = '"';
  for (let k = 0; k < bytes.length; k++) {
    const b = bytes[k];
    if (b === 0x22) out += '\\"';
    else if (b === 0x5c) out += '\\\\';
    else if (b === 0x0a) out += '\\n';
    else if (b === 0x0d) out += '\\r';
    else if (b === 0x09) out += '\\t';
    else if (b < 0x20 || b >= 0x7f) out += '\\' + b.toString(8).padStart(3, '0');
    else if (b === 0x3f && bytes[k + 1] === 0x3f &&
             '=(/)' + "'<!>-".includes(String.fromCharCode(bytes[k + 2]))) out += '\\?';
    else out += String.fromCharCode(b);
  }
  return out + '"';
}

function build() {
  const src = fs.readFileSync(TS_FILE, 'utf8');
  const literal = extractObjectLiteral(src);
  const packs = new Function('return (' + literal + ');')();
  const zh = packs.zh || {};
  const en = packs.en || {};

  const keys = Object.keys(zh);
  const enOnly = Object.keys(en).filter((k) => !(k in zh));
  const missingEn = keys.filter((k) => !(k in en));

  const lines = [];
  lines.push('/* 自动生成，请勿手改（来源: noethingScript-Interpreter.ts 的 LANG_PACKS，C-022 逐字对齐）。');
  lines.push(' * 重新生成: node c99/scripts/gen_i18n.js');
  lines.push(' * 条目数: zh ' + keys.length + ' / en ' + Object.keys(en).length +
             '，en 缺 ' + missingEn.length + '（回退 zh）' + (enOnly.length ? '，en 独有 ' + enOnly.length : ''));
  lines.push(' */');
  lines.push('static const ns_i18n_entry ns_i18n_entries[] = {');
  for (const k of keys) {
    lines.push('    {' + cstr(k) + ', ' + cstr(zh[k]) + ', ' + cstr(en[k]) + '},');
  }
  for (const k of enOnly) {
    lines.push('    {' + cstr(k) + ', NULL, ' + cstr(en[k]) + '},');
  }
  lines.push('};');
  lines.push('');

  return {
    content: lines.join('\n'),
    stats: { zh: keys.length, en: Object.keys(en).length, missingEn, enOnly }
  };
}

function main() {
  const check = process.argv.includes('--check');
  const { content, stats } = build();
  if (check) {
    const cur = fs.existsSync(OUT_FILE) ? fs.readFileSync(OUT_FILE, 'utf8') : null;
    if (cur !== content) {
      console.error('[gen_i18n] 生成结果与磁盘不一致，请重新运行: node c99/scripts/gen_i18n.js');
      process.exit(1);
    }
    console.log('[gen_i18n] 一致 (zh ' + stats.zh + ' / en ' + stats.en + ')');
    return;
  }
  fs.mkdirSync(path.dirname(OUT_FILE), { recursive: true });
  fs.writeFileSync(OUT_FILE, content);
  console.log('[gen_i18n] 已写入 ' + path.relative(ROOT, OUT_FILE) +
              ' (zh ' + stats.zh + ' / en ' + stats.en +
              '，en 缺 ' + stats.missingEn.length + '，en 独有 ' + stats.enOnly.length + ')');
}

main();
