// LandscapizeCore.h
// Host-independent image processing for the Landscapize effect.
//
// Takes a frame that contains a portrait video (either pillarboxed with
// transparent sides, or a known aspect ratio centred in the frame) and
// produces a full frame where:
//   * the background is the same video, scaled to cover the frame and
//     Gaussian-blurred (separate X / Y amounts), optionally dimmed;
//   * the foreground is the video again, optionally zoomed / re-framed
//     (focus point), resized and positioned anywhere in the frame.
//
// All coordinates in this file are "top-down" (row 0 = top of the picture)
// unless stated otherwise; OFX images are bottom-up and converted on access.

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

namespace lz {

enum class Depth { Byte, Short, Float };

// Description of a host image (OFX conventions: y up, bounds x2/y2 exclusive,
// rowBytes may be negative).
struct ImageDesc {
    void* data = nullptr;
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    int rowBytes = 0;
    int nComp = 4;          // 4 = RGBA, 3 = RGB
    Depth depth = Depth::Byte;

    int width() const { return x2 - x1; }
    int height() const { return y2 - y1; }
};

enum DetectMode { DetectAuto = 0, DetectAspect = 1, DetectWholeFrame = 2 };

struct Params {
    // Foreground (the sharp portrait panel)
    double fgZoom = 1.0;     // scales the whole picture about the focus point (<1 shrinks)
    double fgFocusX = 0.5;   // 0..1, point of the picture that stays put when zooming (0 = left)
    double fgFocusY = 0.5;   // 0..1 (0 = top)
    double fgPosX = 0.5;     // 0..1, panel centre in the frame (0 = left)
    double fgPosY = 0.5;     // 0..1 (0 = top)
    double fgScale = 1.0;    // panel height as a fraction of frame height

    // Background (blurred fill)
    double blurX = 40.0;     // 0..100, 100 => sigma = 10% of frame height
    double blurY = 40.0;
    double bgZoom = 1.0;     // >= 1, extra zoom on top of "cover" scaling
    double bgBrightness = 1.0;

    // Source detection
    int detectMode = DetectAuto;
    double sourceAspect = 9.0 / 16.0;  // width / height, used by DetectAspect and Auto fallback
};

struct Rect {  // top-down, [x0,x1) x [y0,y1)
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int w() const { return x1 - x0; }
    int h() const { return y1 - y0; }
};

// ---------------------------------------------------------------------------
// Utilities

template <class F>
inline void parallelFor(int n, F&& f) {
    if (n <= 0) return;
    unsigned hc = std::thread::hardware_concurrency();
    if (hc == 0) hc = 4;
    const int nThreads = (int)std::min<unsigned>(hc, (unsigned)std::max(1, n / 4));
    if (nThreads <= 1) {
        for (int i = 0; i < n; ++i) f(i);
        return;
    }
    std::atomic<int> next{0};
    const int chunk = std::max(1, n / (nThreads * 8));
    auto worker = [&] {
        for (;;) {
            const int s = next.fetch_add(chunk);
            if (s >= n) break;
            const int e = std::min(n, s + chunk);
            for (int i = s; i < e; ++i) f(i);
        }
    };
    std::vector<std::thread> threads;
    threads.reserve(nThreads - 1);
    for (int t = 1; t < nThreads; ++t) threads.emplace_back(worker);
    worker();
    for (auto& t : threads) t.join();
}

template <class T>
inline T clampv(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Float RGBA image, top-down, tightly packed.
struct FloatImage {
    int w = 0, h = 0;
    std::vector<float> px;
    void resize(int W, int H) { w = W; h = H; px.assign((size_t)W * H * 4, 0.0f); }
    float* row(int y) { return px.data() + (size_t)y * w * 4; }
    const float* row(int y) const { return px.data() + (size_t)y * w * 4; }
};

inline int bytesPerComp(Depth d) { return d == Depth::Byte ? 1 : (d == Depth::Short ? 2 : 4); }

// Address of pixel at top-down (col, row) of an image (col/row relative to bounds).
inline char* pixelPtr(const ImageDesc& im, int col, int row) {
    const int y = im.y2 - 1 - row;  // OFX is bottom-up
    return (char*)im.data + (ptrdiff_t)(y - im.y1) * im.rowBytes +
           (ptrdiff_t)col * im.nComp * bytesPerComp(im.depth);
}

inline float readComp(Depth d, const char* p, int c) {
    switch (d) {
        case Depth::Byte: return ((const uint8_t*)p)[c] * (1.0f / 255.0f);
        case Depth::Short: return ((const uint16_t*)p)[c] * (1.0f / 65535.0f);
        default: return ((const float*)p)[c];
    }
}

// Read `count` pixels of top-down row `row` starting at column `col` into RGBA floats.
inline void readRow(const ImageDesc& im, int col, int row, int count, float* out) {
    const char* p = pixelPtr(im, col, row);
    const int nc = im.nComp;
    const int stride = nc * bytesPerComp(im.depth);
    for (int i = 0; i < count; ++i, p += stride, out += 4) {
        out[0] = readComp(im.depth, p, 0);
        out[1] = readComp(im.depth, p, nc > 1 ? 1 : 0);
        out[2] = readComp(im.depth, p, nc > 2 ? 2 : 0);
        out[3] = nc >= 4 ? readComp(im.depth, p, 3) : 1.0f;
    }
}

inline void writeRow(const ImageDesc& im, int col, int row, int count, const float* in) {
    char* p = pixelPtr(im, col, row);
    const int nc = std::min(im.nComp, 4);
    switch (im.depth) {
        case Depth::Byte: {
            uint8_t* d = (uint8_t*)p;
            for (int i = 0; i < count; ++i, in += 4, d += im.nComp)
                for (int c = 0; c < nc; ++c)
                    d[c] = (uint8_t)(clampv(in[c], 0.0f, 1.0f) * 255.0f + 0.5f);
            break;
        }
        case Depth::Short: {
            uint16_t* d = (uint16_t*)p;
            for (int i = 0; i < count; ++i, in += 4, d += im.nComp)
                for (int c = 0; c < nc; ++c)
                    d[c] = (uint16_t)(clampv(in[c], 0.0f, 1.0f) * 65535.0f + 0.5f);
            break;
        }
        default: {
            float* d = (float*)p;
            for (int i = 0; i < count; ++i, in += 4, d += im.nComp)
                for (int c = 0; c < nc; ++c) d[c] = in[c];
            break;
        }
    }
}

// Bilinear sample with clamp-to-edge. (x, y) are in pixel-centre coordinates:
// pixel i has its centre at i.
inline void sampleBilinear(const FloatImage& im, double x, double y, float out[4]) {
    x = clampv(x, 0.0, (double)(im.w - 1));
    y = clampv(y, 0.0, (double)(im.h - 1));
    const int x0 = (int)x, y0 = (int)y;
    const int x1 = std::min(x0 + 1, im.w - 1), y1 = std::min(y0 + 1, im.h - 1);
    const float fx = (float)(x - x0), fy = (float)(y - y0);
    const float* a = im.row(y0) + x0 * 4;
    const float* b = im.row(y0) + x1 * 4;
    const float* c = im.row(y1) + x0 * 4;
    const float* d = im.row(y1) + x1 * 4;
    for (int k = 0; k < 4; ++k) {
        const float top = a[k] + (b[k] - a[k]) * fx;
        const float bot = c[k] + (d[k] - c[k]) * fx;
        out[k] = top + (bot - top) * fy;
    }
}

// ---------------------------------------------------------------------------
// Source detection

inline float readAlpha(const ImageDesc& im, int col, int row) {
    return readComp(im.depth, pixelPtr(im, col, row), 3);
}

inline Rect aspectRect(int W, int H, double aspect) {
    Rect r{0, 0, W, H};
    if (aspect > 0.0 && W > H * aspect + 1.0) {
        const int cw = std::max(1, (int)std::lround(H * aspect));
        r.x0 = (W - cw) / 2;
        r.x1 = r.x0 + cw;
    }
    return r;
}

// Finds the rectangle of the source frame that holds the picture.
// Returns false if the frame is completely transparent (nothing to show).
inline bool detectContent(const ImageDesc& src, const Params& p, Rect& out) {
    const int W = src.width(), H = src.height();
    if (W <= 0 || H <= 0) return false;

    if (p.detectMode == DetectWholeFrame) {
        out = Rect{0, 0, W, H};
        return true;
    }

    if (p.detectMode == DetectAuto && src.nComp >= 4) {
        const float thr = 0.5f;
        // Profiles of max alpha per column (sampled rows) and per row (sampled columns).
        const int rowStep = std::max(1, H / 256);
        const int colStep = std::max(1, W / 256);
        std::vector<float> colMax(W, 0.0f), rowMax(H, 0.0f);
        for (int r = 0; r < H; r += rowStep)
            for (int c = 0; c < W; ++c) colMax[c] = std::max(colMax[c], readAlpha(src, c, r));
        for (int c = 0; c < W; c += colStep)
            for (int r = 0; r < H; ++r) rowMax[r] = std::max(rowMax[r], readAlpha(src, c, r));

        int left = 0, right = W, top = 0, bottom = H;
        while (left < W && colMax[left] <= thr) ++left;
        while (right > left && colMax[right - 1] <= thr) --right;
        while (top < H && rowMax[top] <= thr) ++top;
        while (bottom > top && rowMax[bottom - 1] <= thr) --bottom;

        if (left >= right || top >= bottom) return false;  // fully transparent frame

        const bool fillsFrame = left == 0 && top == 0 && right == W && bottom == H;
        if (!fillsFrame) {
            // Step one pixel inside any edge that borders transparency, so that
            // anti-aliased (partially transparent) edge pixels don't leak in.
            if (left > 0 && right - left > 2) ++left;
            if (right < W && right - left > 2) --right;
            if (top > 0 && bottom - top > 2) ++top;
            if (bottom < H && bottom - top > 2) --bottom;
            out = Rect{left, top, right, bottom};
            return true;
        }
        // Opaque, frame-filling picture: fall back to the aspect-ratio rule
        // (handles baked-in black bars and native portrait frames).
    }

    out = aspectRect(W, H, p.sourceAspect);
    return true;
}

// ---------------------------------------------------------------------------
// Background helpers

inline std::vector<float> gaussianKernel(double sigma) {
    if (sigma < 0.25) return {1.0f};
    const int r = (int)std::ceil(3.0 * sigma);
    std::vector<float> k(2 * r + 1);
    double sum = 0.0;
    for (int i = -r; i <= r; ++i) {
        const double v = std::exp(-(double)i * i / (2.0 * sigma * sigma));
        k[i + r] = (float)v;
        sum += v;
    }
    for (auto& v : k) v = (float)(v / sum);
    return k;
}

// Box-average downsample by integer factors (partial edge blocks averaged over what exists).
inline void boxDownsample(const FloatImage& in, int fx, int fy, FloatImage& out) {
    const int ow = (in.w + fx - 1) / fx, oh = (in.h + fy - 1) / fy;
    out.resize(ow, oh);
    parallelFor(oh, [&](int oy) {
        const int sy0 = oy * fy, sy1 = std::min(in.h, sy0 + fy);
        float* o = out.row(oy);
        for (int ox = 0; ox < ow; ++ox) {
            const int sx0 = ox * fx, sx1 = std::min(in.w, sx0 + fx);
            float acc[4] = {0, 0, 0, 0};
            for (int sy = sy0; sy < sy1; ++sy) {
                const float* s = in.row(sy) + sx0 * 4;
                for (int sx = sx0; sx < sx1; ++sx, s += 4)
                    for (int k = 0; k < 4; ++k) acc[k] += s[k];
            }
            const float inv = 1.0f / (float)((sy1 - sy0) * (sx1 - sx0));
            for (int k = 0; k < 4; ++k) o[ox * 4 + k] = acc[k] * inv;
        }
    });
}

// Separable Gaussian blur, clamp-to-edge.
inline void gaussianBlur(FloatImage& img, double sigmaX, double sigmaY) {
    const int W = img.w, H = img.h;
    FloatImage tmp;
    const std::vector<float> kx = gaussianKernel(sigmaX);
    if (kx.size() > 1) {
        tmp.resize(W, H);
        const int r = (int)kx.size() / 2;
        parallelFor(H, [&](int y) {
            const float* s = img.row(y);
            float* d = tmp.row(y);
            for (int x = 0; x < W; ++x) {
                float acc[4] = {0, 0, 0, 0};
                for (int i = -r; i <= r; ++i) {
                    const float w = kx[i + r];
                    const float* p = s + clampv(x + i, 0, W - 1) * 4;
                    for (int k = 0; k < 4; ++k) acc[k] += w * p[k];
                }
                for (int k = 0; k < 4; ++k) d[x * 4 + k] = acc[k];
            }
        });
        img.px.swap(tmp.px);
    }
    const std::vector<float> ky = gaussianKernel(sigmaY);
    if (ky.size() > 1) {
        tmp.resize(W, H);
        const int r = (int)ky.size() / 2;
        parallelFor(H, [&](int y) {
            float* d = tmp.row(y);
            for (int i = -r; i <= r; ++i) {
                const float w = ky[i + r];
                const float* s = img.row(clampv(y + i, 0, H - 1));
                for (int x = 0; x < W * 4; ++x) d[x] += w * s[x];
            }
        });
        img.px.swap(tmp.px);
    }
}

// ---------------------------------------------------------------------------
// Main entry point.
//
// src/dst: host images (their bounds may differ, e.g. when the source is only
//          the clip's footprint inside the project frame).
// frame:   the layout frame -- normally the project frame -- in host pixel
//          coords (x1, y1, x2, y2), y up. The output is laid out relative to it.
// window:  render window in host pixel coords, y up.
// shouldAbort: optional, polled between stages.
// detectedOut: optional, receives the detected picture rect (src top-down coords).
// Returns false if aborted.

inline bool process(const ImageDesc& src, const ImageDesc& dst, const int frame[4],
                    const int window[4], const Params& p,
                    const std::function<bool()>& shouldAbort = {}, Rect* detectedOut = nullptr) {
    const int W = frame[2] - frame[0], H = frame[3] - frame[1];
    if (W <= 0 || H <= 0) return true;

    // Clip render window to destination bounds.
    const int wx1 = std::max(window[0], dst.x1), wx2 = std::min(window[2], dst.x2);
    const int wy1 = std::max(window[1], dst.y1), wy2 = std::min(window[3], dst.y2);
    if (wx1 >= wx2 || wy1 >= wy2) return true;
    const int dstCol0 = wx1 - dst.x1, cols = wx2 - wx1;
    const int rows = wy2 - wy1;
    // Row i of the window (i = 0 at the top) is host row y = wy2 - 1 - i.
    auto dstRowOf = [&](int i) { return dst.y2 - 1 - (wy2 - 1 - i); };   // dst top-down row
    auto frameRowOf = [&](int i) { return frame[3] - 1 - (wy2 - 1 - i); };  // frame top-down row
    const int frameCol0 = wx1 - frame[0];

    auto fillTransparent = [&] {
        std::vector<float> zero((size_t)cols * 4, 0.0f);
        for (int i = 0; i < rows; ++i) writeRow(dst, dstCol0, dstRowOf(i), cols, zero.data());
    };

    Rect cr;
    if (!src.data || !detectContent(src, p, cr)) {
        if (detectedOut) *detectedOut = Rect{};
        fillTransparent();
        return true;
    }
    if (detectedOut) *detectedOut = cr;

    // 1. Copy the picture region into a float buffer.
    FloatImage content;
    content.resize(cr.w(), cr.h());
    parallelFor(content.h, [&](int r) { readRow(src, cr.x0, cr.y0 + r, content.w, content.row(r)); });
    if (shouldAbort && shouldAbort()) return false;

    const double cw = content.w, ch = content.h;

    // 2. Background: cover-fit + Gaussian blur, computed at reduced resolution.
    const double bgScale = std::max(W / cw, H / ch) * std::max(1.0, p.bgZoom);
    const double sigOutX = std::max(0.0, p.blurX) / 100.0 * 0.1 * H;  // output pixels
    const double sigOutY = std::max(0.0, p.blurY) / 100.0 * 0.1 * H;
    const double sigCX = sigOutX / bgScale, sigCY = sigOutY / bgScale;  // content pixels
    const int fx = std::max(1, (int)std::floor(sigCX / 3.0));
    const int fy = std::max(1, (int)std::floor(sigCY / 3.0));

    FloatImage small;
    const FloatImage* bg = &content;
    if (fx > 1 || fy > 1 || sigCX >= 0.25 || sigCY >= 0.25) {
        if (fx > 1 || fy > 1) {
            boxDownsample(content, fx, fy, small);
        } else {
            small = content;
        }
        // Remaining blur in small-image pixels; subtract the variance already
        // introduced by the box prefilter (1/12) and bilinear upsampling (1/6).
        auto adj = [](double sigma, int f) {
            if (f <= 1) return sigma;
            const double v = sigma * sigma - 1.0 / 12.0 - 1.0 / 6.0;
            return v > 0.0 ? std::sqrt(v) : 0.0;
        };
        gaussianBlur(small, adj(sigCX / fx, fx), adj(sigCY / fy, fy));
        bg = &small;
        if (shouldAbort && shouldAbort()) return false;
    }
    const float bright = (float)std::max(0.0, p.bgBrightness);

    // 3. Foreground panel geometry (output pixels, top-down).
    // The panel is the whole picture (never cropped). At zoom 1 it is
    // fgScale x frame height, centred on fgPos. Zoom then scales it about the
    // focus point, so whatever is at the focus stays put on screen.
    const double baseH = std::max(1.0, H * std::max(0.01, p.fgScale));
    const double baseW = baseH * cw / ch;
    const double focX = clampv(p.fgFocusX, 0.0, 1.0), focY = clampv(p.fgFocusY, 0.0, 1.0);
    const double anchorX = p.fgPosX * W + (focX - 0.5) * baseW;
    const double anchorY = p.fgPosY * H + (focY - 0.5) * baseH;
    const double zoom = std::max(0.01, p.fgZoom);
    const double panelW = baseW * zoom, panelH = baseH * zoom;
    const double pL = anchorX - focX * panelW, pR = pL + panelW;
    const double pT = anchorY - focY * panelH, pB = pT + panelH;

    // When the picture is shown smaller than its source size, sample a
    // box-filtered copy to avoid aliasing / shimmering.
    const int fgF = std::max(1, (int)std::floor(std::min(cw / panelW, ch / panelH)));
    FloatImage fgSmall;
    const FloatImage* fgImg = &content;
    if (fgF > 1) {
        boxDownsample(content, fgF, fgF, fgSmall);
        fgImg = &fgSmall;
    }
    const double kx = cw / panelW / fgF, ky = ch / panelH / fgF;  // fg-image px per output px

    // 4. Compose.
    parallelFor(rows, [&](int i) {
        const int r = frameRowOf(i);  // geometry is in frame coordinates
        std::vector<float> line((size_t)cols * 4);
        const double yc = r + 0.5;
        const double bgY = ((yc - H * 0.5) / bgScale + ch * 0.5) / fy - 0.5;
        const double covY = clampv(std::min(r + 1.0, pB) - std::max((double)r, pT), 0.0, 1.0);
        const double fgY = (yc - pT) * ky - 0.5;

        for (int j = 0; j < cols; ++j) {
            const int c = frameCol0 + j;
            const double xc = c + 0.5;
            float* o = &line[(size_t)j * 4];

            float b[4];
            sampleBilinear(*bg, ((xc - W * 0.5) / bgScale + cw * 0.5) / fx - 0.5, bgY, b);
            o[0] = b[0] * bright;
            o[1] = b[1] * bright;
            o[2] = b[2] * bright;
            o[3] = 1.0f;

            if (covY > 0.0) {
                const double covX = clampv(std::min(c + 1.0, pR) - std::max((double)c, pL), 0.0, 1.0);
                if (covX > 0.0) {
                    float f[4];
                    sampleBilinear(*fgImg, (xc - pL) * kx - 0.5, fgY, f);
                    const float a = (float)(covX * covY) * clampv(f[3], 0.0f, 1.0f);
                    for (int k = 0; k < 3; ++k) o[k] = f[k] * a + o[k] * (1.0f - a);
                }
            }
        }
        writeRow(dst, dstCol0, dstRowOf(i), cols, line.data());
    });
    return true;
}

}  // namespace lz
