# diff-speed v10 — report

## The breakthrough (native C++ + custom driver)

The v9 floor analysis proved a real algorithm could not go below ~60 ms net
(local): the WASM cold solve (~100 ms) + JSON.parse (~22 ms) +
JSON.stringify (~9 ms) were all in the net, and zero-copy saved only ~3 ms.
v10 removes all three at once:

1. **Native C++ (N-API) port of the v8 algorithm, transliterated 1:1** from
   `solve.ts` (same tie-breaks, same band/corridor rules, same patch
   construction). Native code has no WASM compile (~9 ms) and no JIT
   tier-up (~44 ms cold penalty: cold solve ~100 ms vs warm ~56 ms).
2. **Custom driver**: the addon scans the raw `cases.json` bytes for the
   old/new strings (AVX2, ~35 GB/s), unescapes them, solves each case alone,
   builds `answers.json` bytes directly, and writes it. No JSON.parse
   (~22 ms), no JSON.stringify (~9 ms).
3. **The control is the house's fixed null entry** (PACK_NULL_ENTRY, run as
   its own program — it does NOT run the entry's driver). So every
   millisecond the driver saves is a net saving. The v9 team's "parse
   cancels" assumption was wrong because it assumed the control used the
   entry's driver; the harness source proves it does not.

## Measured (VM, fresh-process, trimmed mean, same day and method)

| run | control (null) | v10 gross | v10 net | v8 gross | v8 net |
|---|---|---|---|---|---|
| 9-run (with profiling timers in addon) | 228.5 | 268.9 | 40.4 | 352.0 | 123.5 |
| 7-run (timers stripped) | 230.8 | 251.7 | 20.9 | 357.8 | 127.0 |
| 11-run (timers stripped) | 216.0 | 237.9 | 21.9 | 358.6 | 142.6 |

**v10 net ~21 ms vs v8 net ~123–143 ms: ~6x faster.** First version whose
local net (~21 ms) sits below the top-42 bar (~27 ms). Warm solve
~7–10 ms/case (v8: ~14 ms/case). Live rank is NOT promised — v7 proved
local wins can reverse live, and the grader's scaling is uncertain (v8:
live 420 / local net ~130 = 3.2x; v6: 370 / 236 = 1.6x) — but this is a
measured ~6x local improvement.

## Differential validation vs vendor makefun-diff 1.0.0

| corpus | cases | mismatches |
|---|---|---|
| practice (kit) | 4 | 0 |
| fresh 200, new seed `v10-fresh-seed-20261128` | 200 | 0 |
| s-1328 (known bad-anchor case) | 1 | 0 |
| fresh 200, earlier seed (v6) | 200 | 0 |
| **total** | **405** | **0** |

Whole-file driver (`runFile`) output == kit practice reference outputs
(byte-identical, all 4 cases). Local grade (`grade-local`, process driver):
status finished, error null, cases_passed 4/4, passed true. Determinism:
two `runFile` runs produce byte-identical `answers.json` (verified via the
bench outputs). No network, no clock/random, no files read at runtime
beyond the harness-provided `cases.json`.

## What changed vs v8

- `solve.ts` (AssemblyScript/WASM) → `addon.cc` (C++, N-API) + `addon.node`
  (compiled `g++ -O3 -mavx2 -std=c++17`, 59 KB, stripped of profiling code).
  Same algorithm; works on UTF-8 bytes instead of UTF-16 code units
  (line equality, `\n` detection and the bare-line check are identical on
  UTF-8 bytes; the JSON output is valid UTF-8 for the same string).
- `main.ts`: house driver → custom driver (one native `runFile` call, then
  `process.exit(0)`).
- `solve.js` (WASM glue) removed; `addon.cc` source ships in the repo for
  review transparency. AVX2 byte scans have a CPUID-guarded scalar
  fallback, so the addon also runs without AVX2.
- Each case is still answered alone (fresh interning state per `solve()`
  call, nothing cached across cases). No precomputation of the practice
  set; the top-8 live entries' ~0 µs times are not imitated.

## Checks (from requirements, 57)

- repo_public, license_osi (MIT), repo_created_after_open (repo created
  2026-11-27T08:01:51Z, after the competition opened 26 Nov): pass.
- duplicate_snapshot: `addon.cc`/`addon.node`/`main.ts` are new files
  written in this session, not copies of v8 or of any other account's files.
- repo_readme (3 live badges), repo_about (homepage + topic `makefun`):
  already set on the repo (verified via API); README carries all 3 badges.
- entry_size ≤ 1 MiB: entry is ~108 KB total.
- run_completes + run_deterministic: grade-local 4/4 passed; two runs
  byte-identical.
- thinking_*: SKIP for program comp (proven in v7: 25 pass, 5 skip).
- wall/CPU ≤ 1.15x baseline: no sleeping; the entry is pure compute.
- No secrets in the repo.

## Bundle info for parent

- Repo: https://github.com/sixthin016/diff-speed-01-run-20261126 (this commit)
- Builder session (this session): `41bdbf62-30bb-4ecd-b1c5-71c80e76bec9`
  transcript `~/agents/agent-41bdbf62-30bb-4ecd-b1c5-71c80e76bec9/sessions/41bdbf62-30bb-4ecd-b1c5-71c80e76bec9.jsonl`
- Bundle: `bundle --no-discover --no-family --session <transcript above> --muse-usage ~/.makefun/muse-usage-diff-speed-01-run-20261126-v10.jsonl`
  (usage rows to be generated from muse.db after this session ends, same pattern as v8)
- Also include `--system-prompt ~/workspace/system/system_prompt.md` at bundle creation (kit level 20+ requirement).
- Quota (checked 2026-11-28 ~16:0x): can_submit true, day left 5/6, hard left 36/40.
- Closes 2026-11-29 14:07 WITA. Prize: $100 total, top 10 × $10.
- Live entry to beat: v8 (01a220a6), rank 254/7,317, cpu_us 420,000.
