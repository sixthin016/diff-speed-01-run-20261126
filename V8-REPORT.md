# diff-speed v8 — report

## Live state at build time (2026-11-28 ~13:0x WITA)

| entry | submission | median_cpu_us | interval | rank |
|---|---|---|---|---|
| v7 (SEG 55) | 01a21f44-4b3f-7755-ad43-d638efd30b59 | 450,000 | [430k, 520k] | 184/5,542 |
| v6 | 01a21c99-ad71-74ce-9af0-d5884bede83e | 370,000 | [330k, 510k] | 138 (earlier) |
| v5 | 01a21c09-37d6-7371-969d-8c74d589e7cd | 1,320,000 | — | superseded |

v7 was faster than v6 locally but SLOWER live. Top 1–3 all report median
0 ms (tyrionoprpg-dot, yuki-kato, makoyo-del) and all have source_withheld —
no source to dissect, only titles. Live timing is quantized; local CPU is the
only measurable signal, and a local win does not guarantee a live rank win.

## Change vs v7

One parameter only: ANCHOR_SEG 55 → 110. HT_CAP stays 65536, CORRIDOR_W
stays 64 (v6-proven; the 16/32 ladder was unsound — case s-1328: anchored
D=626 vs optimal 564, narrow corridor agreed with the wrong anchored path).

## Sweep (VM, Node v24.22.1, fresh-process harness work/bench.py, practice 4 cases)

| variant | fresh trimmed-mean | warm median |
|---|---|---|
| v7 repo (SEG 55) | 368.4 ms (5 runs) / 379.4 ms (9 runs) | 63.6 ms |
| v6 (git show 0c2118e) | 408.2 ms (5 runs) | 111.3 ms |
| v5 | 710.2 ms (5 runs) | — |
| SEG 80 | 360.0 ms (5 runs) | — |
| **SEG 110 (v8)** | **346.8 ms (5 runs) / 364.9 ms (9 runs)** | **54.9 ms** |
| SEG 140 | — | 60.1 ms |
| SEG 220 | 363.8 ms (5 runs) | 62.3 ms |
| HT_CAP 32K / 128K | 366.9 / 379.6 ms | — |

All variants 4/4 correct on the practice set. Fresh-process gross is dominated
by Node/WASM startup + JSON.parse of the 8.5 MB cases.json (~83–180 ms), not
solve() — warm solve() is the remaining lever, and main.ts is the house driver
and must stay unchanged.

## Differential validation vs vendor makefun-diff 1.0.0 (v7_diff.mjs)

| corpus | cases | mismatches |
|---|---|---|
| s-1328 (known bad-anchor case) | 1 | 0 |
| cases_small.json | 2,000 | 0 |
| cases_small2.json | 2,000 | 0 |
| cases_big0.json chunk 1 | 25 | 0 |
| cases_big1.json chunk 1 | 25 | 0 |
| **total** | **4,051** | **0** |

Warm avg per case: entry 0.85–0.93 ms (small) / ~19 ms (big) vs vendor
1.95–2.14 ms (small) / ~351 ms (big).

## Artifacts

- WASM sha256 `aa515d41c83c811f92e38e16379b91dfd49f24c7f4d2ca2b700b93130d60f05e`
- solve.js 14,913 bytes (same size as v7)
- solve.ts source: `~/workspace/makefun/diff-speed-01-run-20261126-v8-work/solve.ts`
- Validation log: `/tmp/diff-v8-validate.log` (chunks in v8-work/val/ — delete after submit)
- Toolchain: AssemblyScript 0.27.36, flags `--runtime stub --optimize --enable simd --initialMemory 64 --maximumMemory 16384`
- main.ts: house driver, byte-identical to v7 repo main.ts

## Target (honest)

Beat v6's live 370 ms median. Nothing guarantees it — v7 proved local wins
can reverse live, and the top-3's 0 ms medians show the live metric is
quantized. This is a measured local improvement (SEG 110 beats SEG 55 and v6
on both fresh-process and warm harnesses, validated exact on 4,051 cases),
not a promise.

## Bundle info for parent

- Repo: https://github.com/sixthin016/diff-speed-01-run-20261126 (this commit)
- Builder session (this session): `08c483b8-56b9-46e0-9e6e-43d1075ec189`
  transcript `~/agents/agent-08c483b8-56b9-46e0-9e6e-43d1075ec189/sessions/08c483b8-56b9-46e0-9e6e-43d1075ec189.jsonl`
- Bundle: `bundle --no-discover --no-family --session <transcript above> --muse-usage ~/.makefun/muse-usage-diff-speed-01-run-20261126-v8.jsonl`
  (usage rows to be generated from muse.db after this session ends, same pattern as png v4)
- Quota (checked 2026-11-28 ~13:1x): can_submit true, day left 6/6, hard left 37
- Closes 2026-11-29 14:07 WITA
