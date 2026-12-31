// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The marked pixels of a tile, shared out evenly: the i-th of them, row by
// row, to any invocation that asks.
shared uint moved[32];    // the rows' marks
shared uint before[33];   // how many there are before each row
shared uint eight[4];     // in each eight rows: cleared before the barrier that comes before share_out()

int nth(uint v, uint n)   // where the n-th set bit is
{
    int r = 0;
    uint c = uint(bitCount(v & 0xffffu));
    if (n >= c) { n -= c; r = 16; }
    c = uint(bitCount((v >> r) & 0xffu)); if (n >= c) { n -= c; r += 8; }
    c = uint(bitCount((v >> r) & 0xfu)); if (n >= c) { n -= c; r += 4; }
    c = uint(bitCount((v >> r) & 3u)); if (n >= c) { n -= c; r += 2; }
    return r + (n >= ((v >> r) & 1u) ? 1 : 0);
}

uint share_out(uint own, uint mine)   // how many there are in all
{
    uint n = uint(bitCount(mine));
    moved[own] = mine;
    before[own] = n;
    if (n != 0u) atomicAdd(eight[own >> 3u], n);
    barrier();
    uint a = eight[0], b = eight[1], c = eight[2], row = own & 24u;
    uint first = (own >= 8u ? a : 0u) + (own >= 16u ? b : 0u) + (own >= 24u ? c : 0u), total = a + b + c + eight[3];
#define ROW(k) if ((own & 7u) > k) first += before[row + k];
    ROW(0u) ROW(1u) ROW(2u) ROW(3u) ROW(4u) ROW(5u) ROW(6u)
#undef ROW
    barrier();
    before[own] = first;
    before[32] = total;
    barrier();
    return total;
}

uvec2 job(uint i)
{
    uint y = before[16] <= i ? 16u : 0u;
    if (before[y + 8u] <= i) y += 8u;
    if (before[y + 4u] <= i) y += 4u;
    if (before[y + 2u] <= i) y += 2u;
    if (before[y + 1u] <= i) y += 1u;
    return uvec2(nth(moved[y], i - before[y]), y);
}
