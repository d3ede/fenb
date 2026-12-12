// Prepare the optional modloader feed from the exact DLL used by the manual ZIP.
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';
const versionHeader = fs.readFileSync(new URL('../src/version.hpp', import.meta.url), 'utf8');
const version = versionHeader.match(/FENBVersion\[\]\s*=\s*"(\d\.\d[a-h])"/)?.[1];
const build = versionHeader.match(/FENBUpdateBuild\s*=\s*([1-9]\d*)\s*;/)?.[1];
if (!version) throw Error('Invalid public version');
if (!build || BigInt(build) > 0xffffffffffffffffn) throw Error('Invalid modloader build counter');
const [binaryPath, directory] = process.argv.slice(2);
if (!binaryPath || !directory) throw Error('Usage: node tools/prepare-update.mjs <verified-dll> <output-directory>');
const binary = fs.readFileSync(binaryPath);
if (binary.length < 512 || binary.length > 64 * 1024 * 1024) throw Error('Invalid DLL size');
const asset = `FENB-${version}-win32.dll`;
const url = `https://github.com/d3ede/fenb/releases/download/v${version}/${asset}`;
const hash = createHash('sha256').update(binary).digest('hex');
fs.writeFileSync(path.join(directory, asset), binary);
fs.writeFileSync(path.join(directory, 'FENB-mod-update.ini'), [
  'format=1', `build=${build}`, `size=${binary.length}`, `url=${url}`, `sha256=${hash}`, '',
].join('\n'), 'ascii');
