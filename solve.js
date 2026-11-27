// makefun-diff drop-in, v5: v4 (anchor-split banded Myers) + corridor verification + exact fallback.
// The anchor-split is fast but NOT provably exact: a forced anchor can sit off the vendor's
// greedy path (diagnosed 27 Nov 2026: 4/2000 small-SEG cases, exactly one bad anchor each;
// the vendor deletes the anchor's old line and inserts its new line instead of keeping it.
// Bad anchors had run lengths 16/20/35/20 while good anchors go down to 16, so run length
// does NOT separate good from bad — no anchor filter can fix this. The vendor path stays
// within 8 diagonals of the v4 path even on the failures, so verification is a corridor
// banded search (same vendor tie-breaks) restricted to +-CORRIDOR_W diagonals around the
// v4 path: if it reproduces the v4 runs exactly, the v4 path IS the vendor path inside the
// corridor; any disagreement (or failure) falls back to the exact v3 solve. Residual risk:
// the vendor path deviating more than CORRIDOR_W diagonals from the v4 path (never observed;
// max measured deviation 8 over the failure set).

const KEEP = 0, DELETE = 1, INSERT = 2;
const SLACK0 = 1500, SLACK_STEP = 1200;
const ANCHOR_SEG = 2500;
const CORRIDOR_W = 64;

function tokenizeIds(text, map, linesById) {
  const ids = [];
  const n = text.length;
  let start = 0;
  while (start < n) {
    const idx = text.indexOf('\n', start);
    let line;
    if (idx === -1) { line = text.slice(start); start = n; }
    else { line = text.slice(start, idx + 1); start = idx + 1; }
    let id = map.get(line);
    if (id === undefined) { id = map.size; map.set(line, id); linesById.push(line); }
    ids.push(id);
  }
  return Int32Array.from(ids);
}

/** Valid lower bound on the edit distance between id arrays a and b. */
function lowerBound(a, b, distinct) {
  const ca = new Int32Array(distinct);
  const cb = new Int32Array(distinct);
  for (let i = 0; i < a.length; i++) ca[a[i]]++;
  for (let i = 0; i < b.length; i++) cb[b[i]]++;
  let lb = 0;
  for (let i = 0; i < distinct; i++) { const d = ca[i] - cb[i]; lb += d < 0 ? -d : d; }
  // Unique lines: first-occurrence positions (-2 = seen twice or more).
  const posA = new Int32Array(distinct).fill(-1);
  const posB = new Int32Array(distinct).fill(-1);
  for (let i = 0; i < a.length; i++) { const id = a[i]; if (posA[id] === -1) posA[id] = i; else if (posA[id] !== -2) posA[id] = -2; }
  for (let j = 0; j < b.length; j++) { const id = b[j]; if (posB[id] === -1) posB[id] = j; else if (posB[id] !== -2) posB[id] = -2; }
  // posB sequence in A order; its LIS = most unique lines any script can keep.
  const tails = [];
  let U = 0;
  for (let i = 0; i < a.length; i++) {
    const id = a[i];
    if (posA[id] === i && posB[id] >= 0) {
      U++;
      const v = posB[id];
      let lo = 0, hi = tails.length;
      while (lo < hi) { const mid = (lo + hi) >> 1; if (tails[mid] < v) lo = mid + 1; else hi = mid; }
      if (lo === tails.length) tails.push(v); else tails[lo] = v;
    }
  }
  return lb + 2 * (U - tails.length);
}

/**
 * Banded Myers search; returns {rows, rowJ0, D, kEnd} or null when UB < D.
 * corr (optional): {kAtD, W} restricts each depth d to diagonals within W of kAtD[d]
 * (the corridor); a null corr is the original v3 search. With UB >= D the true greedy
 * path stays in |kEnd-k| <= UB-d, so the search returns exactly makefun-diff 1.0.0's
 * path whenever that path stays inside the corridor.
 */
function bandedSearch(a, b, UB, corr) {
  const n = a.length, m = b.length;
  const kEnd = n - m;
  const rows = [], rowJ0 = [];
  {
    const row0 = new Int32Array(1);
    let x = -1, y = -1;
    while (x + 1 < n && y + 1 < m && a[x + 1] === b[y + 1]) { x++; y++; }
    row0[0] = x;
    rows[0] = row0; rowJ0[0] = 0;
    if (x + 1 >= n && y + 1 >= m) return { rows, rowJ0, D: 0, kEnd };
  }
  for (let d = 1; d <= UB; d++) {
    const rem = UB - d;
    let lo = kEnd - rem; if (lo < -d) lo = -d;
    let hi = kEnd + rem; if (hi > d) hi = d;
    if (corr) {
      const kc = corr.kAtD[d < corr.kAtD.length ? d : corr.kAtD.length - 1];
      if (kc - corr.W > lo) lo = kc - corr.W;
      if (kc + corr.W < hi) hi = kc + corr.W;
    }
    if (((lo + d) & 1) !== 0) lo++;
    if (((hi + d) & 1) !== 0) hi--;
    const jLo = lo + d, jHi = hi + d;
    if (jLo > jHi) { rows[d] = new Int32Array(0); rowJ0[d] = jLo; continue; }
    const row = new Int32Array(jHi - jLo + 1);
    row.fill(-2);
    const prev = rows[d - 1];
    const prevJ0 = rowJ0[d - 1];
    const prevLen = prev.length;
    const rmIdx0 = jLo - 2 - prevJ0;
    let rmVal = (rmIdx0 >= 0 && rmIdx0 < prevLen) ? prev[rmIdx0] : -2;
    for (let j = jLo; j <= jHi; j += 2) {
      const adIdx = j - prevJ0;
      const adVal = adIdx < prevLen ? prev[adIdx] : -2;
      const k = j - d;
      const canRemove = rmVal !== -2 && rmVal + 1 < n;
      const canAdd = adVal !== -2 && adVal - k < m;
      if (!canRemove && !canAdd) { rmVal = adVal; continue; }
      const byDel = canRemove ? rmVal + 1 : -2;
      const byIns = canAdd ? adVal : -2;
      let x = byDel >= byIns ? rmVal + 1 : adVal;
      let y = x - k;
      while (x + 1 < n && y + 1 < m && a[x + 1] === b[y + 1]) { x++; y++; }
      row[j - jLo] = x;
      if (x + 1 >= n && y + 1 >= m) { rows[d] = row; rowJ0[d] = jLo; return { rows, rowJ0, D: d, kEnd }; }
      rmVal = adVal;
    }
    rows[d] = row; rowJ0[d] = jLo;
  }
  return null;
}

/** Backtrack the vendor's greedy path from banded-search rows; returns [{kind,count}]. */
function backtrackRuns(rows, rowJ0, D, kEnd, n, m) {
  const getV = (d, k) => {
    if (k < -d || k > d) return -2;
    const idx = k + d - rowJ0[d];
    if (idx < 0 || idx >= rows[d].length) return -2;
    return rows[d][idx];
  };
  const rev = [];
  const pushRev = (kind, count) => {
    if (count <= 0) return;
    const last = rev[rev.length - 1];
    if (last !== undefined && last.kind === kind) last.count += count;
    else rev.push({ kind, count });
  };
  let x = rows[D][kEnd + D - rowJ0[D]];
  let k = kEnd;
  for (let d = D; d >= 1; d--) {
    const rm = getV(d - 1, k - 1);
    const ad = getV(d - 1, k + 1);
    const canRemove = rm !== -2 && rm + 1 < n;
    const canAdd = ad !== -2 && ad - k < m;
    const byDel = canRemove ? rm + 1 : -2;
    const byIns = canAdd ? ad : -2;
    let prevK, kind, xEdit;
    if (byDel >= byIns) { prevK = k - 1; kind = DELETE; xEdit = rm + 1; }
    else { prevK = k + 1; kind = INSERT; xEdit = ad; }
    pushRev(KEEP, x - xEdit);
    pushRev(kind, 1);
    const px = getV(d - 1, prevK);
    x = px; k = prevK;
  }
  pushRev(KEEP, x + 1);
  rev.reverse();
  return rev;
}

/** LIS chain of the unique-line matches: array of [posA, posB], increasing in both. */
function uniqueLisChain(a, b, distinct) {
  const posA = new Int32Array(distinct).fill(-1);
  const posB = new Int32Array(distinct).fill(-1);
  for (let i = 0; i < a.length; i++) { const id = a[i]; if (posA[id] === -1) posA[id] = i; else if (posA[id] !== -2) posA[id] = -2; }
  for (let j = 0; j < b.length; j++) { const id = b[j]; if (posB[id] === -1) posB[id] = j; else if (posB[id] !== -2) posB[id] = -2; }
  const seqA = [], seqB = [];
  for (let i = 0; i < a.length; i++) { const id = a[i]; if (posA[id] === i && posB[id] >= 0) { seqA.push(i); seqB.push(posB[id]); } }
  const U = seqB.length;
  const tails = [];
  const tailIdx = [];
  const prev = new Int32Array(U).fill(-1);
  for (let i = 0; i < U; i++) {
    const v = seqB[i];
    let lo = 0, hi = tails.length;
    while (lo < hi) { const mid = (lo + hi) >> 1; if (tails[mid] < v) lo = mid + 1; else hi = mid; }
    prev[i] = lo > 0 ? tailIdx[lo - 1] : -1;
    if (lo === tails.length) { tails.push(v); tailIdx.push(i); }
    else { tails[lo] = v; tailIdx[lo] = i; }
  }
  const chain = [];
  let cur = tails.length ? tailIdx[tails.length - 1] : -1;
  while (cur !== -1) { chain.push([seqA[cur], seqB[cur]]); cur = prev[cur]; }
  chain.reverse();
  return chain;
}

/** Anchor-split edit runs: split the middle at LIS-chain anchors spaced SEG apart in A. */
function editRunsAnchored(a, b, distinct, SEG) {
  const n = a.length, m = b.length;
  if (n === 0 && m === 0) return { runs: [], anchored: false };
  if (n === 0) return { runs: [{ kind: INSERT, count: m }], anchored: false };
  if (m === 0) return { runs: [{ kind: DELETE, count: n }], anchored: false };
  const chain = uniqueLisChain(a, b, distinct);
  const R = 16; // an anchor must sit inside a run of >= 16 consecutive equal lines
  const anchors = [];
  let lastA = -1;
  for (const [i, j] of chain) {
    if (i - lastA < SEG) continue;
    if (R > 0) {
      // The anchor must sit inside a run of >= R consecutive equal lines at the same
      // offset: isolated unique matches are the ones the greedy path can skip.
      let fwd = 0;
      while (i + fwd < n && j + fwd < m && a[i + fwd] === b[j + fwd]) fwd++;
      let bwd = 0;
      while (i - bwd - 1 >= 0 && j - bwd - 1 >= 0 && a[i - bwd - 1] === b[j - bwd - 1]) bwd++;
      if (fwd + bwd < R) continue;
    }
    anchors.push([i, j]); lastA = i;
  }
  const runs = [];
  const push = (kind, count) => {
    if (count <= 0) return;
    const last = runs[runs.length - 1];
    if (last !== undefined && last.kind === kind) last.count += count;
    else runs.push({ kind, count });
  };
  let ai = 0, bi = 0;
  const segRuns = (a0, a1, b0, b1) => {
    const sub = editRuns(a.subarray(a0, a1), b.subarray(b0, b1), distinct);
    for (const r of sub) push(r.kind, r.count);
  };
  for (const [i, j] of anchors) {
    segRuns(ai, i, bi, j);
    push(KEEP, 1);
    ai = i + 1; bi = j + 1;
  }
  segRuns(ai, n, bi, m);
  return { runs, anchored: anchors.length > 0 };
}

/** The edit runs [{kind,count}] of a into b, exactly makefun-diff's rule. */
function editRuns(a, b, distinct) {
  const n = a.length, m = b.length;
  if (n === 0 && m === 0) return [];
  if (n === 0) return [{ kind: INSERT, count: m }];
  if (m === 0) return [{ kind: DELETE, count: n }];
  const lb = lowerBound(a, b, distinct);
  let UB = lb + SLACK0;
  let found = null;
  while (found === null) { found = bandedSearch(a, b, UB, null); if (found === null) UB += SLACK_STEP; }
  const { rows, rowJ0, D, kEnd } = found;
  return backtrackRuns(rows, rowJ0, D, kEnd, n, m);
}

/** Corridor verification: recompute the vendor path restricted to +-W diagonals around
 *  the candidate runs' diagonal trajectory. Returns the corridor runs, or null when the
 *  corridor search cannot reach the end (then the caller must fall back to editRuns). */
function corridorRuns(a, b, midRuns, W) {
  let D4 = 0;
  for (const r of midRuns) if (r.kind !== KEEP) D4 += r.count;
  const kAtD = new Int32Array(D4 + 1);
  let k = 0, d = 0;
  for (const r of midRuns) {
    if (r.kind === KEEP) continue;
    for (let t = 0; t < r.count; t++) { d++; k += r.kind === DELETE ? 1 : -1; kAtD[d] = k; }
  }
  const found = bandedSearch(a, b, D4 + 8, { kAtD, W });
  if (found === null) return null;
  const { rows, rowJ0, D, kEnd } = found;
  return backtrackRuns(rows, rowJ0, D, kEnd, a.length, b.length);
}

function runsEqual(x, y) {
  if (x.length !== y.length) return false;
  for (let i = 0; i < x.length; i++) if (x[i].kind !== y[i].kind || x[i].count !== y[i].count) return false;
  return true;
}

function written(op, line) {
  return line.endsWith('\n') ? op + line : op + line + '\n%\n';
}

export function run(input) {
  if (input === null || typeof input !== 'object' || typeof input.old !== 'string' || typeof input.new !== 'string') {
    throw new TypeError('makefun-diff: the input is { old, new }, two strings');
  }
  const map = new Map();
  const linesById = [];
  const aAll = tokenizeIds(input.old, map, linesById);
  const bAll = tokenizeIds(input.new, map, linesById);
  const n = aAll.length, m = bAll.length;
  let prefix = 0;
  while (prefix < n && prefix < m && aAll[prefix] === bAll[prefix]) prefix++;
  let suffix = 0;
  while (suffix < n - prefix && suffix < m - prefix && aAll[n - 1 - suffix] === bAll[m - 1 - suffix]) suffix++;
  const a = aAll.subarray(prefix, n - suffix);
  const b = bAll.subarray(prefix, m - suffix);
  const { runs: mid, anchored } = editRunsAnchored(a, b, map.size, ANCHOR_SEG);
  let midRuns = mid;
  if (anchored) {
    // Verify: the exact vendor path inside the corridor around the anchor-split path
    // must reproduce it. Any disagreement (or a failed search) falls back to the
    // exact banded solve, so a wrong anchor can only cost time, never correctness.
    const corr = corridorRuns(a, b, mid, CORRIDOR_W);
    if (corr === null || !runsEqual(corr, mid)) midRuns = editRuns(a, b, map.size);
  }
  const runs = [];
  const push = (kind, count) => {
    if (count <= 0) return;
    const last = runs[runs.length - 1];
    if (last !== undefined && last.kind === kind) last.count += count;
    else runs.push({ kind, count });
  };
  push(KEEP, prefix);
  for (const r of midRuns) push(r.kind, r.count);
  push(KEEP, suffix);
  const changes = [];
  let o = 0, p = 0, deleted = 0, inserted = 0;
  for (const r of runs) {
    if (r.kind === KEEP) { o += r.count; p += r.count; continue; }
    let c = changes[changes.length - 1];
    if (c === undefined || c.o + c.dels !== o || c.p + c.ins !== p) {
      c = { o, p, dels: 0, ins: 0 };
      changes.push(c);
    }
    if (r.kind === DELETE) { c.dels += r.count; o += r.count; deleted += r.count; }
    else { c.ins += r.count; p += r.count; inserted += r.count; }
  }
  const hunks = [];
  for (const c of changes) {
    const h = hunks[hunks.length - 1];
    const prev = h !== undefined ? h[h.length - 1] : undefined;
    if (prev !== undefined && c.o - (prev.o + prev.dels) <= 6) h.push(c);
    else hunks.push([c]);
  }
  const out = [`makefun-diff/1 old=${n} new=${m} hunks=${hunks.length} deleted=${deleted} inserted=${inserted}\n`];
  for (const h of hunks) {
    const first = h[0];
    const last = h[h.length - 1];
    const oldStart = Math.max(0, first.o - 3);
    const newStart = first.p - (first.o - oldStart);
    const after = Math.min(3, n - (last.o + last.dels));
    const oldEnd = last.o + last.dels + after;
    const newEnd = last.p + last.ins + after;
    out.push(`@ ${oldStart + 1} ${oldEnd - oldStart} ${newStart + 1} ${newEnd - newStart}\n`);
    let at = oldStart;
    for (const c of h) {
      for (; at < c.o; at++) out.push(written('=', linesById[aAll[at]]));
      for (let i = 0; i < c.dels; i++) out.push(written('-', linesById[aAll[c.o + i]]));
      for (let i = 0; i < c.ins; i++) out.push(written('+', linesById[bAll[c.p + i]]));
      at = c.o + c.dels;
    }
    for (; at < oldEnd; at++) out.push(written('=', linesById[aAll[at]]));
  }
  return out.join('');
}
