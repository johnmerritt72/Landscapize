// Landscapize.cpp
// OpenFX (OFX) image-effect plugin for VEGAS Pro (and other OFX hosts).
// Turns a portrait clip into a landscape frame with a blurred copy of the
// clip filling the sides. All numeric parameters are animatable (keyframes).

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <string>

#include "ofxCore.h"
#include "ofxImageEffect.h"
#include "ofxParam.h"
#include "ofxProperty.h"

#include "LandscapizeCore.h"

#define LZ_PLUGIN_ID "Landscapize.ofx.Landscapize"
#define LZ_VERSION_MAJOR 1
#define LZ_VERSION_MINOR 2

namespace {

OfxHost* gHost = nullptr;
const OfxImageEffectSuiteV1* gEffect = nullptr;
const OfxPropertySuiteV1* gProp = nullptr;
const OfxParameterSuiteV1* gParam = nullptr;

// Parameter names (script names; also used as keys when saving projects --
// never change these once released or saved projects lose their values).
const char* const kFgZoom = "fgZoom";
const char* const kFgFocusX = "fgFocusX";
const char* const kFgFocusY = "fgFocusY";
const char* const kFgPosX = "fgPosX";
const char* const kFgPosY = "fgPosY";
const char* const kFgSize = "fgSize";
const char* const kBlurX = "bgBlurX";
const char* const kBlurY = "bgBlurY";
const char* const kBgZoom = "bgZoom";
const char* const kBgBrightness = "bgBrightness";
const char* const kDetect = "detectMode";
const char* const kAspect = "sourceAspect";

// ---------------------------------------------------------------------------
// Diagnostic log: %TEMP%\Landscapize_log.txt, recreated each time the host
// loads the plugin and capped so it can't grow during long renders.

std::mutex gLogMutex;
int gLogLines = 0;
const int kMaxLogLines = 400;

void logf(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(gLogMutex);
    if (gLogLines >= kMaxLogLines) return;
    const char* tmp = std::getenv("TEMP");
    if (!tmp) return;
    const std::string path = std::string(tmp) + "\\Landscapize_log.txt";
    FILE* f = std::fopen(path.c_str(), gLogLines == 0 ? "w" : "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(f, fmt, ap);
    va_end(ap);
    std::fputc('\n', f);
    if (++gLogLines == kMaxLogLines) std::fputs("(log limit reached)\n", f);
    std::fclose(f);
}

const char* const kAspectLabels[] = {"9:16", "4:5", "3:4", "2:3", "1:1"};
const double kAspectValues[] = {9.0 / 16.0, 4.0 / 5.0, 3.0 / 4.0, 2.0 / 3.0, 1.0};
const int kNumAspects = 5;

// ---------------------------------------------------------------------------
// Description

void defineGroup(OfxParamSetHandle ps, const char* name, const char* label) {
    OfxPropertySetHandle p = nullptr;
    if (gParam->paramDefine(ps, kOfxParamTypeGroup, name, &p) != kOfxStatOK || !p) return;
    gProp->propSetString(p, kOfxPropLabel, 0, label);
    gProp->propSetInt(p, kOfxParamPropGroupOpen, 0, 1);
}

void defineDouble(OfxParamSetHandle ps, const char* name, const char* label, const char* hint,
                  const char* parent, double def, double mn, double mx, double dispMin,
                  double dispMax, double increment, int digits) {
    OfxPropertySetHandle p = nullptr;
    if (gParam->paramDefine(ps, kOfxParamTypeDouble, name, &p) != kOfxStatOK || !p) return;
    gProp->propSetString(p, kOfxPropLabel, 0, label);
    gProp->propSetString(p, kOfxParamPropScriptName, 0, name);
    gProp->propSetString(p, kOfxParamPropHint, 0, hint);
    if (parent) gProp->propSetString(p, kOfxParamPropParent, 0, parent);
    gProp->propSetString(p, kOfxParamPropDoubleType, 0, kOfxParamDoubleTypePlain);
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, def);
    gProp->propSetDouble(p, kOfxParamPropMin, 0, mn);
    gProp->propSetDouble(p, kOfxParamPropMax, 0, mx);
    gProp->propSetDouble(p, kOfxParamPropDisplayMin, 0, dispMin);
    gProp->propSetDouble(p, kOfxParamPropDisplayMax, 0, dispMax);
    gProp->propSetDouble(p, kOfxParamPropIncrement, 0, increment);
    gProp->propSetInt(p, kOfxParamPropDigits, 0, digits);
    gProp->propSetInt(p, kOfxParamPropAnimates, 0, 1);
}

void defineChoice(OfxParamSetHandle ps, const char* name, const char* label, const char* hint,
                  const char* parent, const char* const* options, int count, int def) {
    OfxPropertySetHandle p = nullptr;
    if (gParam->paramDefine(ps, kOfxParamTypeChoice, name, &p) != kOfxStatOK || !p) return;
    gProp->propSetString(p, kOfxPropLabel, 0, label);
    gProp->propSetString(p, kOfxParamPropScriptName, 0, name);
    gProp->propSetString(p, kOfxParamPropHint, 0, hint);
    if (parent) gProp->propSetString(p, kOfxParamPropParent, 0, parent);
    for (int i = 0; i < count; ++i) gProp->propSetString(p, kOfxParamPropChoiceOption, i, options[i]);
    gProp->propSetInt(p, kOfxParamPropDefault, 0, def);
    gProp->propSetInt(p, kOfxParamPropAnimates, 0, 0);
}

OfxStatus onLoad() {
    if (!gHost) return kOfxStatErrMissingHostFeature;
    gEffect = (const OfxImageEffectSuiteV1*)gHost->fetchSuite(gHost->host, kOfxImageEffectSuite, 1);
    gProp = (const OfxPropertySuiteV1*)gHost->fetchSuite(gHost->host, kOfxPropertySuite, 1);
    gParam = (const OfxParameterSuiteV1*)gHost->fetchSuite(gHost->host, kOfxParameterSuite, 1);
    if (!gEffect || !gProp || !gParam) return kOfxStatErrMissingHostFeature;
    char* hostName = nullptr;
    char* hostVersion = nullptr;
    gProp->propGetString(gHost->host, kOfxPropName, 0, &hostName);
    gProp->propGetString(gHost->host, kOfxPropVersionLabel, 0, &hostVersion);
    logf("Landscapize %d.%d loaded by host '%s' version '%s'", LZ_VERSION_MAJOR, LZ_VERSION_MINOR,
         hostName ? hostName : "?", hostVersion ? hostVersion : "?");
    return kOfxStatOK;
}

// Project frame (canonical coordinates) from the effect instance, if the host provides it.
bool getProjectRect(OfxImageEffectHandle effect, OfxRectD& r, double& par) {
    OfxPropertySetHandle props = nullptr;
    if (gEffect->getPropertySet(effect, &props) != kOfxStatOK || !props) return false;
    double size[2] = {0, 0}, off[2] = {0, 0};
    if (gProp->propGetDoubleN(props, kOfxImageEffectPropProjectSize, 2, size) != kOfxStatOK) return false;
    gProp->propGetDoubleN(props, kOfxImageEffectPropProjectOffset, 2, off);
    par = 1.0;
    if (gProp->propGetDouble(props, kOfxImageEffectPropProjectPixelAspectRatio, 0, &par) != kOfxStatOK ||
        !(par > 0.0))
        par = 1.0;
    if (!(size[0] > 0.0 && size[1] > 0.0)) return false;
    r.x1 = off[0];
    r.y1 = off[1];
    r.x2 = off[0] + size[0];
    r.y2 = off[1] + size[1];
    return true;
}

// The output covers the whole project frame, not just the clip's footprint;
// otherwise the host only lets us draw where the portrait clip itself is.
OfxStatus getRegionOfDefinition(OfxImageEffectHandle effect, OfxPropertySetHandle inArgs,
                                OfxPropertySetHandle outArgs) {
    OfxTime time = 0;
    gProp->propGetDouble(inArgs, kOfxPropTime, 0, &time);
    OfxRectD srcRod = {0, 0, 0, 0};
    OfxImageClipHandle srcClip = nullptr;
    if (gEffect->clipGetHandle(effect, kOfxImageEffectSimpleSourceClipName, &srcClip, nullptr) == kOfxStatOK && srcClip)
        gEffect->clipGetRegionOfDefinition(srcClip, time, &srcRod);

    OfxRectD rod;
    double par = 1.0;
    if (!getProjectRect(effect, rod, par)) {
        logf("getRoD t=%g: no project size from host; srcRoD=(%g,%g,%g,%g) -> default", time, srcRod.x1,
             srcRod.y1, srcRod.x2, srcRod.y2);
        return kOfxStatReplyDefault;
    }
    logf("getRoD t=%g: srcRoD=(%g,%g,%g,%g) project=(%g,%g,%g,%g) par=%g", time, srcRod.x1, srcRod.y1,
         srcRod.x2, srcRod.y2, rod.x1, rod.y1, rod.x2, rod.y2, par);
    gProp->propSetDoubleN(outArgs, kOfxImageEffectPropRegionOfDefinition, 4, &rod.x1);
    return kOfxStatOK;
}

OfxStatus describe(OfxImageEffectHandle effect) {
    OfxPropertySetHandle props = nullptr;
    if (gEffect->getPropertySet(effect, &props) != kOfxStatOK) return kOfxStatFailed;

    gProp->propSetString(props, kOfxPropLabel, 0, "Landscapize");
    gProp->propSetString(props, kOfxImageEffectPluginPropGrouping, 0, "Landscapize");
    gProp->propSetString(props, kOfxPropPluginDescription, 0,
                         "Places a portrait video on a landscape frame, filling the sides with a "
                         "Gaussian-blurred copy of the same video. Zoom, focus and position can be "
                         "keyframed.");

    gProp->propSetString(props, kOfxImageEffectPropSupportedContexts, 0, kOfxImageEffectContextFilter);

    gProp->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthByte);
    gProp->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 1, kOfxBitDepthShort);
    gProp->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 2, kOfxBitDepthFloat);

    gProp->propSetInt(props, kOfxImageEffectPluginPropSingleInstance, 0, 0);
    gProp->propSetInt(props, kOfxImageEffectPluginPropHostFrameThreading, 0, 0);
    gProp->propSetInt(props, kOfxImageEffectPropSupportsMultiResolution, 0, 1);
    gProp->propSetInt(props, kOfxImageEffectPropSupportsTiles, 0, 0);
    gProp->propSetInt(props, kOfxImageEffectPropTemporalClipAccess, 0, 0);
    gProp->propSetInt(props, kOfxImageEffectPluginPropFieldRenderTwiceAlways, 0, 0);
    gProp->propSetString(props, kOfxImageEffectPluginRenderThreadSafety, 0, kOfxImageEffectRenderFullySafe);
    return kOfxStatOK;
}

OfxStatus describeInContext(OfxImageEffectHandle effect) {
    OfxPropertySetHandle clip = nullptr;
    gEffect->clipDefine(effect, kOfxImageEffectSimpleSourceClipName, &clip);
    if (clip) {
        gProp->propSetString(clip, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
        gProp->propSetInt(clip, kOfxImageEffectPropSupportsTiles, 0, 0);
    }
    clip = nullptr;
    gEffect->clipDefine(effect, kOfxImageEffectOutputClipName, &clip);
    if (clip) {
        gProp->propSetString(clip, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
        gProp->propSetInt(clip, kOfxImageEffectPropSupportsTiles, 0, 0);
    }

    OfxParamSetHandle ps = nullptr;
    if (gEffect->getParamSet(effect, &ps) != kOfxStatOK) return kOfxStatFailed;

    defineGroup(ps, "fgGroup", "Foreground");
    defineDouble(ps, kFgZoom, "Foreground Zoom",
                 "Scales the whole portrait video over the background, around the Focus point "
                 "(1 = original size, 2 = twice as big, 0.5 = half size). Nothing is cropped "
                 "except by the frame edges.",
                 "fgGroup", 1.0, 0.05, 10.0, 0.25, 4.0, 0.05, 2);
    defineDouble(ps, kFgFocusX, "Focus X",
                 "Horizontal point of the video that stays in place while zooming, in % "
                 "(0 = left edge, 100 = right edge).",
                 "fgGroup", 50.0, 0.0, 100.0, 0.0, 100.0, 1.0, 1);
    defineDouble(ps, kFgFocusY, "Focus Y",
                 "Vertical point of the video that stays in place while zooming, in % "
                 "(0 = top, 100 = bottom). Around 25 zooms in on a face.",
                 "fgGroup", 50.0, 0.0, 100.0, 0.0, 100.0, 1.0, 1);
    defineDouble(ps, kFgPosX, "Position X",
                 "Horizontal position of the panel centre in the frame, in % (0 = left edge, "
                 "100 = right edge).",
                 "fgGroup", 50.0, -100.0, 200.0, 0.0, 100.0, 1.0, 1);
    defineDouble(ps, kFgPosY, "Position Y",
                 "Vertical position of the panel centre in the frame, in % (0 = top edge, "
                 "100 = bottom edge).",
                 "fgGroup", 50.0, -100.0, 200.0, 0.0, 100.0, 1.0, 1);
    defineDouble(ps, kFgSize, "Foreground Size",
                 "Height of the foreground panel as % of the frame height.", "fgGroup", 100.0, 1.0,
                 400.0, 10.0, 150.0, 1.0, 1);

    defineGroup(ps, "bgGroup", "Background");
    defineDouble(ps, kBlurX, "Blur X",
                 "Horizontal Gaussian blur amount (100 = sigma of 10% of the frame height).",
                 "bgGroup", 40.0, 0.0, 200.0, 0.0, 100.0, 1.0, 1);
    defineDouble(ps, kBlurY, "Blur Y",
                 "Vertical Gaussian blur amount (100 = sigma of 10% of the frame height).",
                 "bgGroup", 40.0, 0.0, 200.0, 0.0, 100.0, 1.0, 1);
    defineDouble(ps, kBgZoom, "Background Zoom",
                 "Extra zoom on the blurred background (1 = just fills the frame).", "bgGroup", 1.0,
                 1.0, 10.0, 1.0, 3.0, 0.05, 2);
    defineDouble(ps, kBgBrightness, "Background Brightness",
                 "Brightness of the blurred background, in % (100 = unchanged).", "bgGroup", 100.0,
                 0.0, 400.0, 0.0, 150.0, 1.0, 1);

    defineGroup(ps, "srcGroup", "Source");
    static const char* const detectLabels[] = {"Auto (transparent sides)", "Source aspect ratio",
                                               "Whole frame"};
    defineChoice(ps, kDetect, "Picture Detection",
                 "How the portrait picture is found in the frame. Auto uses the transparent area "
                 "VEGAS leaves around a portrait clip, and falls back to the Source Aspect when "
                 "the frame is fully opaque (e.g. baked-in black bars).",
                 "srcGroup", detectLabels, 3, lz::DetectAuto);
    defineChoice(ps, kAspect, "Source Aspect",
                 "Aspect ratio (width:height) of the portrait picture, used when it can't be "
                 "detected from transparency. The picture is assumed centred, full height.",
                 "srcGroup", kAspectLabels, kNumAspects, 0);
    return kOfxStatOK;
}

// ---------------------------------------------------------------------------
// Rendering

double getDouble(OfxParamSetHandle ps, const char* name, OfxTime t, double fallback) {
    OfxParamHandle h = nullptr;
    if (gParam->paramGetHandle(ps, name, &h, nullptr) != kOfxStatOK || !h) return fallback;
    double v = fallback;
    if (gParam->paramGetValueAtTime(h, t, &v) != kOfxStatOK) return fallback;
    return v;
}

int getInt(OfxParamSetHandle ps, const char* name, OfxTime t, int fallback) {
    OfxParamHandle h = nullptr;
    if (gParam->paramGetHandle(ps, name, &h, nullptr) != kOfxStatOK || !h) return fallback;
    int v = fallback;
    if (gParam->paramGetValueAtTime(h, t, &v) != kOfxStatOK) return fallback;
    return v;
}

// Releases an OFX image on scope exit.
struct ImageHolder {
    OfxPropertySetHandle img = nullptr;
    ~ImageHolder() {
        if (img) gEffect->clipReleaseImage(img);
    }
};

bool describeImage(OfxPropertySetHandle img, lz::ImageDesc& d) {
    void* data = nullptr;
    gProp->propGetPointer(img, kOfxImagePropData, 0, &data);
    int b[4] = {0, 0, 0, 0};
    gProp->propGetIntN(img, kOfxImagePropBounds, 4, b);
    int rowBytes = 0;
    gProp->propGetInt(img, kOfxImagePropRowBytes, 0, &rowBytes);
    char* depth = nullptr;
    gProp->propGetString(img, kOfxImageEffectPropPixelDepth, 0, &depth);
    char* comps = nullptr;
    gProp->propGetString(img, kOfxImageEffectPropComponents, 0, &comps);
    if (!data || !depth || !comps) return false;

    d.data = data;
    d.x1 = b[0];
    d.y1 = b[1];
    d.x2 = b[2];
    d.y2 = b[3];
    d.rowBytes = rowBytes;
    if (!strcmp(depth, kOfxBitDepthByte)) d.depth = lz::Depth::Byte;
    else if (!strcmp(depth, kOfxBitDepthShort)) d.depth = lz::Depth::Short;
    else if (!strcmp(depth, kOfxBitDepthFloat)) d.depth = lz::Depth::Float;
    else return false;
    if (!strcmp(comps, kOfxImageComponentRGBA)) d.nComp = 4;
    else if (!strcmp(comps, kOfxImageComponentRGB)) d.nComp = 3;
    else return false;
    return true;
}

OfxStatus render(OfxImageEffectHandle effect, OfxPropertySetHandle inArgs) {
    OfxTime time = 0;
    gProp->propGetDouble(inArgs, kOfxPropTime, 0, &time);
    int window[4] = {0, 0, 0, 0};
    gProp->propGetIntN(inArgs, kOfxImageEffectPropRenderWindow, 4, window);

    OfxImageClipHandle srcClip = nullptr, dstClip = nullptr;
    if (gEffect->clipGetHandle(effect, kOfxImageEffectOutputClipName, &dstClip, nullptr) != kOfxStatOK)
        return kOfxStatFailed;
    gEffect->clipGetHandle(effect, kOfxImageEffectSimpleSourceClipName, &srcClip, nullptr);

    ImageHolder dstImg, srcImg;
    if (gEffect->clipGetImage(dstClip, time, nullptr, &dstImg.img) != kOfxStatOK || !dstImg.img)
        return kOfxStatFailed;
    if (srcClip) gEffect->clipGetImage(srcClip, time, nullptr, &srcImg.img);

    lz::ImageDesc dst, src;
    if (!describeImage(dstImg.img, dst)) return kOfxStatErrImageFormat;
    if (srcImg.img && !describeImage(srcImg.img, src)) return kOfxStatErrImageFormat;

    OfxParamSetHandle ps = nullptr;
    gEffect->getParamSet(effect, &ps);

    lz::Params p;
    p.fgZoom = getDouble(ps, kFgZoom, time, 1.0);
    p.fgFocusX = getDouble(ps, kFgFocusX, time, 50.0) / 100.0;
    p.fgFocusY = getDouble(ps, kFgFocusY, time, 50.0) / 100.0;
    p.fgPosX = getDouble(ps, kFgPosX, time, 50.0) / 100.0;
    p.fgPosY = getDouble(ps, kFgPosY, time, 50.0) / 100.0;
    p.fgScale = getDouble(ps, kFgSize, time, 100.0) / 100.0;
    p.blurX = getDouble(ps, kBlurX, time, 40.0);
    p.blurY = getDouble(ps, kBlurY, time, 40.0);
    p.bgZoom = getDouble(ps, kBgZoom, time, 1.0);
    p.bgBrightness = getDouble(ps, kBgBrightness, time, 100.0) / 100.0;
    p.detectMode = lz::clampv(getInt(ps, kDetect, time, lz::DetectAuto), 0, 2);
    p.sourceAspect = kAspectValues[lz::clampv(getInt(ps, kAspect, time, 0), 0, kNumAspects - 1)];

    // Layout frame: the project frame (in render-scaled pixels) when the output
    // image covers it (host honoured our RoD); otherwise the output image itself.
    // (VEGAS ignores the RoD: an Event FX gets only the event's footprint, so the
    // event itself must cover the frame -- see "Landscapize Selected Events.cs".)
    double rs[2] = {1.0, 1.0};
    if (gProp->propGetDoubleN(inArgs, kOfxImageEffectPropRenderScale, 2, rs) != kOfxStatOK || !(rs[0] > 0) ||
        !(rs[1] > 0))
        rs[0] = rs[1] = 1.0;
    int frame[4] = {dst.x1, dst.y1, dst.x2, dst.y2};
    const char* frameSource = "dst bounds";
    OfxRectD proj;
    double par = 1.0;
    if (getProjectRect(effect, proj, par)) {
        const int pf[4] = {(int)std::lround(proj.x1 * rs[0] / par), (int)std::lround(proj.y1 * rs[1]),
                           (int)std::lround(proj.x2 * rs[0] / par), (int)std::lround(proj.y2 * rs[1])};
        const bool dstContainsProj = dst.x1 <= pf[0] && dst.y1 <= pf[1] && dst.x2 >= pf[2] && dst.y2 >= pf[3];
        if (pf[2] > pf[0] && pf[3] > pf[1] && dstContainsProj) {
            memcpy(frame, pf, sizeof frame);
            frameSource = "project";
        } else {
            frameSource = "dst bounds (output smaller than project frame)";
        }
    }

    lz::Rect detected;
    const bool done = lz::process(src, dst, frame, window, p,
                                  [effect] { return gEffect->abort(effect) != 0; }, &detected);
    logf("render t=%g rs=(%g,%g) window=(%d,%d,%d,%d) src=(%d,%d,%d,%d)%s dst=(%d,%d,%d,%d) "
         "frame=(%d,%d,%d,%d) from %s; picture in src: x %d-%d, y %d-%d (top-down)",
         time, rs[0], rs[1], window[0], window[1], window[2], window[3], src.x1, src.y1, src.x2, src.y2,
         srcImg.img ? "" : "[none]", dst.x1, dst.y1, dst.x2, dst.y2, frame[0], frame[1], frame[2], frame[3],
         frameSource, detected.x0, detected.x1, detected.y0, detected.y1);
    return done ? kOfxStatOK : kOfxStatFailed;
}

// ---------------------------------------------------------------------------
// Entry points

OfxStatus mainEntry(const char* action, const void* handle, OfxPropertySetHandle inArgs,
                    OfxPropertySetHandle outArgs) {
    try {
        OfxImageEffectHandle effect = (OfxImageEffectHandle)handle;
        if (!strcmp(action, kOfxActionLoad)) return onLoad();
        if (!strcmp(action, kOfxActionDescribe)) return describe(effect);
        if (!strcmp(action, kOfxImageEffectActionDescribeInContext)) return describeInContext(effect);
        if (!strcmp(action, kOfxImageEffectActionRender)) return render(effect, inArgs);
        if (!strcmp(action, kOfxImageEffectActionGetRegionOfDefinition))
            return getRegionOfDefinition(effect, inArgs, outArgs);
        if (!strcmp(action, kOfxActionCreateInstance) || !strcmp(action, kOfxActionDestroyInstance) ||
            !strcmp(action, kOfxActionUnload))
            return kOfxStatOK;
    } catch (const std::bad_alloc&) {
        return kOfxStatErrMemory;
    } catch (...) {
        return kOfxStatFailed;
    }
    return kOfxStatReplyDefault;
}

void setHost(OfxHost* host) { gHost = host; }

OfxPlugin gPlugin = {kOfxImageEffectPluginApi, 1, LZ_PLUGIN_ID, LZ_VERSION_MAJOR, LZ_VERSION_MINOR,
                     setHost, mainEntry};

}  // namespace

OfxExport int OfxGetNumberOfPlugins(void) { return 1; }

OfxExport OfxPlugin* OfxGetPlugin(int nth) { return nth == 0 ? &gPlugin : nullptr; }
