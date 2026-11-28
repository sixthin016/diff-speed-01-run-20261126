// diff-speed v10: NATIVE (C++ / N-API) port of the v8 algorithm.
// Transliterated 1:1 from v8 solve.ts (AssemblyScript/WASM): same tie-breaks,
// same band/corridor rules, same patch construction, so the output must be
// byte-identical to makefun-diff 1.0.0 whenever v8 is.
//
// Differences from v8 (all in the I/O shell, NOT the algorithm):
//  - Works on UTF-8 bytes (the raw JSON file) instead of UTF-16 code units.
//    Line equality, '\n' detection and the bare-line check are identical on
//    UTF-8 bytes, and the JSON output is valid UTF-8 for the same string, so
//    the compared answers are the same strings. (The generator's alphabet is
//    pure ASCII; a general UTF-8 unescaper/escaper is used anyway.)
//  - Custom driver: raw JSON scan + unescape (no JSON.parse), direct JSON
//    output build (no JSON.stringify), one native call for the whole file.
//  - No WASM compile, no JIT tier-up: native code runs at full speed on the
//    first case. AVX2 used for byte scans with a CPUID-guarded scalar
//    fallback, so the addon also runs on a machine without AVX2.
//
// Each case is still answered alone (fresh interning state per solve() call,
// no caching across cases), exactly as the house driver does.

#include <node_api.h>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <vector>
#include <algorithm>


#if defined(__x86_64__) || defined(_M_X64)
#include <cpuid.h>
#if defined(__AVX2__)
#include <immintrin.h>
#endif
#endif

// ---------------------------------------------------------------------------
// Constants (same as v8)
// ---------------------------------------------------------------------------
static const int32_t KEEP = 0;
static const int32_t DELETE = 1;
static const int32_t INSERT = 2;
static const int32_t SLACK0 = 1500;
static const int32_t SLACK_STEP = 1200;
static const int32_t ANCHOR_SEG = 110;
static const int32_t CORRIDOR_W = 64;
static const int32_t HT_CAP = 65536;

// ---------------------------------------------------------------------------
// CPU feature detection (AVX2, runtime — the addon must not crash without it)
// ---------------------------------------------------------------------------
static bool g_haveAvx2 = false;
static void detectCpu() {
#if defined(__x86_64__) && defined(__AVX2__)
  unsigned int eax, ebx, ecx, edx;
  if (__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx)) {
    // AVX2 bit (ebx bit 5) + OSXSAVE/XGETBV check for ymm state
    if (ebx & (1u << 5)) {
      unsigned int a2, b2, c2, d2;
      __get_cpuid(1, &a2, &b2, &c2, &d2);
      if (c2 & (1u << 27)) { // OSXSAVE
        uint32_t lo, hi;
        __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        if ((lo & 0x6) == 0x6) g_haveAvx2 = true;
      }
    }
  }
#endif
}

// ---------------------------------------------------------------------------
// Grow-only vector helper (mirrors AS ensureCap: double + 16)
// ---------------------------------------------------------------------------
static int32_t* ensureVec(std::vector<int32_t>& v, int32_t need) {
  if (need > (int32_t)v.size()) {
    int32_t nc = (int32_t)v.size() * 2 + 16;
    while (nc < need) nc *= 2;
    v.resize(nc);
  }
  return v.data();
}
static uint8_t* ensureBytes(std::vector<uint8_t>& v, size_t need) {
  if (need > v.size()) {
    size_t nc = v.size() * 2 + 16;
    while (nc < need) nc *= 2;
    v.resize(nc);
  }
  return v.data();
}

// ---------------------------------------------------------------------------
// AVX2 / scalar byte search: find the first occurrence of byte `c` in
// [p, end). Returns end if not found.
// ---------------------------------------------------------------------------
static const uint8_t* findByteAvx2(const uint8_t* p, const uint8_t* end, uint8_t c) {
#if defined(__AVX2__)
  __m256i splat = _mm256_set1_epi8((char)c);
  const uint8_t* cur = p;
  while (cur + 32 <= end) {
    __m256i v = _mm256_loadu_si256((const __m256i*)cur);
    uint32_t m = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, splat));
    if (m) return cur + __builtin_ctz(m);
    cur += 32;
  }
  while (cur < end) { if (*cur == c) return cur; cur++; }
  return end;
#else
  (void)p; (void)end; (void)c; return end;
#endif
}
static const uint8_t* findByteScalar(const uint8_t* p, const uint8_t* end, uint8_t c) {
  const uint8_t* cur = p;
  while (cur < end) { if (*cur == c) return cur; cur++; }
  return end;
}
static inline const uint8_t* findByte(const uint8_t* p, const uint8_t* end, uint8_t c) {
  return g_haveAvx2 ? findByteAvx2(p, end, c) : findByteScalar(p, end, c);
}

// Find first byte in the set {c1,c2,c3,c4} (AVX2) or scalar fallback.
static const uint8_t* findByte4Avx2(const uint8_t* p, const uint8_t* end,
                                    uint8_t c1, uint8_t c2, uint8_t c3, uint8_t c4) {
#if defined(__AVX2__)
  __m256i s1 = _mm256_set1_epi8((char)c1);
  __m256i s2 = _mm256_set1_epi8((char)c2);
  __m256i s3 = _mm256_set1_epi8((char)c3);
  __m256i s4 = _mm256_set1_epi8((char)c4);
  const uint8_t* cur = p;
  while (cur + 32 <= end) {
    __m256i v = _mm256_loadu_si256((const __m256i*)cur);
    __m256i m = _mm256_or_si256(_mm256_or_si256(_mm256_cmpeq_epi8(v, s1), _mm256_cmpeq_epi8(v, s2)),
                                _mm256_or_si256(_mm256_cmpeq_epi8(v, s3), _mm256_cmpeq_epi8(v, s4)));
    uint32_t mask = (uint32_t)_mm256_movemask_epi8(m);
    if (mask) return cur + __builtin_ctz(mask);
    cur += 32;
  }
  while (cur < end) {
    uint8_t b = *cur;
    if (b == c1 || b == c2 || b == c3 || b == c4) return cur;
    cur++;
  }
  return end;
#else
  (void)p; (void)end; (void)c1; (void)c2; (void)c3; (void)c4; return end;
#endif
}
static const uint8_t* findByte4Scalar(const uint8_t* p, const uint8_t* end,
                                      uint8_t c1, uint8_t c2, uint8_t c3, uint8_t c4) {
  const uint8_t* cur = p;
  while (cur < end) {
    uint8_t b = *cur;
    if (b == c1 || b == c2 || b == c3 || b == c4) return cur;
    cur++;
  }
  return end;
}
static inline const uint8_t* findByte4(const uint8_t* p, const uint8_t* end,
                                       uint8_t c1, uint8_t c2, uint8_t c3, uint8_t c4) {
  return g_haveAvx2 ? findByte4Avx2(p, end, c1, c2, c3, c4)
                    : findByte4Scalar(p, end, c1, c2, c3, c4);
}

// memmem for a short literal (used to locate the "old"/"new" keys).
static const uint8_t* findLiteral(const uint8_t* p, const uint8_t* end,
                                  const char* lit, size_t litLen) {
  if (litLen == 0 || (size_t)(end - p) < litLen) return end;
  const uint8_t* cur = p;
  const uint8_t first = (uint8_t)lit[0];
  while (cur + litLen <= end) {
    cur = findByte(cur, end - litLen + 1, first);
    if (cur + litLen > end) return end;
    if (memcmp(cur, lit, litLen) == 0) return cur;
    cur++;
  }
  return end;
}

// ---------------------------------------------------------------------------
// Module state (mirrors v8 solve.ts globals). Single-threaded: one solve at
// a time; buffers are reused across calls (grow-only).
// ---------------------------------------------------------------------------
static int32_t inOldLen = 0;
static int32_t inNewLen = 0;

static std::vector<int32_t> htV;          // 4 * HT_CAP, slot = [hash,start,len,id]
static int32_t* htBase = nullptr;
static std::vector<const uint8_t*> ltPtrV; // line start (byte pointer into old/new)
static std::vector<int32_t> ltLenV;        // line length in bytes
static int32_t ltCap = 131072;
static int32_t idCount = 0;

static std::vector<uint8_t> outBufV;       // patch output (UTF-8 bytes)
static int32_t outLen = 0;

static std::vector<int32_t> rowsV;
static int32_t* rowsBase = nullptr;
static int32_t rowsCap = 1 << 20;
static int32_t rowsUsed = 0;
static std::vector<int32_t> rowOffArrV, rowLenArrV, bsRowJ0V;
static int32_t bsD = 0;
static bool bsFound = false;
static int32_t* corrKAtD = nullptr;
static int32_t corrW = 0;
static bool useCorr = false;

static std::vector<int32_t> lbCaV, lbCbV, lbPosAV, lbPosBV, lbTailsV;
static int32_t lbCap = 0;

static std::vector<int32_t> lcPosAV, lcPosBV, lcSeqAV, lcSeqBV, lcTailsV, lcTailIdxV, lcPrevV;
static int32_t lcCap = 0;
static int32_t lcCapA = 0;

static std::vector<int32_t> btKindV, btCountV;
static int32_t btLen = 0;
static std::vector<int32_t> revBufKV, revBufCV;
static int32_t* revKind = nullptr;
static int32_t* revCount = nullptr;
static int32_t revLen = 0;
static std::vector<int32_t> erKindV, erCountV;
static int32_t erLen = 0;
static std::vector<int32_t> arKindV, arCountV;
static int32_t arLen = 0;
static bool arAnchored = false;
static std::vector<int32_t> crKindV, crCountV;
static int32_t crLen = 0;
static bool crFound = false;
static std::vector<int32_t> chainBufAV, chainBufBV;
static int32_t* chainA = nullptr;
static int32_t* chainB = nullptr;
static int32_t chainLen = 0;

static std::vector<int32_t> idsBufAV, idsBufBV;
static std::vector<int32_t> corrBufV;
static std::vector<int32_t> fBufKV, fBufCV;
static std::vector<int32_t> chBufOV, chBufPV, chBufDV, chBufIV;
static std::vector<int32_t> hBufV;
static std::vector<int32_t> fKindV, fCountV;
static int32_t fLen = 0;
static std::vector<int32_t> chOV, chPV, chDelsV, chInsV;
static int32_t chLen = 0;
static std::vector<int32_t> hStartV;
static int32_t hLen = 0;

static void initState() {
  if (!htBase) {
    htV.assign(4 * HT_CAP, -1);
    htBase = htV.data();
    ltPtrV.assign(ltCap, nullptr);
    ltLenV.assign(ltCap, 0);
    outBufV.assign(1 << 20, 0);
    rowsV.assign(1 << 20, 0);
    rowsBase = rowsV.data();
    rowsCap = 1 << 20;
  }
}

// ---------------------------------------------------------------------------
// Output buffer (UTF-8 bytes; mirrors AS outBuf of UTF-16 units)
// ---------------------------------------------------------------------------
static void ensureOut(int32_t extra) {
  if (outLen + extra > (int32_t)outBufV.size()) {
    int32_t nc = (int32_t)outBufV.size() * 2;
    while (outLen + extra > nc) nc *= 2;
    outBufV.resize(nc);
  }
}
static inline void outByte(uint8_t c) {
  ensureOut(1);
  outBufV[outLen++] = c;
}
static void outAscii(const char* s, int32_t n) {
  ensureOut(n);
  memcpy(outBufV.data() + outLen, s, (size_t)n);
  outLen += n;
}
static void outAsciiStr(const char* s) { outAscii(s, (int32_t)strlen(s)); }
static void outInt(int32_t n) {
  if (n == 0) { outByte('0'); return; }
  char tmp[12];
  int32_t t = 0;
  int32_t v = n;
  while (v > 0) { tmp[t++] = (char)('0' + (v % 10)); v /= 10; }
  ensureOut(t);
  while (t > 0) outBufV[outLen++] = (uint8_t)tmp[--t];
}
// Append one written line: op + line bytes, plus "\n%\n" when the line has no
// trailing newline. No capacity check: buildPatch pre-grows the buffer.
static void outWritten(int32_t op, const uint8_t* ptr, int32_t len) {
  uint8_t* base = outBufV.data();
  base[outLen++] = (uint8_t)op;
  if (len > 0) {
    memcpy(base + outLen, ptr, (size_t)len);
    outLen += len;
    if (ptr[len - 1] != 10) {
      base[outLen++] = 10;
      base[outLen++] = 37; // '%'
      base[outLen++] = 10;
    }
  } else {
    base[outLen++] = 10;
    base[outLen++] = 37;
    base[outLen++] = 10;
  }
}

// ---------------------------------------------------------------------------
// Tokenization / interning
// ---------------------------------------------------------------------------
static int32_t lineHash(const uint8_t* ptr, int32_t start, int32_t len) {
  // v7c: XOR-fold over u64 chunks + splitmix finalizer. Pure function of the
  // line bytes; collisions resolved by memcmp in intern().
  uint64_t h = 0;
  const uint8_t* base = ptr + start;
  int32_t i = 0;
  for (; i + 8 <= len; i += 8) {
    uint64_t w;
    memcpy(&w, base + i, 8);
    h ^= w;
  }
  for (; i < len; i++) {
    h ^= (uint64_t)base[i] << ((i & 7) * 8);
  }
  h ^= (uint64_t)(uint32_t)len;
  h ^= h >> 30; h *= 0xbf58476d1ce4e5b9ULL; h ^= h >> 27;
  h *= 0x94d049bb133111ebULL; h ^= h >> 31;
  return (int32_t)(h ^ (h >> 32));
}

static void ensureLineCap() {
  if (idCount < ltCap) return;
  int32_t nc = ltCap * 2;
  ltPtrV.resize(nc, nullptr);
  ltLenV.resize(nc, 0);
  ltCap = nc;
}

// Intern the line [start, start+len) of the text at ptr; returns its id.
static int32_t intern(const uint8_t* ptr, int32_t start, int32_t len) {
  int32_t h = lineHash(ptr, start, len);
  const int32_t mask = HT_CAP - 1;
  int32_t idx = (int32_t)((uint32_t)h & (uint32_t)mask);
  const uint8_t* base = ptr + start;
  for (;;) {
    int32_t s = idx * 4;
    int32_t id = htBase[s + 3];
    if (id == -1) {
      ensureLineCap();
      int32_t nid = idCount++;
      htBase[s + 0] = h;
      htBase[s + 1] = start;
      htBase[s + 2] = len;
      htBase[s + 3] = nid;
      ltPtrV[nid] = base;
      ltLenV[nid] = len;
      return nid;
    }
    if (htBase[s + 0] == h && htBase[s + 2] == len) {
      if (memcmp(ltPtrV[id], base, (size_t)len) == 0) return id;
    }
    idx = (idx + 1) & mask;
  }
}

// Tokenize the text at ptr (len bytes) into line ids.
// Returns the number of lines; ids are written into idsOut (reused buffer).
// Single pass: AVX2 scan for '\n', u64-chunk hashing per line,
// open-addressing interning. (AS scanned UTF-16 units with an even-offset
// guard; on UTF-8 bytes 0x0A is always a real newline.)
static int32_t tokenize(const uint8_t* ptr, int32_t len, int32_t sel, int32_t** idsOut) {
  int32_t cap = len / 16 + 64;
  std::vector<int32_t>& idsV = (sel == 0) ? idsBufAV : idsBufBV;
  if (cap > (int32_t)idsV.size()) idsV.resize(cap);
  int32_t* ids = idsV.data();
  int32_t n = 0;
  int32_t start = 0;
  const uint8_t* end = ptr + len;
  const uint8_t* cur = ptr;
  // AVX2 scan for '\n' (0x0A).
  while (cur + 32 <= end) {
    const uint8_t* nl = g_haveAvx2 ? findByteAvx2(cur, end, 10) : findByteScalar(cur, end, 10);
    if (nl == end) { cur = end; break; }
    int32_t upos = (int32_t)(nl - ptr);
    if (n >= cap) {
      int32_t nc = cap * 2;
      std::vector<int32_t> ni(nc);
      memcpy(ni.data(), ids, (size_t)n * 4);
      idsV.swap(ni);
      ids = idsV.data();
      cap = nc;
    }
    ids[n++] = intern(ptr, start, upos + 1 - start);
    start = upos + 1;
    cur = nl + 1;
  }
  // Tail: byte by byte (covers the last partial chunk and the final line).
  while (start < len) {
    int32_t idx = start;
    const uint8_t* nl = findByte(ptr + idx, end, 10);
    int32_t e = (nl == end) ? len : (int32_t)(nl - ptr) + 1;
    if (n >= cap) {
      int32_t nc = cap * 2;
      std::vector<int32_t> ni(nc);
      memcpy(ni.data(), ids, (size_t)n * 4);
      idsV.swap(ni);
      ids = idsV.data();
      cap = nc;
    }
    ids[n++] = intern(ptr, start, e - start);
    start = e;
  }
  *idsOut = ids;
  return n;
}

// ---------------------------------------------------------------------------
// Lower bound (multiset + LIS of unique lines)
// ---------------------------------------------------------------------------
static void ensureLbCap(int32_t distinct, int32_t aLen) {
  if (distinct > lbCap) {
    int32_t nc = distinct * 2 + 16;
    lbCaV.assign(nc, 0);
    lbCbV.assign(nc, 0);
    lbPosAV.assign(nc, 0);
    lbPosBV.assign(nc, 0);
    lbCap = nc;
  }
  if (aLen + 1 > (int32_t)lbTailsV.size()) lbTailsV.assign(aLen + 1, 0);
}

static int32_t lowerBound(int32_t* a, int32_t aOff, int32_t aLen,
                          int32_t* b, int32_t bOff, int32_t bLen, int32_t distinct) {
  ensureLbCap(distinct, aLen);
  int32_t* ca = lbCaV.data();
  int32_t* cb = lbCbV.data();
  int32_t* pa = lbPosAV.data();
  int32_t* pb = lbPosBV.data();
  memset(ca, 0, (size_t)distinct * 4);
  memset(cb, 0, (size_t)distinct * 4);
  for (int32_t i = 0; i < distinct; i++) { pa[i] = -1; pb[i] = -1; }
  for (int32_t i = 0; i < aLen; i++) {
    int32_t id = a[aOff + i];
    ca[id]++;
  }
  for (int32_t j = 0; j < bLen; j++) {
    int32_t id = b[bOff + j];
    cb[id]++;
  }
  int32_t lb = 0;
  for (int32_t i = 0; i < distinct; i++) {
    int32_t d = ca[i] - cb[i];
    lb += d < 0 ? -d : d;
  }
  for (int32_t i = 0; i < aLen; i++) {
    int32_t id = a[aOff + i];
    int32_t p = pa[id];
    if (p == -1) pa[id] = i;
    else if (p != -2) pa[id] = -2;
  }
  for (int32_t j = 0; j < bLen; j++) {
    int32_t id = b[bOff + j];
    int32_t p = pb[id];
    if (p == -1) pb[id] = j;
    else if (p != -2) pb[id] = -2;
  }
  int32_t* t = lbTailsV.data();
  int32_t tLen = 0;
  int32_t U = 0;
  for (int32_t i = 0; i < aLen; i++) {
    int32_t id = a[aOff + i];
    if (pa[id] == i) {
      int32_t pbv = pb[id];
      if (pbv >= 0) {
        U++;
        int32_t v = pbv;
        int32_t lo = 0, hi = tLen;
        while (lo < hi) { int32_t mid = (lo + hi) >> 1; if (t[mid] < v) lo = mid + 1; else hi = mid; }
        if (lo == tLen) { t[tLen++] = v; } else { t[lo] = v; }
      }
    }
  }
  return lb + 2 * (U - tLen);
}

static int32_t corrKAtDLen = 0;

// ---------------------------------------------------------------------------
// Banded Myers search (v3, exact when UB >= D) — flat rows buffer
// ---------------------------------------------------------------------------
static void ensureRows(int32_t additional) {
  if (rowsUsed + additional <= rowsCap) return;
  int32_t nc = rowsCap * 2;
  while (rowsUsed + additional > nc) nc *= 2;
  rowsV.resize(nc);
  rowsBase = rowsV.data();
  rowsCap = nc;
}

static void bandedSearch(int32_t* a, int32_t aOff, int32_t aLen,
                         int32_t* b, int32_t bOff, int32_t bLen, int32_t UB) {
  int32_t n = aLen, m = bLen;
  int32_t kEnd = n - m;
  if (UB + 1 > (int32_t)rowOffArrV.size()) {
    rowOffArrV.resize(UB + 1);
    rowLenArrV.resize(UB + 1);
    bsRowJ0V.resize(UB + 1);
  }
  rowsUsed = 0;
  bsFound = false;
  bsD = 0;
  {
    ensureRows(1);
    int32_t x = -1, y = -1;
    while (x + 1 < n && y + 1 < m && a[aOff + x + 1] == b[bOff + y + 1]) { x++; y++; }
    rowsBase[0] = x;
    rowOffArrV[0] = 0;
    rowLenArrV[0] = 1;
    bsRowJ0V[0] = 0;
    rowsUsed = 1;
    if (x + 1 >= n && y + 1 >= m) { bsD = 0; bsFound = true; return; }
  }
  for (int32_t d = 1; d <= UB; d++) {
    int32_t rem = UB - d;
    int32_t lo = kEnd - rem; if (lo < -d) lo = -d;
    int32_t hi = kEnd + rem; if (hi > d) hi = d;
    if (useCorr) {
      int32_t ki = d < corrKAtDLen ? d : corrKAtDLen - 1;
      int32_t kc = corrKAtD[ki];
      if (kc - corrW > lo) lo = kc - corrW;
      if (kc + corrW < hi) hi = kc + corrW;
    }
    if (((lo + d) & 1) != 0) lo++;
    if (((hi + d) & 1) != 0) hi--;
    int32_t jLo = lo + d, jHi = hi + d;
    int32_t width = jHi >= jLo ? jHi - jLo + 1 : 0;
    ensureRows(width);
    int32_t rowOff = rowsUsed;
    rowOffArrV[d] = rowOff;
    rowLenArrV[d] = width;
    bsRowJ0V[d] = jLo;
    int32_t* rowBase = rowsBase + rowOff;
    rowsUsed += width;
    if (jLo > jHi) continue;
    int32_t prevOff = rowOffArrV[d - 1];
    int32_t prevJ0 = bsRowJ0V[d - 1];
    int32_t prevLen = rowLenArrV[d - 1];
    int32_t* prevBase = rowsBase + prevOff;
    int32_t rmIdx0 = jLo - 2 - prevJ0;
    int32_t rmVal = (rmIdx0 >= 0 && rmIdx0 < prevLen) ? prevBase[rmIdx0] : -2;
    for (int32_t j = jLo; j <= jHi; j += 2) {
      int32_t adIdx = j - prevJ0;
      int32_t adVal = (adIdx >= 0 && adIdx < prevLen) ? prevBase[adIdx] : -2;
      int32_t k = j - d;
      bool canRemove = rmVal != -2 && rmVal + 1 < n;
      bool canAdd = adVal != -2 && adVal - k < m;
      if (!canRemove && !canAdd) { rowBase[j - jLo] = -2; rmVal = adVal; continue; }
      int32_t byDel = canRemove ? rmVal + 1 : -2;
      int32_t byIns = canAdd ? adVal : -2;
      int32_t x = byDel >= byIns ? rmVal + 1 : adVal;
      int32_t y = x - k;
      while (x + 1 < n && y + 1 < m && a[aOff + x + 1] == b[bOff + y + 1]) { x++; y++; }
      rowBase[j - jLo] = x;
      if (x + 1 >= n && y + 1 >= m) {
        bsD = d;
        bsFound = true;
        return;
      }
      rmVal = adVal;
    }
  }
}

static int32_t getV(int32_t d, int32_t k) {
  if (k < -d || k > d) return -2;
  int32_t idx = k + d - bsRowJ0V[d];
  if (idx < 0 || idx >= rowLenArrV[d]) return -2;
  return rowsBase[rowOffArrV[d] + idx];
}

static void pushRev(int32_t kind, int32_t count) {
  if (count <= 0) return;
  if (revLen >= (int32_t)revBufKV.size()) {
    int32_t nc = (int32_t)revBufKV.size() * 2 + 16;
    revBufKV.resize(nc);
    revBufCV.resize(nc);
    revKind = revBufKV.data();
    revCount = revBufCV.data();
  }
  if (revLen > 0 && revKind[revLen - 1] == kind) { revCount[revLen - 1] += count; }
  else { revKind[revLen] = kind; revCount[revLen] = count; revLen++; }
}

// Backtrack the vendor's greedy path; writes runs into btKind/btCount.
static void backtrackRuns(int32_t n, int32_t m) {
  int32_t D = bsD;
  int32_t kEnd = n - m;
  revKind = ensureVec(revBufKV, D * 2 + 16);
  revCount = ensureVec(revBufCV, D * 2 + 16);
  revLen = 0;
  int32_t x = rowsBase[rowOffArrV[D] + (kEnd + D - bsRowJ0V[D])];
  int32_t k = kEnd;
  for (int32_t d = D; d >= 1; d--) {
    int32_t rm = getV(d - 1, k - 1);
    int32_t ad = getV(d - 1, k + 1);
    bool canRemove = rm != -2 && rm + 1 < n;
    bool canAdd = ad != -2 && ad - k < m;
    int32_t byDel = canRemove ? rm + 1 : -2;
    int32_t byIns = canAdd ? ad : -2;
    int32_t prevK, kind, xEdit;
    if (byDel >= byIns) { prevK = k - 1; kind = DELETE; xEdit = rm + 1; }
    else { prevK = k + 1; kind = INSERT; xEdit = ad; }
    pushRev(KEEP, x - xEdit);
    pushRev(kind, 1);
    int32_t px = getV(d - 1, prevK);
    x = px; k = prevK;
  }
  pushRev(KEEP, x + 1);
  btKindV.assign(revLen, 0);
  btCountV.assign(revLen, 0);
  btLen = revLen;
  for (int32_t i = 0; i < revLen; i++) {
    btKindV[i] = revKind[revLen - 1 - i];
    btCountV[i] = revCount[revLen - 1 - i];
  }
}

// ---------------------------------------------------------------------------
// Exact edit runs (v3)
// ---------------------------------------------------------------------------
static void editRuns(int32_t* a, int32_t aOff, int32_t aLen,
                     int32_t* b, int32_t bOff, int32_t bLen,
                     int32_t distinct, bool useLB) {
  int32_t n = aLen, m = bLen;
  if (n == 0 && m == 0) { erKindV.clear(); erCountV.clear(); erLen = 0; return; }
  if (n == 0) { erKindV.assign(1, INSERT); erCountV.assign(1, m); erLen = 1; return; }
  if (m == 0) { erKindV.assign(1, DELETE); erCountV.assign(1, n); erLen = 1; return; }
  int32_t lb = useLB ? lowerBound(a, aOff, aLen, b, bOff, bLen, distinct) : 0;
  int32_t UB = useLB ? lb + SLACK0 : n + m;
  useCorr = false;
  for (;;) {
    bandedSearch(a, aOff, aLen, b, bOff, bLen, UB);
    if (bsFound) break;
    UB += SLACK_STEP;
  }
  backtrackRuns(n, m);
  erKindV = btKindV;
  erCountV = btCountV;
  erLen = btLen;
}

// ---------------------------------------------------------------------------
// LIS chain of unique-line matches
// ---------------------------------------------------------------------------
static void ensureLcCap(int32_t distinct, int32_t aLen) {
  if (distinct > lcCap) {
    int32_t nc = distinct * 2 + 16;
    lcPosAV.assign(nc, 0);
    lcPosBV.assign(nc, 0);
    lcCap = nc;
  }
  if (aLen + 1 > lcCapA) {
    int32_t nc = aLen + 1;
    lcSeqAV.assign(nc, 0);
    lcSeqBV.assign(nc, 0);
    lcTailsV.assign(nc, 0);
    lcTailIdxV.assign(nc, 0);
    lcPrevV.assign(nc, 0);
    lcCapA = nc;
  }
}

static void uniqueLisChain(int32_t* a, int32_t aOff, int32_t aLen,
                           int32_t* b, int32_t bOff, int32_t bLen, int32_t distinct) {
  ensureLcCap(distinct, aLen);
  int32_t* pa = lcPosAV.data();
  int32_t* pb = lcPosBV.data();
  for (int32_t i = 0; i < distinct; i++) { pa[i] = -1; pb[i] = -1; }
  for (int32_t i = 0; i < aLen; i++) {
    int32_t id = a[aOff + i];
    int32_t p = pa[id];
    if (p == -1) pa[id] = i;
    else if (p != -2) pa[id] = -2;
  }
  for (int32_t j = 0; j < bLen; j++) {
    int32_t id = b[bOff + j];
    int32_t p = pb[id];
    if (p == -1) pb[id] = j;
    else if (p != -2) pb[id] = -2;
  }
  int32_t* sa = lcSeqAV.data();
  int32_t* sb = lcSeqBV.data();
  int32_t U = 0;
  for (int32_t i = 0; i < aLen; i++) {
    int32_t id = a[aOff + i];
    if (pa[id] == i) {
      int32_t pbv = pb[id];
      if (pbv >= 0) { sa[U] = i; sb[U] = pbv; U++; }
    }
  }
  int32_t* t = lcTailsV.data();
  int32_t* ti = lcTailIdxV.data();
  int32_t* pv = lcPrevV.data();
  int32_t tLen = 0;
  for (int32_t i = 0; i < U; i++) {
    int32_t v = sb[i];
    int32_t lo = 0, hi = tLen;
    while (lo < hi) { int32_t mid = (lo + hi) >> 1; if (t[mid] < v) lo = mid + 1; else hi = mid; }
    pv[i] = lo > 0 ? ti[lo - 1] : -1;
    if (lo == tLen) { t[tLen] = v; ti[tLen] = i; tLen++; }
    else { t[lo] = v; ti[lo] = i; }
  }
  chainA = ensureVec(chainBufAV, tLen);
  chainB = ensureVec(chainBufBV, tLen);
  chainLen = tLen;
  int32_t cur = tLen > 0 ? ti[tLen - 1] : -1;
  int32_t w = tLen - 1;
  while (cur != -1) {
    chainA[w] = sa[cur];
    chainB[w] = sb[cur];
    w--;
    cur = pv[cur];
  }
}

// ---------------------------------------------------------------------------
// Anchor-split edit runs (v4) + corridor verification (v5)
// ---------------------------------------------------------------------------
static void arPush(int32_t kind, int32_t count) {
  if (count <= 0) return;
  if (arLen >= (int32_t)arKindV.size()) {
    int32_t nc = (int32_t)arKindV.size() * 2 + 16;
    arKindV.resize(nc);
    arCountV.resize(nc);
  }
  if (arLen > 0 && arKindV[arLen - 1] == kind) { arCountV[arLen - 1] += count; }
  else { arKindV[arLen] = kind; arCountV[arLen] = count; arLen++; }
}

static void editRunsAnchored(int32_t* a, int32_t aOff, int32_t aLen,
                             int32_t* b, int32_t bOff, int32_t bLen, int32_t distinct) {
  int32_t n = aLen, m = bLen;
  arKindV.assign(n + m + 16, 0);
  arCountV.assign(n + m + 16, 0);
  arLen = 0;
  arAnchored = false;
  if (n == 0 && m == 0) return;
  if (n == 0) { arPush(INSERT, m); return; }
  if (m == 0) { arPush(DELETE, n); return; }
  uniqueLisChain(a, aOff, aLen, b, bOff, bLen, distinct);
  const int32_t R = 16;
  int32_t ai = 0, bi = 0;
  int32_t lastA = -1;
  for (int32_t ci = 0; ci < chainLen; ci++) {
    int32_t i = chainA[ci], j = chainB[ci];
    if (i - lastA < ANCHOR_SEG) continue;
    int32_t fwd = 0;
    while (i + fwd < n && j + fwd < m && a[aOff + i + fwd] == b[bOff + j + fwd]) fwd++;
    int32_t bwd = 0;
    while (i - bwd - 1 >= 0 && j - bwd - 1 >= 0 &&
           a[aOff + i - bwd - 1] == b[bOff + j - bwd - 1]) bwd++;
    if (fwd + bwd < R) continue;
    editRuns(a, aOff + ai, i - ai, b, bOff + bi, j - bi, distinct, false);
    for (int32_t r = 0; r < erLen; r++) arPush(erKindV[r], erCountV[r]);
    arPush(KEEP, 1);
    ai = i + 1; bi = j + 1;
    lastA = i;
    arAnchored = true;
  }
  editRuns(a, aOff + ai, n - ai, b, bOff + bi, m - bi, distinct, false);
  for (int32_t r = 0; r < erLen; r++) arPush(erKindV[r], erCountV[r]);
}

static bool runsEqual(int32_t* aK, int32_t* aC, int32_t aL,
                      int32_t* bK, int32_t* bC, int32_t bL) {
  if (aL != bL) return false;
  for (int32_t i = 0; i < aL; i++) if (aK[i] != bK[i] || aC[i] != bC[i]) return false;
  return true;
}

static bool corridorRuns(int32_t* a, int32_t aOff, int32_t aLen,
                         int32_t* b, int32_t bOff, int32_t bLen,
                         int32_t* midKind, int32_t* midCount, int32_t midLen, int32_t width) {
  int32_t D4 = 0;
  for (int32_t r = 0; r < midLen; r++) if (midKind[r] != KEEP) D4 += midCount[r];
  corrKAtD = ensureVec(corrBufV, D4 + 1);
  corrKAtDLen = D4 + 1;
  int32_t k = 0, d = 0;
  for (int32_t r = 0; r < midLen; r++) {
    if (midKind[r] == KEEP) continue;
    for (int32_t t = 0; t < midCount[r]; t++) {
      d++;
      k += midKind[r] == DELETE ? 1 : -1;
      corrKAtD[d] = k;
    }
  }
  useCorr = true;
  corrW = width;
  bandedSearch(a, aOff, aLen, b, bOff, bLen, D4 + 8);
  useCorr = false;
  if (!bsFound) { crFound = false; return false; }
  backtrackRuns(aLen, bLen);
  crKindV = btKindV;
  crCountV = btCountV;
  crLen = btLen;
  crFound = true;
  return runsEqual(crKindV.data(), crCountV.data(), crLen, midKind, midCount, midLen);
}

// ---------------------------------------------------------------------------
// Patch construction
// ---------------------------------------------------------------------------
static void fPush(int32_t kind, int32_t count) {
  if (count <= 0) return;
  if (fLen >= (int32_t)fKindV.size()) {
    int32_t nc = (int32_t)fKindV.size() * 2 + 16;
    fKindV.resize(nc);
    fCountV.resize(nc);
  }
  if (fLen > 0 && fKindV[fLen - 1] == kind) { fCountV[fLen - 1] += count; }
  else { fKindV[fLen] = kind; fCountV[fLen] = count; fLen++; }
}

static void buildPatch(int32_t* aAll, int32_t* bAll, int32_t n, int32_t m,
                       int32_t* midKind, int32_t* midCount, int32_t midLen,
                       int32_t prefix, int32_t suffix) {
  fKindV.assign(midLen + 4, 0);
  fCountV.assign(midLen + 4, 0);
  fLen = 0;
  fPush(KEEP, prefix);
  for (int32_t r = 0; r < midLen; r++) fPush(midKind[r], midCount[r]);
  fPush(KEEP, suffix);
  chOV.assign(fLen + 2, 0);
  chPV.assign(fLen + 2, 0);
  chDelsV.assign(fLen + 2, 0);
  chInsV.assign(fLen + 2, 0);
  chLen = 0;
  int32_t o = 0, p = 0, deleted = 0, inserted = 0;
  for (int32_t r = 0; r < fLen; r++) {
    int32_t kind = fKindV[r], count = fCountV[r];
    if (kind == KEEP) { o += count; p += count; continue; }
    if (chLen == 0 || chOV[chLen - 1] + chDelsV[chLen - 1] != o ||
        chPV[chLen - 1] + chInsV[chLen - 1] != p) {
      chOV[chLen] = o; chPV[chLen] = p; chDelsV[chLen] = 0; chInsV[chLen] = 0;
      chLen++;
    }
    if (kind == DELETE) { chDelsV[chLen - 1] += count; o += count; deleted += count; }
    else { chInsV[chLen - 1] += count; p += count; inserted += count; }
  }
  hStartV.assign(chLen + 1, 0);
  hLen = 0;
  for (int32_t c = 0; c < chLen; c++) {
    if (hLen == 0) { hStartV[hLen++] = c; continue; }
    int32_t pc = c - 1;
    if (chOV[c] - (chOV[pc] + chDelsV[pc]) <= 6) continue;
    hStartV[hLen++] = c;
  }
  outLen = 0;
  // Worst-case output: every old/new byte once, one op char + up to 3
  // bare-line bytes + a hunk header per emitted line, plus a header line.
  ensureOut(inOldLen + inNewLen + 25 * (n + m) + 128);
  outAsciiStr("makefun-diff/1 old=");
  outInt(n);
  outAsciiStr(" new=");
  outInt(m);
  outAsciiStr(" hunks=");
  outInt(hLen);
  outAsciiStr(" deleted=");
  outInt(deleted);
  outAsciiStr(" inserted=");
  outInt(inserted);
  outByte(10);
  for (int32_t h = 0; h < hLen; h++) {
    int32_t first = hStartV[h];
    int32_t last = h + 1 < hLen ? hStartV[h + 1] - 1 : chLen - 1;
    int32_t oldStart = chOV[first] - 3 > 0 ? chOV[first] - 3 : 0;
    int32_t newStart = chPV[first] - (chOV[first] - oldStart);
    int32_t after = n - (chOV[last] + chDelsV[last]);
    if (after > 3) after = 3;
    int32_t oldEnd = chOV[last] + chDelsV[last] + after;
    int32_t newEnd = chPV[last] + chInsV[last] + after;
    outAsciiStr("@ ");
    outInt(oldStart + 1);
    outByte(32);
    outInt(oldEnd - oldStart);
    outByte(32);
    outInt(newStart + 1);
    outByte(32);
    outInt(newEnd - newStart);
    outByte(10);
    int32_t at = oldStart;
    for (int32_t c = first; c <= last; c++) {
      for (; at < chOV[c]; at++) {
        int32_t id = aAll[at];
        outWritten(61, ltPtrV[id], ltLenV[id]);
      }
      for (int32_t i = 0; i < chDelsV[c]; i++) {
        int32_t id = aAll[chOV[c] + i];
        outWritten(45, ltPtrV[id], ltLenV[id]);
      }
      for (int32_t i = 0; i < chInsV[c]; i++) {
        int32_t id = bAll[chPV[c] + i];
        outWritten(43, ltPtrV[id], ltLenV[id]);
      }
      at = chOV[c] + chDelsV[c];
    }
    for (; at < oldEnd; at++) {
      int32_t id = aAll[at];
      outWritten(61, ltPtrV[id], ltLenV[id]);
    }
  }
}

// ---------------------------------------------------------------------------
// Entry point (per case, same contract as the WASM solve())
// ---------------------------------------------------------------------------
static int32_t solveCase(const uint8_t* oldPtr, int32_t oldLen,
                         const uint8_t* newPtr, int32_t newLen) {
  initState();
  inOldLen = oldLen;
  inNewLen = newLen;
  // Fresh interning state (buffers reused as empty scratch only).
  memset(htBase, 0xFF, (size_t)4 * HT_CAP * 4);
  idCount = 0;
  int32_t* aAll = nullptr;
  int32_t* bAll = nullptr;
  int32_t n = tokenize(oldPtr, oldLen, 0, &aAll);
  int32_t m = tokenize(newPtr, newLen, 1, &bAll);
  int32_t prefix = 0;
  while (prefix < n && prefix < m && aAll[prefix] == bAll[prefix]) prefix++;
  int32_t suffix = 0;
  while (suffix < n - prefix && suffix < m - prefix &&
         aAll[n - 1 - suffix] == bAll[m - 1 - suffix]) suffix++;
  int32_t distinct = idCount;
  editRunsAnchored(aAll, prefix, n - prefix - suffix, bAll, prefix, m - prefix - suffix, distinct);
  int32_t* midKind = arKindV.data();
  int32_t* midCount = arCountV.data();
  int32_t midLen = arLen;
  if (arAnchored) {
    if (!corridorRuns(aAll, prefix, n - prefix - suffix, bAll, prefix, m - prefix - suffix,
                      arKindV.data(), arCountV.data(), arLen, CORRIDOR_W)) {
      editRuns(aAll, prefix, n - prefix - suffix, bAll, prefix, m - prefix - suffix, distinct, true);
      midKind = erKindV.data();
      midCount = erCountV.data();
      midLen = erLen;
    }
  }
  buildPatch(aAll, bAll, n, m, midKind, midCount, midLen, prefix, suffix);
  return outLen;
}

// ---------------------------------------------------------------------------
// JSON input scan / unescape / output escape (the custom driver)
// ---------------------------------------------------------------------------
struct CaseSpan {
  const uint8_t* oldLo;
  const uint8_t* oldHi;
  const uint8_t* newLo;
  const uint8_t* newHi;
};

// Find the end of a JSON string starting at p (p is the first content byte,
// i.e. just after the opening quote). Returns the position of the closing
// quote, or end if unterminated.
static const uint8_t* findStringEnd(const uint8_t* p, const uint8_t* end) {
  while (p < end) {
    const uint8_t* q = findByte4(p, end, '"', '\\', '"', '\\');
    if (q == end) return end;
    if (*q == '"') return q;
    p = q + 2; // skip backslash + escaped char (\uXXXX's hex can't hold " or \)
  }
  return end;
}

// Locate the "old"/"new" string spans of every case in a compact (or
// pretty-printed) cases.json. Searching for the literal keys is safe: inside
// a JSON string value a quote is always escaped (\"), so the byte sequence
// "old":" can only occur at the real key.
static void findCases(const uint8_t* data, size_t len, std::vector<CaseSpan>& out) {
  const uint8_t* end = data + len;
  const uint8_t* cur = data;
  auto skipWs = [&](const uint8_t* p) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
  };
  while (true) {
    const uint8_t* k = findLiteral(cur, end, "\"old\"", 5);
    if (k == end) break;
    const uint8_t* p = skipWs(k + 5);
    if (p >= end || *p != ':') { cur = k + 1; continue; }
    p = skipWs(p + 1);
    if (p >= end || *p != '"') { cur = k + 1; continue; }
    const uint8_t* vStart = p + 1;
    const uint8_t* vEnd = findStringEnd(vStart, end);
    if (vEnd == end) break;
    const uint8_t* k2 = findLiteral(vEnd, end, "\"new\"", 5);
    if (k2 == end) break;
    const uint8_t* p2 = skipWs(k2 + 5);
    if (p2 >= end || *p2 != ':') { cur = k2 + 1; continue; }
    p2 = skipWs(p2 + 1);
    if (p2 >= end || *p2 != '"') { cur = k2 + 1; continue; }
    const uint8_t* wStart = p2 + 1;
    const uint8_t* wEnd = findStringEnd(wStart, end);
    if (wEnd == end) break;
    out.push_back(CaseSpan{vStart, vEnd, wStart, wEnd});
    cur = wEnd + 1;
  }
}

static inline uint32_t hexVal(uint8_t c) {
  if (c >= '0' && c <= '9') return (uint32_t)(c - '0');
  if (c >= 'a' && c <= 'f') return (uint32_t)(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return (uint32_t)(c - 'A' + 10);
  return 0;
}

// Unescape the JSON string content [lo, hi) into dst (capacity >= hi-lo).
// Returns the unescaped length. Handles \" \\ \/ \b \f \n \r \t \uXXXX
// (including surrogate pairs, re-encoded as UTF-8).
static size_t unescapeInto(const uint8_t* lo, const uint8_t* hi, uint8_t* dst) {
  size_t o = 0;
  const uint8_t* cur = lo;
  while (cur < hi) {
    const uint8_t* bs = findByte(cur, hi, '\\');
    size_t chunk = (size_t)(bs - cur);
    if (chunk) { memcpy(dst + o, cur, chunk); o += chunk; }
    if (bs == hi) break;
    if (bs + 1 >= hi) { dst[o++] = '\\'; break; } // trailing backslash: literal
    uint8_t e = bs[1];
    switch (e) {
      case 'n': dst[o++] = '\n'; cur = bs + 2; break;
      case 'r': dst[o++] = '\r'; cur = bs + 2; break;
      case 't': dst[o++] = '\t'; cur = bs + 2; break;
      case 'b': dst[o++] = '\b'; cur = bs + 2; break;
      case 'f': dst[o++] = '\f'; cur = bs + 2; break;
      case '"': dst[o++] = '"'; cur = bs + 2; break;
      case '\\': dst[o++] = '\\'; cur = bs + 2; break;
      case '/': dst[o++] = '/'; cur = bs + 2; break;
      case 'u': {
        if (bs + 6 > hi) { dst[o++] = 'u'; cur = bs + 2; break; }
        uint32_t cp = hexVal(bs[2]) << 12 | hexVal(bs[3]) << 8 | hexVal(bs[4]) << 4 | hexVal(bs[5]);
        cur = bs + 6;
        if (cp >= 0xD800 && cp <= 0xDBFF && cur + 5 < hi && cur[0] == '\\' && cur[1] == 'u') {
          uint32_t lo2 = hexVal(cur[2]) << 12 | hexVal(cur[3]) << 8 | hexVal(cur[4]) << 4 | hexVal(cur[5]);
          if (lo2 >= 0xDC00 && lo2 <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo2 - 0xDC00);
            cur += 6;
          }
        }
        if (cp < 0x80) dst[o++] = (uint8_t)cp;
        else if (cp < 0x800) { dst[o++] = (uint8_t)(0xC0 | (cp >> 6)); dst[o++] = (uint8_t)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { dst[o++] = (uint8_t)(0xE0 | (cp >> 12)); dst[o++] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F)); dst[o++] = (uint8_t)(0x80 | (cp & 0x3F)); }
        else { dst[o++] = (uint8_t)(0xF0 | (cp >> 18)); dst[o++] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F)); dst[o++] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F)); dst[o++] = (uint8_t)(0x80 | (cp & 0x3F)); }
        break;
      }
      default: dst[o++] = e; cur = bs + 2; break;
    }
  }
  return o;
}

// Find the next byte needing a JSON escape: '"' , '\\', or any control < 0x20.
static const uint8_t* findEscapeAvx2(const uint8_t* p, const uint8_t* end) {
#if defined(__AVX2__)
  __m256i sq = _mm256_set1_epi8('"');
  __m256i bs = _mm256_set1_epi8('\\');
  __m256i x80 = _mm256_set1_epi8((char)0x80);
  __m256i a0 = _mm256_set1_epi8((char)0xA0);
  const uint8_t* cur = p;
  while (cur + 32 <= end) {
    __m256i v = _mm256_loadu_si256((const __m256i*)cur);
    __m256i m = _mm256_or_si256(_mm256_cmpeq_epi8(v, sq), _mm256_cmpeq_epi8(v, bs));
    __m256i vx = _mm256_xor_si256(v, x80);
    __m256i ctl = _mm256_cmpgt_epi8(a0, vx); // (b^0x80) < 0xA0 (signed) <=> b < 0x20
    m = _mm256_or_si256(m, ctl);
    uint32_t mask = (uint32_t)_mm256_movemask_epi8(m);
    if (mask) return cur + __builtin_ctz(mask);
    cur += 32;
  }
  while (cur < end) { uint8_t b = *cur; if (b < 0x20 || b == '"' || b == '\\') return cur; cur++; }
  return end;
#else
  (void)p; (void)end; return end;
#endif
}
static const uint8_t* findEscapeScalar(const uint8_t* p, const uint8_t* end) {
  const uint8_t* cur = p;
  while (cur < end) { uint8_t b = *cur; if (b < 0x20 || b == '"' || b == '\\') return cur; cur++; }
  return end;
}
static inline const uint8_t* findEscape(const uint8_t* p, const uint8_t* end) {
  return g_haveAvx2 ? findEscapeAvx2(p, end) : findEscapeScalar(p, end);
}

// Append the JSON-escaped form of [p, p+len) (content only, no quotes) to
// `out` at offset *o (grows `out` as needed).
static void escapeAppend(const uint8_t* p, int32_t len, std::vector<uint8_t>& out, size_t& o) {
  static const char* HEXD = "0123456789abcdef";
  const uint8_t* cur = p;
  const uint8_t* end = p + len;
  while (cur < end) {
    const uint8_t* q = findEscape(cur, end);
    size_t chunk = (size_t)(q - cur);
    if (chunk) {
      ensureBytes(out, o + chunk + 8);
      memcpy(out.data() + o, cur, chunk);
      o += chunk;
    }
    if (q == end) break;
    uint8_t b = *q;
    ensureBytes(out, o + 8);
    uint8_t* d = out.data() + o;
    switch (b) {
      case '"': d[0] = '\\'; d[1] = '"'; o += 2; break;
      case '\\': d[0] = '\\'; d[1] = '\\'; o += 2; break;
      case '\n': d[0] = '\\'; d[1] = 'n'; o += 2; break;
      case '\r': d[0] = '\\'; d[1] = 'r'; o += 2; break;
      case '\t': d[0] = '\\'; d[1] = 't'; o += 2; break;
      case '\b': d[0] = '\\'; d[1] = 'b'; o += 2; break;
      case '\f': d[0] = '\\'; d[1] = 'f'; o += 2; break;
      default:
        d[0] = '\\'; d[1] = 'u'; d[2] = '0'; d[3] = '0';
        d[4] = (uint8_t)HEXD[(b >> 4) & 0xF]; d[5] = (uint8_t)HEXD[b & 0xF];
        o += 6;
        break;
    }
    cur = q + 1;
  }
}

// ---------------------------------------------------------------------------
// Whole-file driver: scan cases.json, solve each case alone, build + write
// answers.json. Returns the number of cases.
// ---------------------------------------------------------------------------
static std::vector<uint8_t> unescOldV, unescNewV, outJsonV;

static int32_t runAll(const uint8_t* data, size_t len, const char* outPath) {
  std::vector<CaseSpan> cases;
  findCases(data, len, cases);
  if (cases.empty()) return -1;
  outJsonV.clear();
  size_t o = 0;
  ensureBytes(outJsonV, 1);
  outJsonV[o++] = '[';
  for (size_t ci = 0; ci < cases.size(); ci++) {
    const CaseSpan& cs = cases[ci];
    size_t oldSpan = (size_t)(cs.oldHi - cs.oldLo);
    size_t newSpan = (size_t)(cs.newHi - cs.newLo);
    if (unescOldV.size() < oldSpan) unescOldV.resize(oldSpan + 16);
    if (unescNewV.size() < newSpan) unescNewV.resize(newSpan + 16);
    size_t oldLen = unescapeInto(cs.oldLo, cs.oldHi, unescOldV.data());
    size_t newLen = unescapeInto(cs.newLo, cs.newHi, unescNewV.data());
    int32_t ansLen = solveCase(unescOldV.data(), (int32_t)oldLen,
                               unescNewV.data(), (int32_t)newLen);
    ensureBytes(outJsonV, o + 2);
    if (ci > 0) outJsonV[o++] = ',';
    outJsonV[o++] = '"';
    escapeAppend(outBufV.data(), ansLen, outJsonV, o);
    ensureBytes(outJsonV, o + 2);
    outJsonV[o++] = '"';
  }
  ensureBytes(outJsonV, o + 2);
  outJsonV[o++] = ']';
  FILE* f = fopen(outPath, "wb");
  if (!f) return -2;
  size_t wrote = fwrite(outJsonV.data(), 1, o, f);
  fclose(f);
  if (wrote != o) return -3;
  return (int32_t)cases.size();
}

// ---------------------------------------------------------------------------
// N-API exports
// ---------------------------------------------------------------------------
static napi_value SolveOne(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok || argc < 2) {
    napi_throw_error(env, nullptr, "solveOne(oldBuffer, newBuffer)");
    return nullptr;
  }
  void* oldData = nullptr; size_t oldLen = 0;
  void* newData = nullptr; size_t newLen = 0;
  if (napi_get_buffer_info(env, argv[0], &oldData, &oldLen) != napi_ok ||
      napi_get_buffer_info(env, argv[1], &newData, &newLen) != napi_ok) {
    napi_throw_type_error(env, nullptr, "solveOne expects two Buffers");
    return nullptr;
  }
  int32_t ansLen = solveCase((const uint8_t*)oldData, (int32_t)oldLen,
                             (const uint8_t*)newData, (int32_t)newLen);
  napi_value result;
  if (napi_create_buffer_copy(env, (size_t)ansLen, outBufV.data(), nullptr, &result) != napi_ok) {
    napi_throw_error(env, nullptr, "solveOne: buffer copy failed");
    return nullptr;
  }
  return result;
}

static napi_value RunFile(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok || argc < 2) {
    napi_throw_error(env, nullptr, "runFile(inputBuffer, outputPath)");
    return nullptr;
  }
  void* data = nullptr; size_t len = 0;
  if (napi_get_buffer_info(env, argv[0], &data, &len) != napi_ok) {
    napi_throw_type_error(env, nullptr, "runFile expects a Buffer as arg 0");
    return nullptr;
  }
  char outPath[4096];
  size_t pathLen = 0;
  if (napi_get_value_string_utf8(env, argv[1], outPath, sizeof(outPath), &pathLen) != napi_ok) {
    napi_throw_type_error(env, nullptr, "runFile expects a string path as arg 1");
    return nullptr;
  }
  int32_t n = runAll((const uint8_t*)data, len, outPath);
  if (n < 0) {
    char msg[128];
    snprintf(msg, sizeof(msg), "runFile failed (code %d)", (int)n);
    napi_throw_error(env, nullptr, msg);
    return nullptr;
  }
  napi_value result;
  napi_create_int32(env, n, &result);
  return result;
}

static napi_value Init(napi_env env, napi_value exports) {
  detectCpu();
  initState();
  napi_value fn1, fn2;
  napi_create_function(env, nullptr, 0, SolveOne, nullptr, &fn1);
  napi_set_named_property(env, exports, "solveOne", fn1);
  napi_create_function(env, nullptr, 0, RunFile, nullptr, &fn2);
  napi_set_named_property(env, exports, "runFile", fn2);
  return exports;
}

NAPI_MODULE(NODE_GYP_MODULE_NAME, Init)
