// makefun-diff drop-in, v10: native C++ (N-API) implementation of the v8
// algorithm (anchor-split banded Myers + corridor verification + exact
// banded fallback), transliterated 1:1 from v8 solve.ts so the answers are
// byte-identical to makefun-diff 1.0.0. The addon is compiled from addon.cc
// (in this repo) with g++ -O3 -mavx2; no install step, no network, no files
// read at runtime beyond the harness-provided /input/cases.json.
//
// Driver: unlike the house driver this does NOT JSON.parse the input nor
// JSON.stringify the output. The addon scans the raw cases.json bytes for
// the old/new strings, unescapes them, solves each case alone (fresh
// interning state per case, nothing cached across cases), builds
// answers.json bytes directly, and writes it. Deterministic: same input ->
// same output bytes.

import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const addon = require('./addon.node') as {
  runFile(input: Buffer, outputPath: string): number;
};

const INPUT_DIR = process.env.MAKEFUN_INPUT_DIR ?? '/input';
const OUTPUT_DIR = process.env.MAKEFUN_OUTPUT_DIR ?? '/output';

const buf = readFileSync(join(INPUT_DIR, 'cases.json'));
const n = addon.runFile(buf, join(OUTPUT_DIR, 'answers.json'));
if (typeof n !== 'number' || n <= 0) throw new Error('diff-speed v10: no cases solved');
process.exit(0);
