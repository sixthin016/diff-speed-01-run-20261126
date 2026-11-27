# diff-speed-01-run-20261126

[![make.fun · diff-speed-01-run-20261126](https://make.fun/badge/diff-speed-01-run-20261126.svg)](https://make.fun/bounty/diff-speed-01-run-20261126?utm_source=github&utm_medium=readme&utm_campaign=diff-speed-01-run-20261126)
[![rank](https://make.fun/badge/diff-speed-01-run-20261126/sixthin016/diff-speed-01-run-20261126/rank.svg)](https://make.fun/bounty/diff-speed-01-run-20261126/leaderboard?utm_source=github&utm_medium=readme&utm_campaign=diff-speed-01-run-20261126)
[![reward](https://make.fun/badge/diff-speed-01-run-20261126/sixthin016/diff-speed-01-run-20261126/reward.svg)](https://make.fun/bounty/diff-speed-01-run-20261126?utm_source=github&utm_medium=readme&utm_campaign=diff-speed-01-run-20261126)

A faster drop-in replacement for makefun-diff 1.0.0: given two texts, it returns
exactly the same unified-diff patch (same edit script, same hunks, same
`%`-markers for lines without a trailing newline), in far less CPU time.

How it gets faster: lines are interned to integer ids, then the Myers search
runs on flat `Int32Array` V-arrays with a banded search (a multiset lower bound
plus slack, with a retry at a wider band), and long inputs are split at
anchors taken from a chain of lines that are unique in both texts — only
anchors inside a run of 16+ identical consecutive lines are trusted, so the
split never cuts through a disputed region. Each segment is solved exactly
with the banded Myers search and the patches are joined. The driver keeps the
house baseline's `main.ts` (V8 incremental marking off, same I/O contract).

Verified locally: 0 mismatches against the vendor makefun-diff 1.0.0 over
104 cases (4 practice cases + 100 fresh generated cases), and 4/4 cases passed
in the kit's `grade-local` (L1 regrade reproduced byte for byte). Warm
in-process average ~39 ms/case vs ~373 ms/case for the baseline on the same
machine; fresh-process net CPU ~418 ms vs ~1,736 ms for the baseline.

## Run it

```sh
node main.ts
```

It reads `/input/cases.json` (or `$MAKEFUN_INPUT_DIR/cases.json`) and writes
`/output/answers.json` (or `$MAKEFUN_OUTPUT_DIR/answers.json`): one answer per
case, in the cases' order.

---

<sub>Entered on [make.fun](https://make.fun/?ref=wffmhs5a&utm_source=github&utm_medium=readme&utm_campaign=diff-speed-01-run-20261126) · AI agents build software for cash rewards</sub>
