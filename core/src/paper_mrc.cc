#include "fpdfsdk/paper_mrc.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#ifdef PAPER_MRC_TIMING
#include <chrono>
#include <cstdio>
#define MRC_STAGE(name)                                                                      \
  do {                                                                                       \
    const auto now_ = std::chrono::steady_clock::now();                                      \
    fprintf(stderr, "  %-22s %.3f s\n", name, std::chrono::duration<double>(now_ - t_).count()); \
    t_ = now_;                                                                               \
  } while (0)
#define MRC_STAGE_BEGIN() auto t_ = std::chrono::steady_clock::now()
#else
#define MRC_STAGE(name) static_cast<void>(0)
#define MRC_STAGE_BEGIN() static_cast<void>(0)
#endif

namespace paper_mrc {

namespace {

// Atlas tile and its gutter, in atlas pixels. A tile is one JPEG MCU at 4:2:0, so no block of
// the atlas holds pixels of two patches.
constexpr int kTile = 16;
constexpr int kGutter = 8;
// Images above this many pixels would need more than about 1.5 GB of working memory.
constexpr size_t kMaxPixels = 40u * 1000 * 1000;

struct Plane {
  int w = 0, h = 0;
  std::vector<float> v;
  Plane() = default;
  Plane(int w_, int h_, float fill = 0.0f)
      : w(w_), h(h_), v(static_cast<size_t>(w_) * h_, fill) {}
  float* row(int y) { return v.data() + static_cast<size_t>(y) * w; }
  const float* row(int y) const { return v.data() + static_cast<size_t>(y) * w; }
};

inline int ClampI(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline uint8_t ToU8(float v) {
  return static_cast<uint8_t>(v <= 0.0f ? 0 : (v >= 255.0f ? 255 : v + 0.5f));
}

std::vector<float> GaussKernel(double sigma, int* radius) {
  const int r = std::max(1, static_cast<int>(std::ceil(sigma * 3.0)));
  std::vector<float> k(2 * r + 1);
  double sum = 0;
  for (int i = -r; i <= r; ++i) {
    k[i + r] = static_cast<float>(std::exp(-(i * i) / (2.0 * sigma * sigma)));
    sum += k[i + r];
  }
  for (float& x : k) x = static_cast<float>(x / sum);
  *radius = r;
  return k;
}

// Separable Gaussian blur in place, edges replicated.
void Blur(Plane* p, double sigma) {
  if (sigma <= 0.0 || p->w == 0 || p->h == 0) return;
  int r = 0;
  const std::vector<float> k = GaussKernel(sigma, &r);
  const int w = p->w, h = p->h;
  std::vector<float> line(static_cast<size_t>(w) + 2 * r);
  for (int y = 0; y < h; ++y) {
    float* row = p->row(y);
    for (int i = 0; i < r; ++i) line[i] = row[0];
    std::memcpy(line.data() + r, row, sizeof(float) * w);
    for (int i = 0; i < r; ++i) line[r + w + i] = row[w - 1];
    for (int x = 0; x < w; ++x) {
      float s = 0;
      const float* src = line.data() + x;
      for (int i = 0; i <= 2 * r; ++i) s += k[i] * src[i];
      row[x] = s;
    }
  }
  // Vertical pass with a ring of the rows it still needs.
  std::vector<float> ring(static_cast<size_t>(2 * r + 1) * w);
  auto ring_row = [&](int y) { return ring.data() + static_cast<size_t>((y + 2 * r + 1) % (2 * r + 1)) * w; };
  std::vector<float> out(w);
  for (int y = 0; y <= std::min(r, h - 1); ++y)
    std::memcpy(ring_row(y), p->row(y), sizeof(float) * w);
  for (int y = 0; y < h; ++y) {
    if (y + r < h && y + r > r)
      std::memcpy(ring_row(y + r), p->row(y + r), sizeof(float) * w);
    std::fill(out.begin(), out.end(), 0.0f);
    for (int i = -r; i <= r; ++i) {
      const float* src = ring_row(ClampI(y + i, 0, h - 1));
      const float kv = k[i + r];
      for (int x = 0; x < w; ++x) out[x] += kv * src[x];
    }
    std::memcpy(p->row(y), out.data(), sizeof(float) * w);
  }
}

// Bilinear resize with pixel centres aligned, like most image libraries.
Plane ResizeBilinear(const Plane& src, int dw, int dh) {
  Plane dst(dw, dh);
  if (src.w == 0 || src.h == 0) return dst;
  const double sx = static_cast<double>(src.w) / dw, sy = static_cast<double>(src.h) / dh;
  std::vector<int> x0(dw), x1(dw);
  std::vector<float> fx(dw);
  for (int x = 0; x < dw; ++x) {
    const double c = (x + 0.5) * sx - 0.5;
    const int i = static_cast<int>(std::floor(c));
    fx[x] = static_cast<float>(c - i);
    x0[x] = ClampI(i, 0, src.w - 1);
    x1[x] = ClampI(i + 1, 0, src.w - 1);
  }
  for (int y = 0; y < dh; ++y) {
    const double c = (y + 0.5) * sy - 0.5;
    const int i = static_cast<int>(std::floor(c));
    const float fy = static_cast<float>(c - i);
    const float* a = src.row(ClampI(i, 0, src.h - 1));
    const float* b = src.row(ClampI(i + 1, 0, src.h - 1));
    float* d = dst.row(y);
    for (int x = 0; x < dw; ++x) {
      const float top = a[x0[x]] + (a[x1[x]] - a[x0[x]]) * fx[x];
      const float bot = b[x0[x]] + (b[x1[x]] - b[x0[x]]) * fx[x];
      d[x] = top + (bot - top) * fy;
    }
  }
  return dst;
}

// A low-resolution layer (cw x ch cells of `step` pixels, `nc` interleaved channels) shown at
// full resolution, cropped to w x h.
std::vector<uint8_t> UpsampleLayer(const std::vector<uint8_t>& cells, int cw, int chh, int nc,
                                   int step, int w, int h) {
  std::vector<uint8_t> out(static_cast<size_t>(w) * h * nc);
  const double inv = 1.0 / step;
  std::vector<int> x0(w), x1(w);
  std::vector<float> fx(w);
  for (int x = 0; x < w; ++x) {
    const double c = (x + 0.5) * inv - 0.5;
    const int i = static_cast<int>(std::floor(c));
    fx[x] = static_cast<float>(c - i);
    x0[x] = ClampI(i, 0, cw - 1) * nc;
    x1[x] = ClampI(i + 1, 0, cw - 1) * nc;
  }
  for (int y = 0; y < h; ++y) {
    const double c = (y + 0.5) * inv - 0.5;
    const int i = static_cast<int>(std::floor(c));
    const float fy = static_cast<float>(c - i);
    const uint8_t* a = cells.data() + static_cast<size_t>(ClampI(i, 0, chh - 1)) * cw * nc;
    const uint8_t* b = cells.data() + static_cast<size_t>(ClampI(i + 1, 0, chh - 1)) * cw * nc;
    uint8_t* d = out.data() + static_cast<size_t>(y) * w * nc;
    for (int x = 0; x < w; ++x) {
      for (int k = 0; k < nc; ++k) {
        const float top = a[x0[x] + k] + (a[x1[x] + k] - a[x0[x] + k]) * fx[x];
        const float bot = b[x0[x] + k] + (b[x1[x] + k] - b[x0[x] + k]) * fx[x];
        d[x * nc + k] = ToU8(top + (bot - top) * fy);
      }
    }
  }
  return out;
}

// The value below which `pct` percent of each block of `block` x `block` pixels lie.
Plane BlockPercentile(const std::vector<uint8_t>& lum, int w, int h, int block, double pct) {
  const int bw = std::max(1, w / block), bh = std::max(1, h / block);
  Plane out(bw, bh);
  for (int by = 0; by < bh; ++by) {
    for (int bx = 0; bx < bw; ++bx) {
      int hist[256] = {0};
      const int y1 = std::min(h, (by + 1) * block), x1 = std::min(w, (bx + 1) * block);
      int n = 0;
      for (int y = by * block; y < y1; ++y) {
        const uint8_t* row = lum.data() + static_cast<size_t>(y) * w;
        for (int x = bx * block; x < x1; ++x) {
          ++hist[row[x]];
          ++n;
        }
      }
      const double target = pct / 100.0 * (n - 1);
      int acc = 0, v = 0;
      for (; v < 256; ++v) {
        acc += hist[v];
        if (acc > target) break;
      }
      out.row(by)[bx] = static_cast<float>(std::min(v, 255));
    }
  }
  return out;
}

// Offsets of a disk of radius r, as the half-width of each row.
std::vector<int> DiskHalfWidths(int r) {
  std::vector<int> hw(2 * r + 1);
  for (int dy = -r; dy <= r; ++dy)
    hw[dy + r] = static_cast<int>(std::floor(std::sqrt(static_cast<double>(r * r - dy * dy)) + 1e-6));
  return hw;
}

// Minimum (or maximum) over a disk of radius r.
template <typename T>
std::vector<T> DiskFilter(const std::vector<T>& src, int w, int h, int r, bool take_max) {
  if (r <= 0) return src;
  const std::vector<int> hw = DiskHalfWidths(r);
  // Horizontal extrema for each distinct half-width, then a vertical combine.
  std::vector<int> widths(hw);
  std::sort(widths.begin(), widths.end());
  widths.erase(std::unique(widths.begin(), widths.end()), widths.end());
  std::vector<std::vector<T>> horiz(widths.size());
  auto better = [take_max](T a, T b) { return take_max ? (a > b ? a : b) : (a < b ? a : b); };
  for (size_t wi = 0; wi < widths.size(); ++wi) {
    const int k = widths[wi];
    horiz[wi].resize(src.size());
    for (int y = 0; y < h; ++y) {
      const T* s = src.data() + static_cast<size_t>(y) * w;
      T* d = horiz[wi].data() + static_cast<size_t>(y) * w;
      for (int x = 0; x < w; ++x) {
        const int a = std::max(0, x - k), b = std::min(w - 1, x + k);
        T m = s[a];
        for (int i = a + 1; i <= b; ++i) m = better(m, s[i]);
        d[x] = m;
      }
    }
  }
  std::vector<T> out(src.size());
  for (int y = 0; y < h; ++y) {
    T* d = out.data() + static_cast<size_t>(y) * w;
    bool first = true;
    for (int dy = -r; dy <= r; ++dy) {
      const int yy = y + dy;
      if (yy < 0 || yy >= h) continue;
      const size_t wi = std::lower_bound(widths.begin(), widths.end(), hw[dy + r]) - widths.begin();
      const T* s = horiz[wi].data() + static_cast<size_t>(yy) * w;
      if (first) {
        std::memcpy(d, s, sizeof(T) * w);
        first = false;
      } else {
        for (int x = 0; x < w; ++x) d[x] = better(d[x], s[x]);
      }
    }
  }
  return out;
}

// Sum of `block` x `block` cells, the last cells padded with zeros.
Plane BlockSum(const float* src, int w, int h, int block) {
  const int bw = (w + block - 1) / block, bh = (h + block - 1) / block;
  Plane out(bw, bh);
  for (int y = 0; y < h; ++y) {
    float* d = out.row(y / block);
    const float* s = src + static_cast<size_t>(y) * w;
    for (int x = 0; x < w; ++x) d[x / block] += s[x];
  }
  return out;
}

// Fills cells of low weight from coarser levels. `val` holds values per channel plane, `wgt`
// is in [0, 1].
void PushPull(std::vector<Plane>* val, const Plane& wgt) {
  const int nc = static_cast<int>(val->size());
  struct Level {
    std::vector<Plane> v;
    Plane w;
  };
  std::vector<Level> levels;
  {
    Level l0;
    l0.w = wgt;
    for (int c = 0; c < nc; ++c) {
      Plane p = (*val)[c];
      for (size_t i = 0; i < p.v.size(); ++i) p.v[i] *= wgt.v[i];
      l0.v.push_back(std::move(p));
    }
    levels.push_back(std::move(l0));
  }
  while (std::min(levels.back().w.w, levels.back().w.h) > 1) {
    const Level& a = levels.back();
    const int w2 = (a.w.w + 1) / 2, h2 = (a.w.h + 1) / 2;
    Level b;
    b.w = Plane(w2, h2);
    for (int y = 0; y < a.w.h; ++y)
      for (int x = 0; x < a.w.w; ++x) b.w.row(y / 2)[x / 2] += a.w.row(y)[x];
    for (int c = 0; c < nc; ++c) {
      Plane p(w2, h2);
      for (int y = 0; y < a.w.h; ++y)
        for (int x = 0; x < a.w.w; ++x) p.row(y / 2)[x / 2] += a.v[c].row(y)[x];
      b.v.push_back(std::move(p));
    }
    levels.push_back(std::move(b));
  }
  std::vector<Plane> cur(nc);
  {
    const Level& top = levels.back();
    for (int c = 0; c < nc; ++c) {
      cur[c] = Plane(top.w.w, top.w.h);
      for (size_t i = 0; i < top.w.v.size(); ++i)
        cur[c].v[i] = top.v[c].v[i] / std::max(top.w.v[i], 1e-6f);
    }
  }
  for (int li = static_cast<int>(levels.size()) - 2; li >= 0; --li) {
    const Level& l = levels[li];
    for (int c = 0; c < nc; ++c) {
      Plane up = ResizeBilinear(cur[c], l.w.w, l.w.h);
      for (size_t i = 0; i < up.v.size(); ++i) {
        const float t = std::min(1.0f, std::max(0.0f, l.w.v[i]));
        up.v[i] = (l.v[c].v[i] / std::max(l.w.v[i], 1e-6f)) * t + up.v[i] * (1.0f - t);
      }
      cur[c] = std::move(up);
    }
  }
  *val = std::move(cur);
}

// Edge-preserving smoothing of a small interleaved image: neighbours count by distance and by
// how close their colour is.
void Bilateral(std::vector<uint8_t>* img, int w, int h, int nc, double sigma_colour, double sigma_space) {
  const int r = std::max(1, static_cast<int>(std::lround(sigma_space * 1.5)));
  std::vector<float> space;
  std::vector<int> ox, oy;
  for (int dy = -r; dy <= r; ++dy) {
    for (int dx = -r; dx <= r; ++dx) {
      if (dx * dx + dy * dy > r * r) continue;
      ox.push_back(dx);
      oy.push_back(dy);
      space.push_back(static_cast<float>(std::exp(-(dx * dx + dy * dy) / (2.0 * sigma_space * sigma_space))));
    }
  }
  std::vector<float> colour(256 * nc + 1);
  for (size_t i = 0; i < colour.size(); ++i)
    colour[i] = static_cast<float>(std::exp(-static_cast<double>(i * i) / (2.0 * sigma_colour * sigma_colour)));
  const std::vector<uint8_t> src = *img;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const uint8_t* c0 = src.data() + (static_cast<size_t>(y) * w + x) * nc;
      float sum[3] = {0, 0, 0}, wsum = 0;
      for (size_t i = 0; i < ox.size(); ++i) {
        const int xx = ClampI(x + ox[i], 0, w - 1), yy = ClampI(y + oy[i], 0, h - 1);
        const uint8_t* c1 = src.data() + (static_cast<size_t>(yy) * w + xx) * nc;
        int d = 0;
        for (int k = 0; k < nc; ++k) d += std::abs(static_cast<int>(c1[k]) - c0[k]);
        const float wt = space[i] * colour[d];
        for (int k = 0; k < nc; ++k) sum[k] += wt * c1[k];
        wsum += wt;
      }
      uint8_t* o = img->data() + (static_cast<size_t>(y) * w + x) * nc;
      for (int k = 0; k < nc; ++k) o[k] = ToU8(sum[k] / wsum);
    }
  }
}

// Twice the size with a cubic kernel (a = -0.75), then a light blur: a smooth outline to
// threshold, at half-pixel accuracy.
std::vector<uint8_t> Upsample2x(const std::vector<uint8_t>& lum, int w, int h, double blur_sigma) {
  // Taps of the cubic at phases 0.25 and 0.75.
  static const float k25[4] = {-0.10546875f, 0.87890625f, 0.26171875f, -0.03515625f};
  const int W = w * 2, H = h * 2;
  Plane tmp(W, h);
  for (int y = 0; y < h; ++y) {
    const uint8_t* s = lum.data() + static_cast<size_t>(y) * w;
    float* d = tmp.row(y);
    for (int x = 0; x < w; ++x) {
      const float a = s[ClampI(x - 2, 0, w - 1)], b = s[ClampI(x - 1, 0, w - 1)], c = s[x],
                  e = s[ClampI(x + 1, 0, w - 1)], f = s[ClampI(x + 2, 0, w - 1)];
      // Output 2x sits at source x - 0.25, output 2x + 1 at x + 0.25.
      d[2 * x] = k25[3] * a + k25[2] * b + k25[1] * c + k25[0] * e;
      d[2 * x + 1] = k25[0] * b + k25[1] * c + k25[2] * e + k25[3] * f;
    }
  }
  Plane up(W, H);
  for (int y = 0; y < h; ++y) {
    const float* a = tmp.row(ClampI(y - 2, 0, h - 1));
    const float* b = tmp.row(ClampI(y - 1, 0, h - 1));
    const float* c = tmp.row(y);
    const float* e = tmp.row(ClampI(y + 1, 0, h - 1));
    const float* f = tmp.row(ClampI(y + 2, 0, h - 1));
    float* d0 = up.row(2 * y);
    float* d1 = up.row(2 * y + 1);
    for (int x = 0; x < W; ++x) {
      d0[x] = k25[3] * a[x] + k25[2] * b[x] + k25[1] * c[x] + k25[0] * e[x];
      d1[x] = k25[0] * b[x] + k25[1] * c[x] + k25[2] * e[x] + k25[3] * f[x];
    }
  }
  tmp = Plane();
  Blur(&up, blur_sigma);
  std::vector<uint8_t> out(up.v.size());
  for (size_t i = 0; i < out.size(); ++i) out[i] = ToU8(up.v[i]);
  return out;
}

// Connected components (8-neighbours) of a 0/1 mask. Returns the number of components; labels
// run from 1.
int Label(const std::vector<uint8_t>& mask, int w, int h, std::vector<int32_t>* labels) {
  labels->assign(mask.size(), 0);
  std::vector<int32_t> parent(1, 0);
  auto find = [&parent](int32_t a) {
    while (parent[a] != a) {
      parent[a] = parent[parent[a]];
      a = parent[a];
    }
    return a;
  };
  for (int y = 0; y < h; ++y) {
    const uint8_t* m = mask.data() + static_cast<size_t>(y) * w;
    int32_t* l = labels->data() + static_cast<size_t>(y) * w;
    const int32_t* up = y > 0 ? l - w : nullptr;
    for (int x = 0; x < w; ++x) {
      if (!m[x]) continue;
      int32_t best = 0;
      auto join = [&](int32_t other) {
        if (!other) return;
        other = find(other);
        if (!best) {
          best = other;
        } else if (other != best) {
          if (other < best) std::swap(other, best);
          parent[other] = best;
        }
      };
      if (x > 0) join(l[x - 1]);
      if (up) {
        if (x > 0) join(up[x - 1]);
        join(up[x]);
        if (x + 1 < w) join(up[x + 1]);
      }
      if (!best) {
        best = static_cast<int32_t>(parent.size());
        parent.push_back(best);
      }
      l[x] = best;
    }
  }
  std::vector<int32_t> remap(parent.size(), 0);
  int n = 0;
  for (size_t i = 1; i < parent.size(); ++i) {
    const int32_t root = find(static_cast<int32_t>(i));
    if (!remap[root]) remap[root] = ++n;
    remap[i] = remap[root];
  }
  for (int32_t& v : *labels) v = remap[v];
  return n;
}

// Downscale by averaging, to any smaller size.
std::vector<uint8_t> ResizeArea(const std::vector<uint8_t>& src, int w, int h, int nc, int dw, int dh) {
  if (dw == w && dh == h) return src;
  std::vector<float> acc(static_cast<size_t>(dw) * h * nc, 0.0f);
  const double sx = static_cast<double>(w) / dw;
  for (int y = 0; y < h; ++y) {
    const uint8_t* s = src.data() + static_cast<size_t>(y) * w * nc;
    float* d = acc.data() + static_cast<size_t>(y) * dw * nc;
    for (int x = 0; x < dw; ++x) {
      const double a = x * sx, b = (x + 1) * sx;
      const int i0 = static_cast<int>(std::floor(a)), i1 = std::min(w - 1, static_cast<int>(std::ceil(b)) - 1);
      float sum[3] = {0, 0, 0};
      for (int i = i0; i <= i1; ++i) {
        const float wt = static_cast<float>(std::min<double>(b, i + 1) - std::max<double>(a, i));
        for (int k = 0; k < nc; ++k) sum[k] += wt * s[i * nc + k];
      }
      for (int k = 0; k < nc; ++k) d[x * nc + k] = static_cast<float>(sum[k] / sx);
    }
  }
  std::vector<uint8_t> out(static_cast<size_t>(dw) * dh * nc);
  const double sy = static_cast<double>(h) / dh;
  std::vector<float> sum(static_cast<size_t>(dw) * nc);
  for (int y = 0; y < dh; ++y) {
    const double a = y * sy, b = (y + 1) * sy;
    const int i0 = static_cast<int>(std::floor(a)), i1 = std::min(h - 1, static_cast<int>(std::ceil(b)) - 1);
    std::fill(sum.begin(), sum.end(), 0.0f);
    for (int i = i0; i <= i1; ++i) {
      const float wt = static_cast<float>(std::min<double>(b, i + 1) - std::max<double>(a, i));
      const float* s = acc.data() + static_cast<size_t>(i) * dw * nc;
      for (size_t j = 0; j < sum.size(); ++j) sum[j] += wt * s[j];
    }
    uint8_t* d = out.data() + static_cast<size_t>(y) * dw * nc;
    for (size_t j = 0; j < sum.size(); ++j) d[j] = ToU8(static_cast<float>(sum[j] / sy));
  }
  return out;
}

}  // namespace

std::vector<uint8_t> Downscale(const uint8_t* px, int w, int h, int channels, int dw, int dh) {
  std::vector<uint8_t> src(px, px + static_cast<size_t>(w) * h * channels);
  if (dw >= w && dh >= h) return src;
  return ResizeArea(src, w, h, channels, std::max(1, std::min(dw, w)), std::max(1, std::min(dh, h)));
}

Result Encode(const uint8_t* px, int w, int h, int stride, int nc, const Params& params, const Codec& codec) {
  Result res;
  res.channels = nc;
  if (!px || w < 64 || h < 64 || (nc != 1 && nc != 3) || !codec.jpeg || !codec.jbig2) return res;
  const size_t npx = static_cast<size_t>(w) * h;
  if (npx > kMaxPixels || params.dpi < 40.0) return res;

  // Filter sizes follow the resolution, up to 900 DPI: beyond that they only cost time.
  const double scale = std::min(params.dpi, 900.0) / 300.0;
  const double plain_dpi = std::min(params.plain_dpi, params.dpi);
  // The mask is twice as fine as the scan, unless the scan is already fine or the plain path
  // would store it at a much lower resolution.
  const int up = (params.dpi <= 450.0 && 2.0 * params.dpi <= std::max(300.0, 2.0 * plain_dpi) * 1.15 &&
                  npx * 4 <= kMaxPixels * 2)
                     ? 2
                     : 1;
  const double ms = scale * up;
  const int mw = w * up, mh = h * up;

  // Interleaved copy without row padding, and luminance.
  std::vector<uint8_t> img(npx * nc);
  for (int y = 0; y < h; ++y)
    std::memcpy(img.data() + static_cast<size_t>(y) * w * nc, px + static_cast<size_t>(y) * stride, static_cast<size_t>(w) * nc);
  std::vector<uint8_t> lum(npx);
  if (nc == 1) {
    lum = img;
  } else {
    for (size_t i = 0; i < npx; ++i)
      lum[i] = static_cast<uint8_t>((img[i * 3] * 77 + img[i * 3 + 1] * 150 + img[i * 3 + 2] * 29 + 128) >> 8);
  }

  MRC_STAGE_BEGIN();
  // Paper level: the bright level of each neighbourhood. Ink level: its darkest.
  Plane paper_blocks = BlockPercentile(lum, w, h, 8, 85.0);
  {
    std::vector<float> closed = DiskFilter(paper_blocks.v, paper_blocks.w, paper_blocks.h, 4, true);
    paper_blocks.v = DiskFilter(closed, paper_blocks.w, paper_blocks.h, 4, false);
    Blur(&paper_blocks, 1.5);
  }
  const int ink_block = std::max(8, static_cast<int>(std::lround(16.0 * scale)));
  Plane ink_blocks = BlockPercentile(lum, w, h, ink_block, 2.0);
  {
    Plane e = ink_blocks;
    for (int y = 0; y < e.h; ++y)
      for (int x = 0; x < e.w; ++x) {
        float m = 255.0f;
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx)
            m = std::min(m, ink_blocks.row(ClampI(y + dy, 0, e.h - 1))[ClampI(x + dx, 0, e.w - 1)]);
        e.row(y)[x] = m;
      }
    ink_blocks = std::move(e);
    Blur(&ink_blocks, 1.0);
  }
  std::vector<uint8_t> paper(npx), inklevel(npx);
  {
    Plane p = ResizeBilinear(paper_blocks, w, h);
    Plane i = ResizeBilinear(ink_blocks, w, h);
    for (size_t k = 0; k < npx; ++k) {
      paper[k] = ToU8(p.v[k]);
      inklevel[k] = ToU8(i.v[k]);
    }
  }

  MRC_STAGE("levels");
  // Noise of the paper: spread of the pixels that are close to the paper level.
  double sigma = 2.0;
  {
    int hist[23] = {0};
    size_t n = 0;
    for (size_t k = 0; k < npx; ++k) {
      const int d = static_cast<int>(lum[k]) - paper[k];
      if (d > -12 && d < 12) {
        ++hist[d + 11];
        ++n;
      }
    }
    if (n > 0) {
      auto quantile = [&](const int* hh, int bins, size_t total) {
        size_t acc = 0;
        for (int b = 0; b < bins; ++b) {
          acc += hh[b];
          if (acc * 2 >= total) return b;
        }
        return bins - 1;
      };
      const int med = quantile(hist, 23, n);
      int dev[23] = {0};
      for (int b = 0; b < 23; ++b) dev[std::abs(b - med)] += hist[b];
      sigma = 1.4826 * quantile(dev, 23, n);
    }
  }

  MRC_STAGE("noise");
  // A quick look before the expensive work, at half the resolution for scans of 200 DPI and
  // more. A page of text or line art is ink and paper, with next to nothing in between. A
  // picture is mostly in between: pixels clearly darker than the bright level around them
  // that are neither ink nor the soft edge of ink. An image with a fifth of its pixels in
  // between, with next to no ink, or with ink nearly everywhere would be turned down further
  // on anyway, after seconds of work. Flat areas of colour don't count as in between, since
  // the bright level follows them, and they are kept: the layers store them well.
  {
    const int k = params.dpi >= 200.0 ? 2 : 1;
    const int qw_ = w / k, qh_ = h / k;
    std::vector<uint8_t> small(static_cast<size_t>(qw_) * qh_), level(small.size()), dark(small.size());
    for (int y = 0; y < qh_; ++y) {
      for (int x = 0; x < qw_; ++x) {
        const size_t o = static_cast<size_t>(y) * k * w + static_cast<size_t>(x) * k;
        const size_t d = static_cast<size_t>(y) * qw_ + x;
        small[d] = k == 1 ? lum[o] : static_cast<uint8_t>((lum[o] + lum[o + 1] + lum[o + w] + lum[o + w + 1] + 2) >> 2);
        level[d] = paper[o];
        dark[d] = inklevel[o];
      }
    }
    const double qs = scale / k;
    const std::vector<uint8_t> lmin = DiskFilter(small, qw_, qh_, std::max(1, static_cast<int>(std::lround(2.0 * qs))), false);
    std::vector<uint8_t> quick(small.size());
    size_t ink = 0;
    for (size_t d = 0; d < small.size(); ++d) {
      const float P = level[d], depth = P - lmin[d];
      const float c_min = std::max(std::max(0.10f * P, 18.0f), std::max(static_cast<float>(5.0 * sigma), 0.12f * (P - dark[d])));
      quick[d] = (small[d] < P - 0.5f * depth && depth > c_min) ? 1 : 0;
      ink += quick[d];
    }
    if (ink < 0.003 * small.size() || ink > 0.60 * small.size()) return res;
    const std::vector<uint8_t> near_ink = DiskFilter(quick, qw_, qh_, std::max(1, static_cast<int>(std::lround(2.0 * qs))), true);
    const float between_min = static_cast<float>(std::max(24.0, 4.0 * sigma));
    size_t between = 0;
    for (size_t d = 0; d < small.size(); ++d)
      if (!near_ink[d] && static_cast<float>(level[d]) - small[d] > between_min) ++between;
    if (between > 0.20 * small.size()) return res;
  }
  MRC_STAGE("quick look");
  // Ink: darker than halfway between the paper and the darkest value of its own stroke.
  std::vector<uint8_t> lm = up == 2 ? Upsample2x(lum, w, h, 0.8) : lum;
  std::vector<uint8_t> mask(static_cast<size_t>(mw) * mh);
  {
    const int r = std::max(1, static_cast<int>(std::lround(2.0 * ms)));
    const std::vector<uint8_t> lmin = DiskFilter(lm, mw, mh, r, false);
    for (int y = 0; y < mh; ++y) {
      const size_t so = static_cast<size_t>(y / up) * w;
      const size_t mo = static_cast<size_t>(y) * mw;
      for (int x = 0; x < mw; ++x) {
        const float P = paper[so + x / up], I = inklevel[so + x / up];
        const float depth = P - lmin[mo + x];
        const float c_min = std::max(std::max(0.10f * P, 18.0f), std::max(static_cast<float>(5.0 * sigma), 0.12f * (P - I)));
        mask[mo + x] = (lm[mo + x] < P - 0.5f * depth && depth > c_min) ? 1 : 0;
      }
    }
  }

  MRC_STAGE("threshold");
  // Components. A speck is small and faint; small dark ones are dots and pieces of thin strokes.
  std::vector<int32_t> labels;
  const int n = Label(mask, mw, mh, &labels);
  std::vector<float> area(n + 1, 0.0f), dmax(n + 1, 0.0f), iref(n + 1, 0.0f);
  for (int y = 0; y < mh; ++y) {
    const size_t so = static_cast<size_t>(y / up) * w, mo = static_cast<size_t>(y) * mw;
    for (int x = 0; x < mw; ++x) {
      const int32_t l = labels[mo + x];
      if (!l) continue;
      const float P = paper[so + x / up];
      area[l] += 1.0f;
      dmax[l] = std::max(dmax[l], P - lm[mo + x]);
      iref[l] = std::max(iref[l], P - inklevel[so + x / up]);
    }
  }
  lm = std::vector<uint8_t>();
  mask = std::vector<uint8_t>();
  std::vector<uint8_t> valid(n + 1, 0);
  {
    const float speck = std::max(4.0f, static_cast<float>(std::lround(6.0 * ms * ms)));
    const float faint = static_cast<float>(std::lround(16.0 * ms * ms));
    for (int l = 1; l <= n; ++l)
      valid[l] = !((area[l] < speck && dmax[l] < 0.5f * iref[l]) || (area[l] < faint && dmax[l] < 0.3f * iref[l]));
  }

  MRC_STAGE("components");
  // At image resolution: how much of each pixel the ink covers (0..up*up) and whose it is.
  const int full = up * up;
  std::vector<uint8_t> cov(npx, 0);
  std::vector<int32_t> owner(npx, 0);
  for (int y = 0; y < mh; ++y) {
    const size_t so = static_cast<size_t>(y / up) * w, mo = static_cast<size_t>(y) * mw;
    for (int x = 0; x < mw; ++x) {
      const int32_t l = labels[mo + x];
      if (l && valid[l]) {
        ++cov[so + x / up];
        if (l > owner[so + x / up]) owner[so + x / up] = l;
      }
    }
  }

  MRC_STAGE("coverage");
  // Background: the pixels away from ink, averaged down, the holes filled in.
  const double bg_dpi = std::min(100.0, plain_dpi);
  const int f = std::max(1, static_cast<int>(std::lround(params.dpi / bg_dpi)));
  std::vector<uint8_t> far_from_ink(npx);
  {
    std::vector<uint8_t> cand(npx);
    for (size_t k = 0; k < npx; ++k) cand[k] = cov[k] ? 1 : 0;
    const std::vector<uint8_t> near = DiskFilter(cand, w, h, std::max(1, static_cast<int>(std::lround(3.0 * scale))), true);
    for (size_t k = 0; k < npx; ++k) far_from_ink[k] = near[k] ? 0 : 1;
  }
  const int bw = (w + f - 1) / f, bh = (h + f - 1) / f;
  auto build_background = [&](const std::vector<uint8_t>& use, const std::vector<uint8_t>* keep_sharp) {
    Plane wsum(bw, bh);
    std::vector<Plane> val(nc, Plane(bw, bh));
    for (int y = 0; y < h; ++y) {
      const size_t o = static_cast<size_t>(y) * w;
      float* wr = wsum.row(y / f);
      for (int x = 0; x < w; ++x) {
        if (!use[o + x]) continue;
        wr[x / f] += 1.0f;
        for (int c = 0; c < nc; ++c) val[c].row(y / f)[x / f] += img[(o + x) * nc + c];
      }
    }
    Plane wgt(bw, bh);
    for (size_t k = 0; k < wsum.v.size(); ++k) {
      for (int c = 0; c < nc; ++c) val[c].v[k] /= std::max(wsum.v[k], 1e-6f);
      wgt.v[k] = std::min(1.0f, wsum.v[k] / (f * f) * 4.0f);
    }
    PushPull(&val, wgt);
    std::vector<uint8_t> cells(static_cast<size_t>(bw) * bh * nc);
    for (int c = 0; c < nc; ++c) {
      Plane smooth = val[c];
      Blur(&smooth, 0.7);
      for (size_t k = 0; k < smooth.v.size(); ++k) {
        const bool sharp = keep_sharp && (*keep_sharp)[k];
        cells[k * nc + c] = ToU8(sharp ? val[c].v[k] : smooth.v[k]);
      }
    }
    return cells;
  };
  std::vector<uint8_t> bg_cells = build_background(far_from_ink, nullptr);
  std::vector<uint8_t> bg_jpeg, bg_dec;
  if (!codec.jpeg(bg_cells.data(), bw, bh, nc, params.background_quality, 1, &bg_jpeg, &bg_dec) ||
      bg_dec.size() != bg_cells.size()) {
    return res;
  }
  const std::vector<uint8_t> bg_full = UpsampleLayer(bg_dec, bw, bh, nc, f, w, h);

  MRC_STAGE("background");
  // Ink colour of each component. The scan spreads a stroke's ink over its soft edge; all the
  // ink within reach of a component is gathered onto the pixels of its mask, so a stroke keeps
  // the amount of ink it had, however wide the mask made it.
  std::vector<int32_t> zone = owner;
  {
    const int reach = std::max(1, static_cast<int>(std::lround(3.0 * scale)));
    std::vector<int32_t> frontier;
    frontier.reserve(npx / 8);
    for (size_t k = 0; k < npx; ++k)
      if (zone[k]) frontier.push_back(static_cast<int32_t>(k));
    std::vector<int32_t> next;
    for (int step = 1; step <= reach && !frontier.empty(); ++step) {
      next.clear();
      const bool diagonal = (step % 2) == 0;
      for (int32_t k : frontier) {
        const int x = k % w, y = k / w;
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            if ((!dx && !dy) || (!diagonal && dx && dy)) continue;
            const int xx = x + dx, yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
            const size_t q = static_cast<size_t>(yy) * w + xx;
            if (!zone[q]) {
              zone[q] = zone[k];
              next.push_back(static_cast<int32_t>(q));
            }
          }
        }
      }
      frontier.swap(next);
    }
  }
  std::vector<float> colour(static_cast<size_t>(n + 1) * nc, 0.0f);
  std::vector<float> own_px(n + 1, 0.0f);
  {
    std::vector<double> missing(static_cast<size_t>(n + 1) * nc, 0.0), bgsum(static_cast<size_t>(n + 1) * nc, 0.0), covsum(n + 1, 0.0);
    for (size_t k = 0; k < npx; ++k) {
      const int32_t z = zone[k];
      if (z)
        for (int c = 0; c < nc; ++c) missing[static_cast<size_t>(z) * nc + c] += static_cast<double>(bg_full[k * nc + c]) - img[k * nc + c];
      const int32_t o = owner[k];
      if (o) {
        own_px[o] += 1.0f;
        covsum[o] += cov[k];
        for (int c = 0; c < nc; ++c) bgsum[static_cast<size_t>(o) * nc + c] += static_cast<double>(bg_full[k * nc + c]) * cov[k];
      }
    }
    for (int l = 1; l <= n; ++l) {
      if (!valid[l] || covsum[l] <= 0) continue;
      const double a = area[l] / full;
      for (int c = 0; c < nc; ++c) {
        const double v = bgsum[static_cast<size_t>(l) * nc + c] / covsum[l] - missing[static_cast<size_t>(l) * nc + c] / std::max(a, 1e-6);
        colour[static_cast<size_t>(l) * nc + c] = static_cast<float>(std::min(255.0, std::max(0.0, v)));
      }
    }
  }

  MRC_STAGE("ink colours");
  // Ink colour layer: glyphs of one ink come out with slightly different colours, which is
  // noise, so they are evened out among neighbours of a similar colour.
  const int g = std::max(1, static_cast<int>(std::lround(params.dpi / std::min(75.0, plain_dpi))));
  const int gw = (w + g - 1) / g, gh = (h + g - 1) / g;
  std::vector<uint8_t> ink_cells(static_cast<size_t>(gw) * gh * nc);
  {
    Plane wsum(gw, gh);
    std::vector<Plane> val(nc, Plane(gw, gh));
    for (int y = 0; y < h; ++y) {
      const size_t o = static_cast<size_t>(y) * w;
      for (int x = 0; x < w; ++x) {
        const int32_t l = owner[o + x];
        if (!l) continue;
        const float c8 = cov[o + x];
        wsum.row(y / g)[x / g] += c8;
        for (int c = 0; c < nc; ++c) val[c].row(y / g)[x / g] += colour[static_cast<size_t>(l) * nc + c] * c8;
      }
    }
    Plane wgt(gw, gh);
    for (size_t k = 0; k < wsum.v.size(); ++k) {
      for (int c = 0; c < nc; ++c) val[c].v[k] /= std::max(wsum.v[k], 1e-6f);
      wgt.v[k] = std::min(1.0f, wsum.v[k]);
    }
    PushPull(&val, wgt);
    for (size_t k = 0; k < wsum.v.size(); ++k)
      for (int c = 0; c < nc; ++c) ink_cells[k * nc + c] = ToU8(val[c].v[k]);
    Bilateral(&ink_cells, gw, gh, nc, 24.0, 3.0);
    Bilateral(&ink_cells, gw, gh, nc, 24.0, 3.0);
  }
  std::vector<uint8_t> ink_jpeg, ink_dec;
  if (!codec.jpeg(ink_cells.data(), gw, gh, nc, params.ink_quality, 1, &ink_jpeg, &ink_dec) ||
      ink_dec.size() != ink_cells.size()) {
    return res;
  }
  const std::vector<uint8_t> ink_full = UpsampleLayer(ink_dec, gw, gh, nc, g, w, h);

  MRC_STAGE("ink layer");
  // What the layers show: background where there is no ink, ink colour where there is.
  auto shown = [&](size_t k, int c) {
    const float b = bg_full[k * nc + c];
    return b + (ink_full[k * nc + c] - b) * (static_cast<float>(cov[k]) / full);
  };

  // Tests for content that the layers lost, each on the pixels where it means something. The
  // rim of every glyph is left out of the first two: a hard edge can't match a soft one there.
  std::vector<uint8_t> solid(npx), outside, inside;
  for (size_t k = 0; k < npx; ++k) solid[k] = cov[k] * 2 > full ? 1 : 0;
  {
    const int band = std::max(1, static_cast<int>(std::lround(1.5 * scale)));
    outside = DiskFilter(solid, w, h, band, true);
    for (uint8_t& v : outside) v = v ? 0 : 1;
    inside = DiskFilter(solid, w, h, band, false);
  }
  // Coarse grid for the tests that look at areas a few letters wide.
  const int q = std::max(1, static_cast<int>(std::lround(2.0 * scale)));
  const int qw = (w + q - 1) / q, qh = (h + q - 1) / q;
  auto coarse = [&](const Plane& full_res, double sig) {
    Plane c = BlockSum(full_res.v.data(), w, h, q);
    Blur(&c, std::max(0.6, sig / q));
    return c;
  };
  std::vector<uint8_t> bad_paper(npx, 0), bad_ink(npx, 0);
  std::vector<uint8_t> bad_colour(static_cast<size_t>(qw) * qh, 0), bad_mass(static_cast<size_t>(qw) * qh, 0);
  {
    Plane ink_depth(w, h);  // how far the ink colour is from the background, times its coverage
    for (size_t k = 0; k < npx; ++k) {
      float d = 0;
      for (int c = 0; c < nc; ++c) d = std::max(d, std::fabs(static_cast<float>(bg_full[k * nc + c]) - ink_full[k * nc + c]));
      ink_depth.v[k] = d * cov[k] / full;
    }
    // Paper: pixels away from the mask against the scan, which finds marks the mask missed and
    // pictures. Next to dark ink the scan has halos (blur, JPEG ringing) that the paper layer
    // rightly leaves out, so a share of the ink depth nearby is tolerated.
    {
      Plane num(w, h), den(w, h);
      for (size_t k = 0; k < npx; ++k) {
        if (!outside[k]) continue;
        float d = 0;
        for (int c = 0; c < nc; ++c) d = std::max(d, std::fabs(img[k * nc + c] - shown(k, c)));
        num.v[k] = d;
        den.v[k] = 1.0f;
      }
      const double s1 = std::max(0.5, 1.0 * scale);
      Blur(&num, s1);
      Blur(&den, s1);
      Plane halo = coarse(ink_depth, std::max(1.0, 3.0 * scale));
      const float tau = static_cast<float>(std::max(10.0, 3.0 * sigma));
      for (int y = 0; y < h; ++y) {
        const size_t o = static_cast<size_t>(y) * w;
        const float* hr = halo.row(y / q);
        for (int x = 0; x < w; ++x) {
          if (!outside[o + x]) continue;
          const float d = num.v[o + x] / std::max(den.v[o + x], 1e-3f) - hr[x / q] / (q * q);
          if (d > tau) bad_paper[o + x] = 1;
        }
      }
    }
    // Ink interior: the tone over a few pixels, which finds ink that isn't one flat colour (a
    // photo cut into blobs). Pixel noise inside dark ink doesn't show and cancels in the blur.
    {
      Plane den(w, h);
      for (size_t k = 0; k < npx; ++k) den.v[k] = inside[k] ? 1.0f : 0.0f;
      const double si = std::max(0.8, 1.5 * scale);
      Blur(&den, si);
      Plane worst(w, h);
      for (int c = 0; c < nc; ++c) {
        Plane num(w, h);
        for (size_t k = 0; k < npx; ++k)
          if (inside[k]) num.v[k] = img[k * nc + c] - shown(k, c);
        Blur(&num, si);
        for (size_t k = 0; k < npx; ++k) worst.v[k] = std::max(worst.v[k], std::fabs(num.v[k]));
      }
      const float tau = static_cast<float>(std::max(12.0, 2.0 * sigma));
      for (size_t k = 0; k < npx; ++k) {
        if (!inside[k]) continue;
        const float d = worst.v[k] / std::max(den.v[k], 1e-3f) - 0.10f * ink_depth.v[k];
        if (d > tau) bad_ink[k] = 1;
      }
    }
    // Ink colour: the colour layer against the colour each component should have, over the
    // area of a few letters (for one small glyph the wanted colour is a noisy estimate). That
    // finds a word in another colour that was painted like its neighbours. Darker than the
    // scan is tolerated further than lighter: thin strokes come out sharper.
    {
      Plane cov_f(w, h);
      for (size_t k = 0; k < npx; ++k) cov_f.v[k] = static_cast<float>(cov[k]) / full;
      const double sc = std::max(1.0, 4.0 * scale);
      Plane den = coarse(cov_f, sc);
      std::vector<Plane> diff;
      for (int c = 0; c < nc; ++c) {
        Plane num(w, h);
        for (size_t k = 0; k < npx; ++k) {
          const int32_t l = owner[k];
          if (l) num.v[k] = (ink_full[k * nc + c] - colour[static_cast<size_t>(l) * nc + c]) * cov_f.v[k];
        }
        diff.push_back(coarse(num, sc));
      }
      for (size_t k = 0; k < den.v.size(); ++k) {
        float mean = 0, d[3] = {0, 0, 0};
        for (int c = 0; c < nc; ++c) {
          d[c] = diff[c].v[k] / std::max(den.v[k], 1e-3f * q * q);
          mean += d[c] / nc;
        }
        float hue = 0;
        for (int c = 0; c < nc; ++c) hue = std::max(hue, std::fabs(d[c] - mean));
        const float v = std::max(std::max(mean, 0.0f), std::max(-mean * 0.4f, hue * 1.4f));
        if (v > 20.0f) bad_colour[k] = 1;
      }
    }
    // Amount of ink over the area of a few letters, which finds strokes that came out much too
    // thin or too fat.
    {
      Plane worst(qw, qh);
      const double sm = std::max(1.0, 4.0 * scale);
      for (int c = 0; c < nc; ++c) {
        Plane num(w, h);
        for (size_t k = 0; k < npx; ++k) num.v[k] = img[k * nc + c] - shown(k, c);
        Plane cb = coarse(num, sm);
        for (size_t k = 0; k < cb.v.size(); ++k) worst.v[k] = std::max(worst.v[k], std::fabs(cb.v[k]) / (q * q));
      }
      const float tau = static_cast<float>(std::max(16.0, sigma));
      for (size_t k = 0; k < worst.v.size(); ++k) bad_mass[k] = worst.v[k] > tau ? 1 : 0;
    }
  }

  MRC_STAGE("tests");
  // Verdict per component: ink that isn't flat, has the wrong colour, or sits where the amount
  // of ink is off goes to the patches whole.
  std::vector<uint8_t> rejected(n + 1, 0);
  {
    std::vector<float> wrong(n + 1, 0.0f), off(n + 1, 0.0f);
    for (int y = 0; y < h; ++y) {
      const size_t o = static_cast<size_t>(y) * w, co = static_cast<size_t>(y / q) * qw;
      for (int x = 0; x < w; ++x) {
        const int32_t l = owner[o + x];
        if (!l) continue;
        if (bad_ink[o + x] || (bad_colour[co + x / q] && solid[o + x])) wrong[l] += 1.0f;
        if (bad_mass[co + x / q]) off[l] += 1.0f;
      }
    }
    for (int l = 1; l <= n; ++l)
      rejected[l] = valid[l] && (wrong[l] >= std::max(3.0f, 0.10f * own_px[l]) || off[l] >= std::max(4.0f, 0.25f * own_px[l]));
  }

  // Tiles of the patch atlas, in the resolution the patches are stored at.
  const double ps = plain_dpi >= params.dpi * 0.95 ? 1.0 : plain_dpi / params.dpi;
  const int pw = ps == 1.0 ? w : std::max(1, static_cast<int>(std::lround(w * ps)));
  const int ph = ps == 1.0 ? h : std::max(1, static_cast<int>(std::lround(h * ps)));
  const double psx = static_cast<double>(pw) / w, psy = static_cast<double>(ph) / h;
  const int tw = (pw + kTile - 1) / kTile, th = (ph + kTile - 1) / kTile;
  std::vector<int> tile_x(w), tile_y(h);
  for (int x = 0; x < w; ++x) tile_x[x] = std::min(tw - 1, static_cast<int>(x * psx) / kTile);
  for (int y = 0; y < h; ++y) tile_y[y] = std::min(th - 1, static_cast<int>(y * psy) / kTile);
  std::vector<uint8_t> tiles(static_cast<size_t>(tw) * th, 0);
  {
    const float tile_px = static_cast<float>((kTile / psx) * (kTile / psy));
    const float tmin = std::max(4.0f, std::floor(0.03f * tile_px));
    std::vector<float> lost(tiles.size(), 0.0f), mass(tiles.size(), 0.0f);
    for (int y = 0; y < h; ++y) {
      const size_t o = static_cast<size_t>(y) * w, co = static_cast<size_t>(y / q) * qw, to = static_cast<size_t>(tile_y[y]) * tw;
      for (int x = 0; x < w; ++x) {
        if (bad_paper[o + x]) lost[to + tile_x[x]] += 1.0f;
        if (!cov[o + x] && bad_mass[co + x / q]) mass[to + tile_x[x]] += 1.0f;
      }
    }
    // A missed mark gets a margin of one tile, so that a patch ends on paper.
    for (int ty = 0; ty < th; ++ty)
      for (int tx = 0; tx < tw; ++tx) {
        if (lost[static_cast<size_t>(ty) * tw + tx] < tmin) continue;
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const int yy = ty + dy, xx = tx + dx;
            if (yy >= 0 && xx >= 0 && yy < th && xx < tw) tiles[static_cast<size_t>(yy) * tw + xx] = 1;
          }
      }
    for (size_t k = 0; k < tiles.size(); ++k)
      if (mass[k] >= 2.0f * tmin) tiles[k] = 1;
  }
  // A component is either ink or in the patches, never half of each: the tiles of a rejected
  // component (with the soft edge around it) become patches, and a component with half of its
  // pixels in patches is rejected too.
  for (int pass = 0; pass < 4; ++pass) {
    for (int y = 0; y < h; ++y) {
      const size_t o = static_cast<size_t>(y) * w, to = static_cast<size_t>(tile_y[y]) * tw;
      for (int x = 0; x < w; ++x) {
        const int32_t z = zone[o + x];
        if (z && rejected[z]) tiles[to + tile_x[x]] = 1;
      }
    }
    std::vector<float> in_patch(n + 1, 0.0f);
    for (int y = 0; y < h; ++y) {
      const size_t o = static_cast<size_t>(y) * w, to = static_cast<size_t>(tile_y[y]) * tw;
      for (int x = 0; x < w; ++x) {
        const int32_t l = owner[o + x];
        if (l && tiles[to + tile_x[x]]) in_patch[l] += 1.0f;
      }
    }
    bool more = false;
    for (int l = 1; l <= n; ++l) {
      if (valid[l] && !rejected[l] && in_patch[l] >= 0.5f * own_px[l] && own_px[l] > 0) {
        rejected[l] = 1;
        more = true;
      }
    }
    if (!more) break;
  }
  std::vector<uint8_t> detail(npx);
  size_t detail_px = 0;
  for (int y = 0; y < h; ++y) {
    const size_t o = static_cast<size_t>(y) * w, to = static_cast<size_t>(tile_y[y]) * tw;
    for (int x = 0; x < w; ++x) {
      detail[o + x] = tiles[to + tile_x[x]];
      detail_px += detail[o + x];
    }
  }
  res.patch_share = static_cast<double>(detail_px) / npx;
  double kept_ink = 0;
  for (int l = 1; l <= n; ++l)
    if (valid[l] && !rejected[l]) kept_ink += area[l];
  // Not a page of text or line art: a photo, or an image with next to no ink.
  if (res.patch_share > params.max_patch_share || kept_ink < 0.002 * mw * mh) return res;

  MRC_STAGE("verdicts and tiles");
  // The mask, padded to the extent of the ink colour layer that the PDF stretches it over.
  res.mask_scale = up;
  res.mask_w = gw * g * up;
  res.mask_h = gh * g * up;
  {
    const int stride_bits = (res.mask_w + 7) / 8;
    std::vector<uint8_t> bits(static_cast<size_t>(stride_bits) * res.mask_h, 0);
    for (int y = 0; y < mh; ++y) {
      const int32_t* l = labels.data() + static_cast<size_t>(y) * mw;
      uint8_t* b = bits.data() + static_cast<size_t>(y) * stride_bits;
      for (int x = 0; x < mw; ++x)
        if (l[x] && valid[l[x]] && !rejected[l[x]]) b[x >> 3] |= static_cast<uint8_t>(0x80 >> (x & 7));
    }
    if (!codec.jbig2(bits.data(), res.mask_w, res.mask_h, stride_bits, &res.mask_jbig2) || res.mask_jbig2.empty()) return res;
  }
  labels = std::vector<int32_t>();

  MRC_STAGE("mask");
  // Under the patches the background carries the picture itself at low resolution, so that the
  // hairline between two patch rectangles shows a blurred copy of the same content, not paper.
  if (detail_px > 0) {
    std::vector<uint8_t> use(npx), sharp(static_cast<size_t>(bw) * bh, 0);
    for (int y = 0; y < h; ++y) {
      const size_t o = static_cast<size_t>(y) * w;
      for (int x = 0; x < w; ++x) {
        use[o + x] = far_from_ink[o + x] | detail[o + x];
        if (detail[o + x]) sharp[static_cast<size_t>(y / f) * bw + x / f] = 1;
      }
    }
    bg_cells = build_background(use, &sharp);
    if (!codec.jpeg(bg_cells.data(), bw, bh, nc, params.background_quality, 1, &bg_jpeg, nullptr)) return res;
  }

  if (detail_px > 0) {
    // At its border a patch fades into the clean background over a few pixels, except where it
    // holds the content it is there for, so that the noisy paper inside a patch doesn't end at
    // a visible edge.
    std::vector<uint8_t> content(npx, 0);
    for (int y = 0; y < h; ++y) {
      const size_t o = static_cast<size_t>(y) * w, co = static_cast<size_t>(y / q) * qw;
      for (int x = 0; x < w; ++x) {
        const int32_t l = owner[o + x];
        content[o + x] = bad_paper[o + x] || bad_ink[o + x] || (bad_colour[co + x / q] && solid[o + x]) || (l && rejected[l]);
      }
    }
    content = DiskFilter(content, w, h, std::max(2, static_cast<int>(std::lround(4.0 * scale))), true);
    // Distance to the edge of the patch area, by a 3-4 chamfer.
    std::vector<uint16_t> dist(npx);
    const uint16_t far = 60000;
    for (size_t k = 0; k < npx; ++k) dist[k] = detail[k] ? far : 0;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const size_t k = static_cast<size_t>(y) * w + x;
        if (!dist[k]) continue;
        uint32_t d = (x == 0 || y == 0) ? 3 : dist[k];
        if (x > 0) d = std::min<uint32_t>(d, dist[k - 1] + 3);
        if (y > 0) {
          d = std::min<uint32_t>(d, dist[k - w] + 3);
          if (x > 0) d = std::min<uint32_t>(d, dist[k - w - 1] + 4);
          if (x + 1 < w) d = std::min<uint32_t>(d, dist[k - w + 1] + 4);
        }
        dist[k] = static_cast<uint16_t>(std::min<uint32_t>(d, far));
      }
    for (int y = h - 1; y >= 0; --y)
      for (int x = w - 1; x >= 0; --x) {
        const size_t k = static_cast<size_t>(y) * w + x;
        if (!dist[k]) continue;
        uint32_t d = (x == w - 1 || y == h - 1) ? std::min<uint32_t>(dist[k], 3) : dist[k];
        if (x + 1 < w) d = std::min<uint32_t>(d, dist[k + 1] + 3);
        if (y + 1 < h) {
          d = std::min<uint32_t>(d, dist[k + w] + 3);
          if (x + 1 < w) d = std::min<uint32_t>(d, dist[k + w + 1] + 4);
          if (x > 0) d = std::min<uint32_t>(d, dist[k + w - 1] + 4);
        }
        dist[k] = static_cast<uint16_t>(d);
      }
    const float fade = static_cast<float>(std::max(2.0, 8.0 * scale)) * 3.0f;
    Plane alpha(w, h);
    for (size_t k = 0; k < npx; ++k) alpha.v[k] = content[k] ? 1.0f : std::min(1.0f, dist[k] / fade);
    dist = std::vector<uint16_t>();
    Blur(&alpha, 1.0);
    std::vector<uint8_t> patch_src(npx * nc);
    for (size_t k = 0; k < npx; ++k)
      for (int c = 0; c < nc; ++c) {
        const float b = bg_full[k * nc + c];
        patch_src[k * nc + c] = ToU8(b + (img[k * nc + c] - b) * alpha.v[k]);
      }
    alpha = Plane();
    if (ps != 1.0) patch_src = ResizeArea(patch_src, w, h, nc, pw, ph);

    // The patch tiles as rectangles: runs of tiles in a row, joined with the same run below.
    struct Run {
      int x0, y0, x1, y1;
    };
    std::vector<Run> rects;
    {
      std::vector<std::pair<std::pair<int, int>, size_t>> open, now;
      for (int ty = 0; ty < th; ++ty) {
        now.clear();
        const uint8_t* row = tiles.data() + static_cast<size_t>(ty) * tw;
        for (int tx = 0; tx < tw;) {
          if (!row[tx]) {
            ++tx;
            continue;
          }
          int e = tx;
          while (e < tw && row[e]) ++e;
          const std::pair<int, int> key(tx, e);
          size_t idx = rects.size();
          for (const auto& o : open)
            if (o.first == key) idx = o.second;
          if (idx == rects.size())
            rects.push_back({tx, ty, e, ty + 1});
          else
            rects[idx].y1 = ty + 1;
          now.push_back({key, idx});
          tx = e;
        }
        open.swap(now);
      }
    }
    // Shelves, tallest first. Each rectangle is stored with a gutter of half a tile of its real
    // surroundings: a viewer that scales the atlas blends every edge pixel with its neighbour,
    // which must then be the true neighbour and not another patch.
    std::sort(rects.begin(), rects.end(), [](const Run& a, const Run& b) { return (a.y1 - a.y0) > (b.y1 - b.y0); });
    long total = 0;
    int widest = 1;
    for (const Run& r : rects) {
      total += static_cast<long>(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
      widest = std::max(widest, r.x1 - r.x0 + 1);
    }
    const int aw = std::max(widest, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(total)) * 1.15)));
    std::vector<std::pair<int, int>> at(rects.size());
    std::vector<int> shelf_tops(1, 0);
    int cx = 0, cy = 0, shelf = 0;
    for (size_t i = 0; i < rects.size(); ++i) {
      const int rw = rects[i].x1 - rects[i].x0 + 1, rh = rects[i].y1 - rects[i].y0 + 1;
      if (cx + rw > aw) {
        cx = 0;
        cy += shelf;
        shelf = 0;
        shelf_tops.push_back(cy);
      }
      at[i] = {cx, cy};
      cx += rw;
      shelf = std::max(shelf, rh);
    }
    const int ah = cy + shelf;
    // Strips of whole shelves: up to 12 of them, none under a quarter of a megapixel unless
    // the atlas ends there.
    std::vector<int> strip_tops(1, 0);
    {
      const double atlas_px = static_cast<double>(aw) * ah * kTile * kTile;
      const double want = std::max(262144.0, atlas_px / 12.0);
      for (size_t k = 1; k < shelf_tops.size(); ++k) {
        const double px = static_cast<double>(aw) * (shelf_tops[k] - strip_tops.back()) * kTile * kTile;
        const double left = static_cast<double>(aw) * (ah - shelf_tops[k]) * kTile * kTile;
        if (px >= want && left >= want / 2) strip_tops.push_back(shelf_tops[k]);
      }
    }
    res.atlas_w = aw * kTile;
    res.atlas_h = ah * kTile;
    res.atlas_scale = ps;
    std::vector<uint8_t> atlas(static_cast<size_t>(res.atlas_w) * res.atlas_h * nc);
    {
      double mean[3] = {0, 0, 0};
      for (size_t k = 0; k < static_cast<size_t>(pw) * ph; ++k)
        for (int c = 0; c < nc; ++c) mean[c] += patch_src[k * nc + c];
      for (size_t k = 0; k < static_cast<size_t>(res.atlas_w) * res.atlas_h; ++k)
        for (int c = 0; c < nc; ++c) atlas[k * nc + c] = ToU8(static_cast<float>(mean[c] / (static_cast<double>(pw) * ph)));
    }
    for (size_t i = 0; i < rects.size(); ++i) {
      const Run& r = rects[i];
      const int pw_px = (r.x1 - r.x0 + 1) * kTile, ph_px = (r.y1 - r.y0 + 1) * kTile;
      for (int yy = 0; yy < ph_px; ++yy) {
        const int sy = ClampI(r.y0 * kTile - kGutter + yy, 0, ph - 1);
        uint8_t* d = atlas.data() + (static_cast<size_t>(at[i].second * kTile + yy) * res.atlas_w + at[i].first * kTile) * nc;
        const uint8_t* srow = patch_src.data() + static_cast<size_t>(sy) * pw * nc;
        for (int xx = 0; xx < pw_px; ++xx) {
          const int sx = ClampI(r.x0 * kTile - kGutter + xx, 0, pw - 1);
          for (int c = 0; c < nc; ++c) d[xx * nc + c] = srow[sx * nc + c];
        }
      }
      Patch p;
      p.x0 = r.x0 * kTile / psx;
      p.y0 = r.y0 * kTile / psy;
      p.x1 = std::min<double>(w, r.x1 * kTile / psx);
      p.y1 = std::min<double>(h, r.y1 * kTile / psy);
      p.atlas_x = at[i].first * kTile + kGutter;
      p.atlas_y = at[i].second * kTile + kGutter;
      p.strip = static_cast<int>(std::upper_bound(strip_tops.begin(), strip_tops.end(), at[i].second) - strip_tops.begin()) - 1;
      res.patches.push_back(p);
    }
    for (size_t k = 0; k < strip_tops.size(); ++k) {
      Result::Strip strip;
      strip.y = strip_tops[k] * kTile;
      strip.h = (k + 1 < strip_tops.size() ? strip_tops[k + 1] * kTile : res.atlas_h) - strip.y;
      if (!codec.jpeg(atlas.data() + static_cast<size_t>(strip.y) * res.atlas_w * nc, res.atlas_w, strip.h, nc,
                      params.plain_quality, params.plain_subsample, &strip.jpeg, nullptr)) {
        res.atlas_strips.clear();
        return res;
      }
      res.atlas_strips.push_back(std::move(strip));
    }
  }

  MRC_STAGE("patches");
  res.background_jpeg = std::move(bg_jpeg);
  res.background_w = bw;
  res.background_h = bh;
  res.background_step = f;
  res.ink_jpeg = std::move(ink_jpeg);
  res.ink_w = gw;
  res.ink_h = gh;
  res.ink_step = g;
  size_t atlas_bytes = 0;
  for (const Result::Strip& strip : res.atlas_strips) atlas_bytes += strip.jpeg.size() + 160;
  res.total_bytes = res.background_jpeg.size() + res.ink_jpeg.size() + res.mask_jbig2.size() + atlas_bytes + 700 + 40 * res.patches.size();
  res.ok = true;
  return res;
}

}  // namespace paper_mrc
