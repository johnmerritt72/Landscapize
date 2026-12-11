// host_test.cpp
// A minimal mock OFX host: loads Landscapize.ofx, runs describe / describeInContext,
// creates an instance and renders synthetic frames to BMP files for inspection.
//
// Usage: host_test <path-to-Landscapize.ofx> <output-dir>

#include <windows.h>

#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ofxCore.h"
#include "ofxImageEffect.h"
#include "ofxParam.h"
#include "ofxProperty.h"

// ---------------------------------------------------------------------------
// Property sets

struct Val {
    std::string s;
    double d = 0;
    int i = 0;
    void* p = nullptr;
};
struct PropSet {
    std::map<std::string, std::vector<Val>> props;
    Val& at(const char* name, int index) {
        auto& v = props[name];
        if ((int)v.size() <= index) v.resize(index + 1);
        return v[index];
    }
    const Val* get(const char* name, int index) const {
        auto it = props.find(name);
        if (it == props.end() || index < 0 || index >= (int)it->second.size()) return nullptr;
        return &it->second[index];
    }
};
static PropSet* PS(OfxPropertySetHandle h) { return (PropSet*)h; }

static OfxStatus pSetPointer(OfxPropertySetHandle h, const char* n, int i, void* v) { PS(h)->at(n, i).p = v; return kOfxStatOK; }
static OfxStatus pSetString(OfxPropertySetHandle h, const char* n, int i, const char* v) { PS(h)->at(n, i).s = v ? v : ""; return kOfxStatOK; }
static OfxStatus pSetDouble(OfxPropertySetHandle h, const char* n, int i, double v) { PS(h)->at(n, i).d = v; return kOfxStatOK; }
static OfxStatus pSetInt(OfxPropertySetHandle h, const char* n, int i, int v) { auto& x = PS(h)->at(n, i); x.i = v; x.d = v; return kOfxStatOK; }
static OfxStatus pSetPointerN(OfxPropertySetHandle h, const char* n, int c, void* const* v) { for (int i = 0; i < c; ++i) pSetPointer(h, n, i, v[i]); return kOfxStatOK; }
static OfxStatus pSetStringN(OfxPropertySetHandle h, const char* n, int c, const char* const* v) { for (int i = 0; i < c; ++i) pSetString(h, n, i, v[i]); return kOfxStatOK; }
static OfxStatus pSetDoubleN(OfxPropertySetHandle h, const char* n, int c, const double* v) { for (int i = 0; i < c; ++i) pSetDouble(h, n, i, v[i]); return kOfxStatOK; }
static OfxStatus pSetIntN(OfxPropertySetHandle h, const char* n, int c, const int* v) { for (int i = 0; i < c; ++i) pSetInt(h, n, i, v[i]); return kOfxStatOK; }
static OfxStatus pGetPointer(OfxPropertySetHandle h, const char* n, int i, void** v) { auto x = PS(h)->get(n, i); if (!x) return kOfxStatErrUnknown; *v = x->p; return kOfxStatOK; }
static OfxStatus pGetString(OfxPropertySetHandle h, const char* n, int i, char** v) { auto x = PS(h)->get(n, i); if (!x) return kOfxStatErrUnknown; *v = (char*)x->s.c_str(); return kOfxStatOK; }
static OfxStatus pGetDouble(OfxPropertySetHandle h, const char* n, int i, double* v) { auto x = PS(h)->get(n, i); if (!x) return kOfxStatErrUnknown; *v = x->d; return kOfxStatOK; }
static OfxStatus pGetInt(OfxPropertySetHandle h, const char* n, int i, int* v) { auto x = PS(h)->get(n, i); if (!x) return kOfxStatErrUnknown; *v = x->i; return kOfxStatOK; }
static OfxStatus pGetPointerN(OfxPropertySetHandle h, const char* n, int c, void** v) { for (int i = 0; i < c; ++i) if (pGetPointer(h, n, i, v + i)) return kOfxStatErrUnknown; return kOfxStatOK; }
static OfxStatus pGetStringN(OfxPropertySetHandle h, const char* n, int c, char** v) { for (int i = 0; i < c; ++i) if (pGetString(h, n, i, v + i)) return kOfxStatErrUnknown; return kOfxStatOK; }
static OfxStatus pGetDoubleN(OfxPropertySetHandle h, const char* n, int c, double* v) { for (int i = 0; i < c; ++i) if (pGetDouble(h, n, i, v + i)) return kOfxStatErrUnknown; return kOfxStatOK; }
static OfxStatus pGetIntN(OfxPropertySetHandle h, const char* n, int c, int* v) { for (int i = 0; i < c; ++i) if (pGetInt(h, n, i, v + i)) return kOfxStatErrUnknown; return kOfxStatOK; }
static OfxStatus pReset(OfxPropertySetHandle, const char*) { return kOfxStatOK; }
static OfxStatus pGetDimension(OfxPropertySetHandle h, const char* n, int* c) {
    auto it = PS(h)->props.find(n);
    if (it == PS(h)->props.end()) return kOfxStatErrUnknown;
    *c = (int)it->second.size();
    return kOfxStatOK;
}

// ---------------------------------------------------------------------------
// Parameters

struct Param {
    std::string type, name;
    PropSet props;
    std::map<double, double> keys;  // animation: time -> value (linear)
    bool hasValue = false;
    double value = 0;
};
struct ParamSet {
    std::vector<std::unique_ptr<Param>> list;
    Param* find(const std::string& n) {
        for (auto& p : list) if (p->name == n) return p.get();
        return nullptr;
    }
};

static double paramValue(Param* p, double t) {
    if (!p->keys.empty()) {
        auto hi = p->keys.lower_bound(t);
        if (hi == p->keys.begin()) return hi->second;
        if (hi == p->keys.end()) return std::prev(hi)->second;
        auto lo = std::prev(hi);
        const double a = (t - lo->first) / (hi->first - lo->first);
        return lo->second + (hi->second - lo->second) * a;
    }
    if (p->hasValue) return p->value;
    auto d = p->props.get(kOfxParamPropDefault, 0);
    if (!d) return 0;
    return p->type == kOfxParamTypeDouble ? d->d : d->i;
}

static int gUndefinedParamQueries = 0;

static OfxStatus prDefine(OfxParamSetHandle ps, const char* type, const char* name, OfxPropertySetHandle* props) {
    auto set = (ParamSet*)ps;
    if (set->find(name)) {
        printf("  !! duplicate param %s\n", name);
        return kOfxStatErrExists;
    }
    auto p = std::make_unique<Param>();
    p->type = type;
    p->name = name;
    if (props) *props = (OfxPropertySetHandle)&p->props;
    set->list.push_back(std::move(p));
    return kOfxStatOK;
}
static OfxStatus prGetHandle(OfxParamSetHandle ps, const char* name, OfxParamHandle* h, OfxPropertySetHandle* props) {
    Param* p = ((ParamSet*)ps)->find(name);
    if (!p) {
        ++gUndefinedParamQueries;
        return kOfxStatErrUnknown;
    }
    *h = (OfxParamHandle)p;
    if (props) *props = (OfxPropertySetHandle)&p->props;
    return kOfxStatOK;
}
static OfxStatus prGetValueAtTime(OfxParamHandle h, OfxTime t, ...) {
    Param* p = (Param*)h;
    va_list ap;
    va_start(ap, t);
    if (p->type == kOfxParamTypeDouble) *va_arg(ap, double*) = paramValue(p, t);
    else if (p->type == kOfxParamTypeChoice || p->type == kOfxParamTypeInteger) *va_arg(ap, int*) = (int)paramValue(p, t);
    else { va_end(ap); return kOfxStatErrUnsupported; }
    va_end(ap);
    return kOfxStatOK;
}
static OfxStatus prGetValue(OfxParamHandle h, ...) {
    Param* p = (Param*)h;
    va_list ap;
    va_start(ap, h);
    if (p->type == kOfxParamTypeDouble) *va_arg(ap, double*) = paramValue(p, 0);
    else *va_arg(ap, int*) = (int)paramValue(p, 0);
    va_end(ap);
    return kOfxStatOK;
}

// ---------------------------------------------------------------------------
// Image effect

struct Image {
    int w = 0, h = 0, nComp = 4;
    int ox = 0, oy = 0;  // bounds offset (pixel coords)
    std::string depth = kOfxBitDepthByte;
    bool negativeRowBytes = false;
    std::vector<unsigned char> buf;
    int bpc() const { return depth == kOfxBitDepthByte ? 1 : depth == kOfxBitDepthShort ? 2 : 4; }
    int stride() const { return w * nComp * bpc(); }
    void alloc(int W, int H, const char* d, bool neg = false) {
        w = W; h = H; depth = d; negativeRowBytes = neg;
        buf.assign((size_t)stride() * H, 0);
    }
    // Memory pointer of the first byte of host row y (y up, 0 = bottom).
    unsigned char* rowY(int y) {
        return negativeRowBytes ? buf.data() + (size_t)(h - 1 - y) * stride() : buf.data() + (size_t)y * stride();
    }
    void* dataPtr() { return rowY(0); }
    int rowBytes() const { return negativeRowBytes ? -stride() : stride(); }
    // Top-down pixel access as floats 0..1.
    void set(int x, int row, const float* rgba) {
        unsigned char* p = rowY(h - 1 - row) + (size_t)x * nComp * bpc();
        for (int c = 0; c < nComp; ++c) {
            float v = rgba[c];
            if (depth == kOfxBitDepthByte) p[c] = (unsigned char)(std::fmin(std::fmax(v, 0.f), 1.f) * 255 + .5f);
            else if (depth == kOfxBitDepthShort) ((unsigned short*)p)[c] = (unsigned short)(std::fmin(std::fmax(v, 0.f), 1.f) * 65535 + .5f);
            else ((float*)p)[c] = v;
        }
    }
    void get(int x, int row, float* rgba) {
        unsigned char* p = rowY(h - 1 - row) + (size_t)x * nComp * bpc();
        for (int c = 0; c < nComp; ++c) {
            if (depth == kOfxBitDepthByte) rgba[c] = p[c] / 255.f;
            else if (depth == kOfxBitDepthShort) rgba[c] = ((unsigned short*)p)[c] / 65535.f;
            else rgba[c] = ((float*)p)[c];
        }
        if (nComp == 3) rgba[3] = 1;
    }
};

struct Clip {
    PropSet props;
    Image* image = nullptr;
};
struct Effect {
    PropSet props;
    ParamSet params;
    std::map<std::string, Clip> clips;
    std::vector<std::unique_ptr<PropSet>> liveImages;
};

static OfxStatus eGetPropertySet(OfxImageEffectHandle e, OfxPropertySetHandle* p) { *p = (OfxPropertySetHandle) & ((Effect*)e)->props; return kOfxStatOK; }
static OfxStatus eGetParamSet(OfxImageEffectHandle e, OfxParamSetHandle* p) { *p = (OfxParamSetHandle) & ((Effect*)e)->params; return kOfxStatOK; }
static OfxStatus eClipDefine(OfxImageEffectHandle e, const char* name, OfxPropertySetHandle* p) {
    *p = (OfxPropertySetHandle) & ((Effect*)e)->clips[name].props;
    return kOfxStatOK;
}
static OfxStatus eClipGetHandle(OfxImageEffectHandle e, const char* name, OfxImageClipHandle* c, OfxPropertySetHandle* p) {
    auto& clips = ((Effect*)e)->clips;
    auto it = clips.find(name);
    if (it == clips.end()) return kOfxStatErrBadHandle;
    *c = (OfxImageClipHandle)&it->second;
    if (p) *p = (OfxPropertySetHandle)&it->second.props;
    return kOfxStatOK;
}
static Effect* gCurrentEffect = nullptr;
static int gLiveImages = 0;
static OfxStatus eClipGetImage(OfxImageClipHandle c, OfxTime, const OfxRectD*, OfxPropertySetHandle* out) {
    Clip* clip = (Clip*)c;
    if (!clip->image) return kOfxStatFailed;
    Image* im = clip->image;
    auto ps = std::make_unique<PropSet>();
    pSetPointer((OfxPropertySetHandle)ps.get(), kOfxImagePropData, 0, im->dataPtr());
    int b[4] = {im->ox, im->oy, im->ox + im->w, im->oy + im->h};
    pSetIntN((OfxPropertySetHandle)ps.get(), kOfxImagePropBounds, 4, b);
    pSetInt((OfxPropertySetHandle)ps.get(), kOfxImagePropRowBytes, 0, im->rowBytes());
    pSetString((OfxPropertySetHandle)ps.get(), kOfxImageEffectPropPixelDepth, 0, im->depth.c_str());
    pSetString((OfxPropertySetHandle)ps.get(), kOfxImageEffectPropComponents, 0,
               im->nComp == 4 ? kOfxImageComponentRGBA : kOfxImageComponentRGB);
    *out = (OfxPropertySetHandle)ps.get();
    gCurrentEffect->liveImages.push_back(std::move(ps));
    ++gLiveImages;
    return kOfxStatOK;
}
static OfxStatus eClipReleaseImage(OfxPropertySetHandle) { --gLiveImages; return kOfxStatOK; }
static double gRenderScale = 1.0;  // used to report clip RoDs in canonical coords
static OfxStatus eClipGetRoD(OfxImageClipHandle c, OfxTime, OfxRectD* r) {
    Image* im = ((Clip*)c)->image;
    if (!im) return kOfxStatFailed;
    *r = {im->ox / gRenderScale, im->oy / gRenderScale, (im->ox + im->w) / gRenderScale, (im->oy + im->h) / gRenderScale};
    return kOfxStatOK;
}
static int eAbort(OfxImageEffectHandle) { return 0; }

// ---------------------------------------------------------------------------
// Host

static OfxPropertySuiteV1 gPropSuite;
static OfxParameterSuiteV1 gParamSuite;
static OfxImageEffectSuiteV1 gEffectSuite;
static PropSet gHostProps;

static const void* fetchSuite(OfxPropertySetHandle, const char* name, int version) {
    if (version != 1) return nullptr;
    if (!strcmp(name, kOfxPropertySuite)) return &gPropSuite;
    if (!strcmp(name, kOfxParameterSuite)) return &gParamSuite;
    if (!strcmp(name, kOfxImageEffectSuite)) return &gEffectSuite;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Test content

// Synthetic "portrait video": sky gradient, a head + shoulders, grid detail,
// red bar at the top and green bar at the bottom (to verify orientation).
static void portraitPixel(double u, double v, float* o) {  // u,v in 0..1, v = 0 top
    o[0] = (float)(0.15 + 0.7 * v); o[1] = (float)(0.35 + 0.3 * v); o[2] = (float)(0.9 - 0.6 * v); o[3] = 1;
    if (((int)(u * 12) + (int)(v * 21)) % 2 == 0) { o[0] *= 0.85f; o[1] *= 0.85f; o[2] *= 0.85f; }
    const double hx = (u - 0.5) / 0.17, hy = (v - 0.25) / 0.1;  // head
    if (hx * hx + hy * hy < 1) { o[0] = 0.95f; o[1] = 0.75f; o[2] = 0.6f;
        const double ex = std::fabs(u - 0.5) - 0.06, ey = v - 0.23;  // eyes
        if (ex * ex + ey * ey < 0.0003) { o[0] = o[1] = o[2] = 0.05f; } }
    const double bx = (u - 0.5) / 0.4, by = (v - 0.62) / 0.28;  // shoulders/body
    if (bx * bx + by * by < 1 && v > 0.36) { o[0] = 0.2f; o[1] = 0.6f; o[2] = 0.3f; }
    if (v < 0.02) { o[0] = 1; o[1] = 0; o[2] = 0; }
    if (v > 0.98) { o[0] = 0; o[1] = 1; o[2] = 0; }
}

enum class Layout { Pillarbox, BakedBlackBars, Empty };

static void fillSource(Image& im, Layout layout, double aspect = 9.0 / 16.0) {
    const int cw = (int)std::lround(im.h * aspect);
    const int x0 = (im.w - cw) / 2;
    for (int r = 0; r < im.h; ++r)
        for (int x = 0; x < im.w; ++x) {
            float px[4] = {0, 0, 0, 0};
            if (layout != Layout::Empty && x >= x0 && x < x0 + cw)
                portraitPixel((x - x0 + 0.5) / cw, (r + 0.5) / im.h, px);
            else if (layout == Layout::BakedBlackBars) px[3] = 1;  // opaque black
            im.set(x, r, px);
        }
}

static bool writeBMP(Image& im, const std::string& path) {
    const int rowSize = (im.w * 3 + 3) & ~3;
    std::vector<unsigned char> data((size_t)rowSize * im.h);
    for (int y = 0; y < im.h; ++y)  // BMP rows bottom-up
        for (int x = 0; x < im.w; ++x) {
            float p[4];
            im.get(x, im.h - 1 - y, p);
            unsigned char* d = &data[(size_t)y * rowSize + x * 3];
            for (int c = 0; c < 3; ++c) d[2 - c] = (unsigned char)(std::fmin(std::fmax(p[c], 0.f), 1.f) * 255 + .5f);
        }
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + (DWORD)data.size();
    ih.biSize = sizeof(ih); ih.biWidth = im.w; ih.biHeight = im.h; ih.biPlanes = 1; ih.biBitCount = 24;
    fwrite(&fh, sizeof(fh), 1, f);
    fwrite(&ih, sizeof(ih), 1, f);
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
    return true;
}

// ---------------------------------------------------------------------------

static int gFailures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++gFailures; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: host_test <Landscapize.ofx> <outdir>\n"); return 2; }
    const std::string outDir = argv[2];

    gPropSuite = {pSetPointer, pSetString, pSetDouble, pSetInt, pSetPointerN, pSetStringN, pSetDoubleN, pSetIntN,
                  pGetPointer, pGetString, pGetDouble, pGetInt, pGetPointerN, pGetStringN, pGetDoubleN, pGetIntN,
                  pReset, pGetDimension};
    memset(&gParamSuite, 0, sizeof(gParamSuite));
    gParamSuite.paramDefine = prDefine;
    gParamSuite.paramGetHandle = prGetHandle;
    gParamSuite.paramGetValue = prGetValue;
    gParamSuite.paramGetValueAtTime = prGetValueAtTime;
    memset(&gEffectSuite, 0, sizeof(gEffectSuite));
    gEffectSuite.getPropertySet = eGetPropertySet;
    gEffectSuite.getParamSet = eGetParamSet;
    gEffectSuite.clipDefine = eClipDefine;
    gEffectSuite.clipGetHandle = eClipGetHandle;
    gEffectSuite.clipGetImage = eClipGetImage;
    gEffectSuite.clipReleaseImage = eClipReleaseImage;
    gEffectSuite.clipGetRegionOfDefinition = eClipGetRoD;
    gEffectSuite.abort = eAbort;
    OfxHost host{(OfxPropertySetHandle)&gHostProps, fetchSuite};

    HMODULE lib = LoadLibraryA(argv[1]);
    if (!lib) { printf("LoadLibrary failed (%lu)\n", GetLastError()); return 1; }
    auto getNum = (int (*)())GetProcAddress(lib, "OfxGetNumberOfPlugins");
    auto getPlugin = (OfxPlugin * (*)(int)) GetProcAddress(lib, "OfxGetPlugin");
    if (!getNum || !getPlugin) { printf("missing OFX exports\n"); return 1; }
    printf("plugins: %d\n", getNum());
    OfxPlugin* pl = getPlugin(0);
    printf("id=%s api=%s v%u.%u\n", pl->pluginIdentifier, pl->pluginApi, pl->pluginVersionMajor, pl->pluginVersionMinor);
    pl->setHost(&host);

    CHECK(pl->mainEntry(kOfxActionLoad, nullptr, nullptr, nullptr) == kOfxStatOK, "load");

    Effect descriptor;
    gCurrentEffect = &descriptor;
    CHECK(pl->mainEntry(kOfxActionDescribe, &descriptor, nullptr, nullptr) == kOfxStatOK, "describe");
    PropSet ctxArgs;
    pSetString((OfxPropertySetHandle)&ctxArgs, kOfxImageEffectPropContext, 0, kOfxImageEffectContextFilter);
    CHECK(pl->mainEntry(kOfxImageEffectActionDescribeInContext, &descriptor, (OfxPropertySetHandle)&ctxArgs, nullptr) == kOfxStatOK,
          "describeInContext");

    char* label = nullptr;
    pGetString((OfxPropertySetHandle)&descriptor.props, kOfxPropLabel, 0, &label);
    printf("label: %s\nclips: %zu\nparams:\n", label ? label : "?", descriptor.clips.size());
    for (auto& p : descriptor.params.list) {
        char* l = nullptr;
        pGetString((OfxPropertySetHandle)&p->props, kOfxPropLabel, 0, &l);
        char* parent = nullptr;
        pGetString((OfxPropertySetHandle)&p->props, kOfxParamPropParent, 0, &parent);
        printf("  %-14s %-28s %-24s parent=%-9s default=%g\n", p->name.c_str(), p->type.c_str(), l ? l : "",
               parent ? parent : "-", paramValue(p.get(), 0));
    }

    // Instance: copy the descriptor's clips and params.
    Effect inst;
    gCurrentEffect = &inst;
    for (auto& c : descriptor.clips) inst.clips[c.first].props = c.second.props;
    for (auto& p : descriptor.params.list) {
        auto q = std::make_unique<Param>(*p);
        inst.params.list.push_back(std::move(q));
    }
    CHECK(pl->mainEntry(kOfxActionCreateInstance, &inst, nullptr, nullptr) == kOfxStatOK, "createInstance");

    auto setParam = [&](const char* n, double v) {
        Param* p = inst.params.find(n);
        CHECK(p != nullptr, "param %s exists", n);
        if (p) { p->hasValue = true; p->value = v; p->keys.clear(); }
    };
    auto resetParams = [&] {
        for (auto& p : inst.params.list) { p->hasValue = false; p->keys.clear(); }
    };

    struct Case {
        const char* name;
        int w, h;
        const char* depth;
        Layout layout;
        bool negRowBytes;
        std::vector<std::pair<const char*, double>> params;
        double time;
    };
    std::vector<Case> cases = {
        {"01_default", 1920, 1080, kOfxBitDepthByte, Layout::Pillarbox, false, {}, 0},
        {"02_zoom_head", 1920, 1080, kOfxBitDepthByte, Layout::Pillarbox, false, {{"fgZoom", 1.8}, {"fgFocusY", 22}}, 0},
        {"02b_zoom_out", 1920, 1080, kOfxBitDepthByte, Layout::Pillarbox, false, {{"fgZoom", 0.5}, {"fgFocusY", 22}}, 0},
        {"02c_zoom_in_face", 1920, 1080, kOfxBitDepthByte, Layout::Pillarbox, false, {{"fgZoom", 2.5}, {"fgFocusY", 25}}, 0},
        {"03_blur_x_only", 1920, 1080, kOfxBitDepthByte, Layout::Pillarbox, false, {{"bgBlurX", 100}, {"bgBlurY", 0}}, 0},
        {"04_float_pos_size_dim", 1920, 1080, kOfxBitDepthFloat, Layout::Pillarbox, true,
         {{"fgPosX", 30}, {"fgSize", 80}, {"bgBrightness", 60}, {"bgZoom", 1.5}}, 0},
        {"05_baked_black_bars", 1920, 1080, kOfxBitDepthShort, Layout::BakedBlackBars, false, {}, 0},
        {"06_no_blur", 1280, 720, kOfxBitDepthByte, Layout::Pillarbox, false, {{"bgBlurX", 0}, {"bgBlurY", 0}}, 0},
        {"07_uhd", 3840, 2160, kOfxBitDepthByte, Layout::Pillarbox, false, {}, 0},
        {"08_half_res_preview", 960, 540, kOfxBitDepthByte, Layout::Pillarbox, false, {}, 0},
    };

    for (auto& tc : cases) {
        resetParams();
        for (auto& kv : tc.params) setParam(kv.first, kv.second);
        Image src, dst;
        src.alloc(tc.w, tc.h, tc.depth, tc.negRowBytes);
        dst.alloc(tc.w, tc.h, tc.depth);
        fillSource(src, tc.layout);
        inst.clips[kOfxImageEffectSimpleSourceClipName].image = &src;
        inst.clips[kOfxImageEffectOutputClipName].image = &dst;

        PropSet args;
        pSetDouble((OfxPropertySetHandle)&args, kOfxPropTime, 0, tc.time);
        int win[4] = {0, 0, tc.w, tc.h};
        pSetIntN((OfxPropertySetHandle)&args, kOfxImageEffectPropRenderWindow, 4, win);
        double rs[2] = {1, 1};
        pSetDoubleN((OfxPropertySetHandle)&args, kOfxImageEffectPropRenderScale, 2, rs);

        const auto t0 = std::chrono::steady_clock::now();
        const OfxStatus st = pl->mainEntry(kOfxImageEffectActionRender, &inst, (OfxPropertySetHandle)&args, nullptr);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(st == kOfxStatOK, "%s render status %d", tc.name, st);
        CHECK(gLiveImages == 0, "%s leaked %d images", tc.name, gLiveImages);

        // Output must be fully opaque.
        float px[4];
        dst.get(0, 0, px);
        CHECK(std::fabs(px[3] - 1) < 1e-3, "%s corner alpha %f", tc.name, px[3]);
        dst.get(tc.w - 1, tc.h - 1, px);
        CHECK(std::fabs(px[3] - 1) < 1e-3, "%s corner alpha %f", tc.name, px[3]);

        // Zooming keeps the focus point in place: at zoom 1 the focus (50%, 25%) of
        // the centred picture is at (W/2, H/4); after zooming the same source pixel is there.
        if (!strcmp(tc.name, "02c_zoom_in_face")) {
            const int cw = (int)std::lround(tc.h * 9.0 / 16.0), x0 = (tc.w - cw) / 2;
            float a[4], b[4];
            src.get(x0 + cw / 2, tc.h / 4, a);
            dst.get(tc.w / 2, tc.h / 4, b);
            double err = 0;
            for (int c = 0; c < 3; ++c) err = std::fmax(err, std::fabs(a[c] - b[c]));
            CHECK(err < 0.03, "%s focus point moved (err %f)", tc.name, err);
            // The zoomed picture extends beyond the original 9:16 strip (not cropped into it).
            src.get(x0 + cw / 2 + 60, tc.h / 4, a);  // 60 src px right of focus
            dst.get(tc.w / 2 + 150, tc.h / 4, b);    // = 150 output px at zoom 2.5
            err = 0;
            for (int c = 0; c < 3; ++c) err = std::fmax(err, std::fabs(a[c] - b[c]));
            CHECK(err < 0.05, "%s picture not scaled about focus (err %f)", tc.name, err);
        }
        printf("%-24s %4dx%-4d %-20s %7.1f ms\n", tc.name, tc.w, tc.h, tc.depth, ms);
        writeBMP(dst, outDir + "/" + tc.name + ".bmp");
        if (!strcmp(tc.name, "01_default")) writeBMP(src, outDir + "/00_source.bmp");
    }

    // Default params + pillarbox must reproduce the original picture exactly in the centre.
    {
        resetParams();
        Image src, dst;
        src.alloc(1920, 1080, kOfxBitDepthByte);
        dst.alloc(1920, 1080, kOfxBitDepthByte);
        fillSource(src, Layout::Pillarbox);
        inst.clips[kOfxImageEffectSimpleSourceClipName].image = &src;
        inst.clips[kOfxImageEffectOutputClipName].image = &dst;
        PropSet args;
        pSetDouble((OfxPropertySetHandle)&args, kOfxPropTime, 0, 0);
        int win[4] = {0, 0, 1920, 1080};
        pSetIntN((OfxPropertySetHandle)&args, kOfxImageEffectPropRenderWindow, 4, win);
        pl->mainEntry(kOfxImageEffectActionRender, &inst, (OfxPropertySetHandle)&args, nullptr);
        double maxErr = 0;
        for (int r = 10; r < 1070; ++r)
            for (int x = 700; x < 1220; ++x) {
                float a[4], b[4];
                src.get(x, r, a);
                dst.get(x, r, b);
                for (int c = 0; c < 3; ++c) maxErr = std::fmax(maxErr, std::fabs(a[c] - b[c]));
            }
        printf("identity check (centre panel) max error: %.4f\n", maxErr);
        CHECK(maxErr < 0.02, "centre panel should match source at default settings");
    }

    // Empty (fully transparent) frame -> transparent output (keeps track gaps transparent).
    {
        resetParams();
        Image src, dst;
        src.alloc(640, 360, kOfxBitDepthByte);
        dst.alloc(640, 360, kOfxBitDepthByte);
        memset(dst.buf.data(), 0x7f, dst.buf.size());
        fillSource(src, Layout::Empty);
        inst.clips[kOfxImageEffectSimpleSourceClipName].image = &src;
        inst.clips[kOfxImageEffectOutputClipName].image = &dst;
        PropSet args;
        int win[4] = {0, 0, 640, 360};
        pSetDouble((OfxPropertySetHandle)&args, kOfxPropTime, 0, 0);
        pSetIntN((OfxPropertySetHandle)&args, kOfxImageEffectPropRenderWindow, 4, win);
        pl->mainEntry(kOfxImageEffectActionRender, &inst, (OfxPropertySetHandle)&args, nullptr);
        bool allZero = true;
        for (auto b : dst.buf) if (b) { allZero = false; break; }
        CHECK(allZero, "empty frame should give a transparent output");
        printf("empty frame -> transparent: %s\n", allZero ? "ok" : "NO");
    }

    // Keyframed animation: zoom 1 -> 2 and focus Y 50 -> 20 over 30 frames.
    {
        resetParams();
        inst.params.find("fgZoom")->keys = {{0, 1.0}, {30, 2.0}};
        inst.params.find("fgFocusY")->keys = {{0, 50.0}, {30, 20.0}};
        Image src, dst;
        src.alloc(1280, 720, kOfxBitDepthByte);
        dst.alloc(1280, 720, kOfxBitDepthByte);
        fillSource(src, Layout::Pillarbox);
        inst.clips[kOfxImageEffectSimpleSourceClipName].image = &src;
        inst.clips[kOfxImageEffectOutputClipName].image = &dst;
        for (double t : {0.0, 15.0, 30.0}) {
            PropSet args;
            int win[4] = {0, 0, 1280, 720};
            pSetDouble((OfxPropertySetHandle)&args, kOfxPropTime, 0, t);
            pSetIntN((OfxPropertySetHandle)&args, kOfxImageEffectPropRenderWindow, 4, win);
            CHECK(pl->mainEntry(kOfxImageEffectActionRender, &inst, (OfxPropertySetHandle)&args, nullptr) == kOfxStatOK, "anim render");
            char name[64];
            snprintf(name, sizeof name, "/09_anim_t%02d.bmp", (int)t);
            writeBMP(dst, outDir + name);
        }
        printf("animation frames written\n");
    }

    // VEGAS Event FX scenario: the source image is only the clip's footprint
    // inside the project frame (fully opaque, no transparent sides). The plugin
    // must declare a full-frame RoD and fill the whole frame.
    {
        resetParams();
        double size[2] = {1920, 1080}, off[2] = {0, 0};
        pSetDoubleN((OfxPropertySetHandle)&inst.props, kOfxImageEffectPropProjectSize, 2, size);
        pSetDoubleN((OfxPropertySetHandle)&inst.props, kOfxImageEffectPropProjectOffset, 2, off);
        pSetDouble((OfxPropertySetHandle)&inst.props, kOfxImageEffectPropProjectPixelAspectRatio, 0, 1.0);

        struct FootprintCase { const char* name; double rs; bool hostHonoursRoD; };
        for (FootprintCase fc : {FootprintCase{"10_footprint_full", 1.0, true},
                                 FootprintCase{"11_footprint_half_scale", 0.5, true},
                                 FootprintCase{"12_footprint_rod_ignored", 1.0, false}}) {
            gRenderScale = fc.rs;
            const int W = (int)std::lround(1920 * fc.rs), H = (int)std::lround(1080 * fc.rs);
            const int cw = (int)std::lround(H * 9.0 / 16.0);
            Image src, dst;
            src.alloc(cw, H, kOfxBitDepthByte);
            src.ox = (W - cw) / 2;
            fillSource(src, Layout::Pillarbox);  // src is exactly the portrait picture

            // Ask the plugin for its RoD.
            PropSet rodIn, rodOut;
            pSetDouble((OfxPropertySetHandle)&rodIn, kOfxPropTime, 0, 0);
            double rsv[2] = {fc.rs, fc.rs};
            pSetDoubleN((OfxPropertySetHandle)&rodIn, kOfxImageEffectPropRenderScale, 2, rsv);
            inst.clips[kOfxImageEffectSimpleSourceClipName].image = &src;
            const OfxStatus rst = pl->mainEntry(kOfxImageEffectActionGetRegionOfDefinition, &inst,
                                                (OfxPropertySetHandle)&rodIn, (OfxPropertySetHandle)&rodOut);
            double rod[4] = {0, 0, 0, 0};
            pGetDoubleN((OfxPropertySetHandle)&rodOut, kOfxImageEffectPropRegionOfDefinition, 4, rod);
            CHECK(rst == kOfxStatOK && rod[0] == 0 && rod[1] == 0 && rod[2] == 1920 && rod[3] == 1080,
                  "%s RoD should be the project frame, got status %d (%g,%g,%g,%g)", fc.name, rst, rod[0], rod[1], rod[2], rod[3]);

            if (fc.hostHonoursRoD) dst.alloc(W, H, kOfxBitDepthByte);
            else { dst.alloc(cw, H, kOfxBitDepthByte); dst.ox = src.ox; }
            inst.clips[kOfxImageEffectOutputClipName].image = &dst;
            PropSet args;
            pSetDouble((OfxPropertySetHandle)&args, kOfxPropTime, 0, 0);
            int win[4] = {dst.ox, 0, dst.ox + dst.w, dst.h};
            pSetIntN((OfxPropertySetHandle)&args, kOfxImageEffectPropRenderWindow, 4, win);
            pSetDoubleN((OfxPropertySetHandle)&args, kOfxImageEffectPropRenderScale, 2, rsv);
            CHECK(pl->mainEntry(kOfxImageEffectActionRender, &inst, (OfxPropertySetHandle)&args, nullptr) == kOfxStatOK,
                  "%s render", fc.name);

            // Every output pixel opaque; edges are blurred background, not black.
            bool allOpaque = true;
            for (int r = 0; r < dst.h; r += 7)
                for (int x = 0; x < dst.w; x += 7) {
                    float px[4];
                    dst.get(x, r, px);
                    if (px[3] < 0.999f) allOpaque = false;
                }
            CHECK(allOpaque, "%s output not fully opaque", fc.name);
            float edge[4];
            dst.get(0, dst.h / 2, edge);
            CHECK(edge[0] + edge[1] + edge[2] > 0.3f, "%s left edge is dark (%f %f %f)", fc.name, edge[0], edge[1], edge[2]);
            // Centre column matches the source picture.
            double maxErr = 0;
            for (int r = 4; r < H - 4; ++r) {
                float a[4], b[4];
                src.get(cw / 2, r, a);
                dst.get(W / 2 - dst.ox, r, b);
                for (int c = 0; c < 3; ++c) maxErr = std::fmax(maxErr, std::fabs(a[c] - b[c]));
            }
            CHECK(maxErr < 0.02, "%s centre column differs from source (%f)", fc.name, maxErr);
            printf("%-26s RoD ok, opaque=%s, centre err=%.4f\n", fc.name, allOpaque ? "yes" : "NO", maxErr);
            writeBMP(dst, outDir + "/" + fc.name + ".bmp");
        }
        gRenderScale = 1.0;
    }

    CHECK(gUndefinedParamQueries == 0, "plugin queried %d undefined params", gUndefinedParamQueries);
    pl->mainEntry(kOfxActionDestroyInstance, &inst, nullptr, nullptr);
    pl->mainEntry(kOfxActionUnload, nullptr, nullptr, nullptr);
    printf(gFailures ? "\n%d FAILURE(S)\n" : "\nALL CHECKS PASSED\n", gFailures);
    return gFailures ? 1 : 0;
}
