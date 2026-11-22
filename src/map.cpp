#include "map.hpp"
#include "seed.hpp"

#include <algorithm>
#include <utility>

namespace gb {

namespace {

// A piece has at most 14 tiles (a 7x2 bar); fixed storage keeps the generator allocation-free.
struct Cells {
    std::pair<int, int> c[16];
    int n = 0;
    void emplace_back(int x, int y) { c[n++] = {x, y}; }
    std::pair<int, int>* begin() { return c; }
    std::pair<int, int>* end() { return c + n; }
    const std::pair<int, int>* begin() const { return c; }
    const std::pair<int, int>* end() const { return c + n; }
};

// One random wall piece in local coordinates, normalised so its minimum x and y are 0.
Cells randomPiece(Rng& rng) {
    Cells p;
    // weights out of 20: bar 9, L 4, T 3, block 3, post 1
    const int roll = rng.below(20);
    const int kind = roll < 9 ? 0 : roll < 13 ? 2 : roll < 16 ? 3 : roll < 19 ? 4 : 5;
    switch (kind) {
        case 0: { // bar, sometimes two thick
            const int len = rng.range(3, 7), thick = rng.chance(0.25) ? 2 : 1;
            for (int i = 0; i < len; ++i)
                for (int t = 0; t < thick; ++t) p.emplace_back(i, t);
            break;
        }
        case 2: { // L
            const int a = rng.range(2, 5), b = rng.range(2, 4);
            for (int i = 0; i < a; ++i) p.emplace_back(i, 0);
            for (int j = 1; j < b; ++j) p.emplace_back(0, j);
            break;
        }
        case 3: { // T
            const int a = 2 * rng.range(1, 3) + 1, stem = rng.range(1, 3);
            for (int i = 0; i < a; ++i) p.emplace_back(i, 0);
            for (int j = 1; j <= stem; ++j) p.emplace_back(a / 2, j);
            break;
        }
        case 4: { // solid block
            const int bw = rng.range(2, 4), bh = rng.range(2, 3);
            for (int i = 0; i < bw; ++i)
                for (int j = 0; j < bh; ++j) p.emplace_back(i, j);
            break;
        }
        default: { // single post
            p.emplace_back(0, 0);
            break;
        }
    }
    const bool transpose = rng.chance(0.5), fx = rng.chance(0.5), fy = rng.chance(0.5);
    for (auto& c : p) {
        if (transpose) std::swap(c.first, c.second);
        if (fx) c.first = -c.first;
        if (fy) c.second = -c.second;
    }
    int mx = 0, my = 0;
    for (auto& c : p) { mx = std::min(mx, c.first); my = std::min(my, c.second); }
    for (auto& c : p) { c.first -= mx; c.second -= my; }
    return p;
}

// Open tiles reachable from (sx, sy), 4-way.
// Fills `seen` (resized to the map) with the open tiles reachable from (sx, sy), 4-way.
void reachable(const std::vector<char>& m, int w, int h, int sx, int sy, std::vector<char>& seen) {
    seen.assign(m.size(), 0);
    if (m[(size_t)sy * w + sx]) return;
    thread_local std::vector<int> stack;
    stack.resize(m.size() + 1);
    int top = 0;
    stack[top++] = sy * w + sx;
    seen[sy * w + sx] = 1;
    while (top > 0) {
        const int i = stack[--top];
        const int x = i % w, y = i / w;
        // every open tile is pushed at most once, so the stack never overflows
        if (x + 1 < w && !m[i + 1] && !seen[i + 1]) { seen[i + 1] = 1; stack[top++] = i + 1; }
        if (x > 0 && !m[i - 1] && !seen[i - 1]) { seen[i - 1] = 1; stack[top++] = i - 1; }
        if (y + 1 < h && !m[i + w] && !seen[i + w]) { seen[i + w] = 1; stack[top++] = i + w; }
        if (y > 0 && !m[i - w] && !seen[i - w]) { seen[i - w] = 1; stack[top++] = i - w; }
    }
}

} // namespace

std::vector<char> generateMaze(int w, int h, int density, uint64_t seed) {
    std::vector<char> m((size_t)w * h, 0);
    density = std::max(0, std::min(35, density));
    if (w < 5 || h < 5 || density == 0) return m;

    Rng rng(seed);
    const int qw = (w + 1) / 2, qh = (h + 1) / 2; // top-left quadrant, mirrored to the other three
    const int target = w * h * density / 100;
    int walls = 0;
    thread_local std::vector<int> stamp, cells;
    thread_local std::vector<char> near; // 1 where a wall is within one tile (diagonals included)
    stamp.assign(m.size(), 0);
    near.assign(m.size(), 0);
    cells.clear();
    int mark = 0;

    for (int attempt = 0; attempt < 4000 && walls < target; ++attempt) {
        const Cells piece = randomPiece(rng);
        int pw = 0, ph = 0;
        for (auto& c : piece) { pw = std::max(pw, c.first + 1); ph = std::max(ph, c.second + 1); }
        if (pw > qw - 1 || ph > qh - 1) continue;
        // Keep the outer ring open; a piece may reach the mirror axis and merge with its own reflection.
        const int ox = rng.range(1, qw - pw), oy = rng.range(1, qh - ph);

        ++mark;
        cells.clear();
        auto add = [&](int x, int y) {
            const int i = y * w + x;
            if (stamp[i] != mark) { stamp[i] = mark; cells.push_back(i); }
        };
        for (auto& c : piece) {
            const int x = ox + c.first, y = oy + c.second;
            add(x, y);
            add(w - 1 - x, y);
            add(x, h - 1 - y);
            add(w - 1 - x, h - 1 - y);
        }
        // Rejected if it overlaps or touches (even diagonally) another piece, i.e. if any
        // of its tiles is next to an existing wall.
        bool ok = true;
        for (int i : cells) {
            const int x = i % w, y = i / w;
            if (x < 1 || y < 1 || x > w - 2 || y > h - 2 || near[i]) { ok = false; break; }
        }
        if (!ok) continue;
        for (int i : cells) {
            m[i] = 1;
            for (int dy = -w; dy <= w; dy += w) // pieces keep off the outer ring, so no bounds check
                for (int dx = -1; dx <= 1; ++dx) near[i + dy + dx] = 1;
        }
        walls += (int)cells.size();
    }

    // Fill any pocket the open corridors cannot reach (a piece that merged with
    // its reflections can enclose a room). The corner is on the open outer ring.
    thread_local std::vector<char> reach;
    reachable(m, w, h, 0, 0, reach);
    for (size_t i = 0; i < m.size(); ++i)
        if (!m[i] && !reach[i]) m[i] = 1;
    return m;
}

bool mazeConnected(const std::vector<char>& m, int w, int h) {
    int start = -1, open = 0;
    for (int i = 0; i < w * h; ++i)
        if (!m[i]) { ++open; if (start < 0) start = i; }
    if (open == 0) return true;
    std::vector<char> reach;
    reachable(m, w, h, start % w, start / w, reach);
    int got = 0;
    for (char c : reach) got += c;
    return got == open;
}

} // namespace gb
