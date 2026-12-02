#include "ofx_min.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static OfxHost *gHost = NULL;
static const OfxPropertySuiteV1 *gPropSuite = NULL;
static const OfxImageEffectSuiteV1 *gEffectSuite = NULL;
static const OfxParameterSuiteV1 *gParamSuite = NULL;

typedef struct {
    int x, y;
    float score;
    float luma;
    int id;
    int age;
} TrackPoint;

typedef struct {
    int x, y;
    int id;
    int age;
    int active;
} ActiveTrack;

static ActiveTrack gTracks[150];
static double gLastTime = -1e9;
static int gNextId = 1000;

/* 5x7 monospace bitmap font for '0'-'9', '#', '-' */
static const uint8_t FONT_5X7[12][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, /* 0 */
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, /* 1 */
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, /* 2 */
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}, /* 3 */
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, /* 4 */
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, /* 5 */
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, /* 6 */
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, /* 7 */
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, /* 8 */
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, /* 9 */
    {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}, /* # (10) */
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}  /* - (11) */
};

static int char_to_font_idx(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c == '#') return 10;
    if (c == '-') return 11;
    return -1;
}

typedef struct {
    void *data;
    int rowBytes;
    int x1, y1, x2, y2;
    int isFloat;
} ImageBuf;

static inline void blend_pixel(const ImageBuf *buf, int x, int y, float r, float g, float b, float a) {
    if (x < buf->x1 || x >= buf->x2 || y < buf->y1 || y >= buf->y2) return;
    int lx = x - buf->x1;
    int ly = y - buf->y1;
    if (buf->isFloat) {
        float *p = (float *)((uint8_t *)buf->data + (ptrdiff_t)ly * (ptrdiff_t)buf->rowBytes) + lx * 4;
        float inv = 1.0f - a;
        p[0] = p[0] * inv + r * a;
        p[1] = p[1] * inv + g * a;
        p[2] = p[2] * inv + b * a;
    } else {
        uint8_t *p = (uint8_t *)buf->data + (ptrdiff_t)ly * (ptrdiff_t)buf->rowBytes + lx * 4;
        float inv = 1.0f - a;
        int nr = (int)(p[0] * inv + r * 255.0f * a);
        int ng = (int)(p[1] * inv + g * 255.0f * a);
        int nb = (int)(p[2] * inv + b * 255.0f * a);
        p[0] = (uint8_t)(nr > 255 ? 255 : (nr < 0 ? 0 : nr));
        p[1] = (uint8_t)(ng > 255 ? 255 : (ng < 0 ? 0 : ng));
        p[2] = (uint8_t)(nb > 255 ? 255 : (nb < 0 ? 0 : nb));
    }
}

static inline float sample_luma(const ImageBuf *buf, int x, int y) {
    if (x < buf->x1) x = buf->x1;
    if (x >= buf->x2) x = buf->x2 - 1;
    if (y < buf->y1) y = buf->y1;
    if (y >= buf->y2) y = buf->y2 - 1;
    int lx = x - buf->x1;
    int ly = y - buf->y1;
    if (buf->isFloat) {
        const float *p = (const float *)((const uint8_t *)buf->data + (ptrdiff_t)ly * (ptrdiff_t)buf->rowBytes) + lx * 4;
        return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
    } else {
        const uint8_t *p = (const uint8_t *)buf->data + (ptrdiff_t)ly * (ptrdiff_t)buf->rowBytes + lx * 4;
        return (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f;
    }
}

static void draw_line(const ImageBuf *buf, int x0, int y0, int x1, int y1, float r, float g, float b, float a) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, e2;
    for (;;) {
        blend_pixel(buf, x0, y0, r, g, b, a);
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void draw_box(const ImageBuf *buf, int cx, int cy, int halfW, int halfH, int thickness, float r, float g, float b, float a) {
    int x0 = cx - halfW, x1 = cx + halfW;
    int y0 = cy - halfH, y1 = cy + halfH;
    for (int t = 0; t < thickness; ++t) {
        for (int x = x0; x <= x1; ++x) {
            blend_pixel(buf, x, y0 + t, r, g, b, a);
            blend_pixel(buf, x, y1 - t, r, g, b, a);
        }
        for (int y = y0 + thickness; y <= y1 - thickness; ++y) {
            blend_pixel(buf, x0 + t, y, r, g, b, a);
            blend_pixel(buf, x1 - t, y, r, g, b, a);
        }
    }
}

static void draw_text(const ImageBuf *buf, int x, int y, const char *str, int scale, float r, float g, float b, float a) {
    int curX = x;
    for (int i = 0; str[i] != '\0'; ++i) {
        int idx = char_to_font_idx(str[i]);
        if (idx >= 0) {
            for (int row = 0; row < 7; ++row) {
                uint8_t bits = FONT_5X7[idx][row];
                for (int col = 0; col < 5; ++col) {
                    if (bits & (1 << (4 - col))) {
                        for (int sy = 0; sy < scale; ++sy) {
                            for (int sx = 0; sx < scale; ++sx) {
                                blend_pixel(buf, curX + col * scale + sx, y + row * scale + sy, r, g, b, a);
                            }
                        }
                    }
                }
            }
        }
        curX += 6 * scale;
    }
}

static int cmp_points_desc(const void *a, const void *b) {
    float sa = ((const TrackPoint *)a)->score;
    float sb = ((const TrackPoint *)b)->score;
    if (sb > sa) return 1;
    if (sb < sa) return -1;
    return 0;
}

static void define_int_param(OfxParamSetHandle paramSet, const char *name, const char *label, int def, int minV, int maxV) {
    OfxPropertySetHandle p;
    gParamSuite->paramDefine(paramSet, kOfxParamTypeInteger, name, &p);
    gPropSuite->propSetString(p, kOfxPropLabel, 0, label);
    gPropSuite->propSetInt(p, kOfxParamPropDefault, 0, def);
    gPropSuite->propSetInt(p, kOfxParamPropMin, 0, minV);
    gPropSuite->propSetInt(p, kOfxParamPropMax, 0, maxV);
    gPropSuite->propSetInt(p, kOfxParamPropDisplayMin, 0, minV);
    gPropSuite->propSetInt(p, kOfxParamPropDisplayMax, 0, maxV);
}

static void define_double_param(OfxParamSetHandle paramSet, const char *name, const char *label, double def, double minV, double maxV) {
    OfxPropertySetHandle p;
    gParamSuite->paramDefine(paramSet, kOfxParamTypeDouble, name, &p);
    gPropSuite->propSetString(p, kOfxPropLabel, 0, label);
    gPropSuite->propSetDouble(p, kOfxParamPropDefault, 0, def);
    gPropSuite->propSetDouble(p, kOfxParamPropMin, 0, minV);
    gPropSuite->propSetDouble(p, kOfxParamPropMax, 0, maxV);
    gPropSuite->propSetDouble(p, kOfxParamPropDisplayMin, 0, minV);
    gPropSuite->propSetDouble(p, kOfxParamPropDisplayMax, 0, maxV);
}

static void define_bool_param(OfxParamSetHandle paramSet, const char *name, const char *label, int def) {
    OfxPropertySetHandle p;
    gParamSuite->paramDefine(paramSet, kOfxParamTypeBoolean, name, &p);
    gPropSuite->propSetString(p, kOfxPropLabel, 0, label);
    gPropSuite->propSetInt(p, kOfxParamPropDefault, 0, def);
}

static void define_rgba_param(OfxParamSetHandle paramSet, const char *name, const char *label, double r, double g, double b, double a) {
    OfxPropertySetHandle p;
    gParamSuite->paramDefine(paramSet, kOfxParamTypeRGBA, name, &p);
    gPropSuite->propSetString(p, kOfxPropLabel, 0, label);
    gPropSuite->propSetDouble(p, kOfxParamPropDefault, 0, r);
    gPropSuite->propSetDouble(p, kOfxParamPropDefault, 1, g);
    gPropSuite->propSetDouble(p, kOfxParamPropDefault, 2, b);
    gPropSuite->propSetDouble(p, kOfxParamPropDefault, 3, a);
}

static OfxStatus action_describe(OfxImageEffectHandle effect) {
    OfxPropertySetHandle effectProps;
    gEffectSuite->getPropertySet(effect, &effectProps);
    gPropSuite->propSetString(effectProps, kOfxPropLabel, 0, "Blob Tracker");
    gPropSuite->propSetString(effectProps, kOfxPropShortLabel, 0, "BlobTracker");
    gPropSuite->propSetString(effectProps, kOfxPropLongLabel, 0, "TouchDesigner-style Blob & Feature Tracker");
    gPropSuite->propSetString(effectProps, "OfxImageEffectPluginPropGrouping", 0, "Iris FX");

    gPropSuite->propSetString(effectProps, kOfxImageEffectPropSupportedContexts, 0, kOfxImageEffectContextFilter);
    gPropSuite->propSetString(effectProps, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthByte);
    gPropSuite->propSetString(effectProps, kOfxImageEffectPropSupportedPixelDepths, 1, kOfxBitDepthFloat);
    gPropSuite->propSetInt(effectProps, kOfxImageEffectPropSupportsMultiResolution, 0, 1);
    gPropSuite->propSetInt(effectProps, kOfxImageEffectPropSupportsTiles, 0, 0);
    gPropSuite->propSetInt(effectProps, "OfxImageEffectPluginPropFieldRenderTwiceAlways", 0, 0);
    gPropSuite->propSetString(effectProps, "OfxImageEffectPropRenderThreadSafety", 0, "OfxImageEffectRenderUnsafe");
    return kOfxStatOK;
}

static OfxStatus action_describe_in_context(OfxImageEffectHandle effect) {
    OfxPropertySetHandle srcProps, dstProps;
    gEffectSuite->clipDefine(effect, kOfxImageEffectSimpleSourceClipName, &srcProps);
    gPropSuite->propSetString(srcProps, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
    gPropSuite->propSetString(srcProps, "OfxImageClipPropFieldExtraction", 0, "OfxImageFieldBoth");

    gEffectSuite->clipDefine(effect, kOfxImageEffectOutputClipName, &dstProps);
    gPropSuite->propSetString(dstProps, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
    gPropSuite->propSetString(dstProps, "OfxImageClipPropFieldExtraction", 0, "OfxImageFieldBoth");

    OfxParamSetHandle paramSet;
    gEffectSuite->getParamSet(effect, &paramSet);

    define_double_param(paramSet, "threshold", "Threshold", 0.72, 0.0, 1.0);
    define_int_param(paramSet, "maxPoints", "Max Points", 40, 1, 150);
    define_int_param(paramSet, "minDist", "Min Distance", 45, 5, 300);
    define_int_param(paramSet, "gridStep", "Grid Step", 8, 4, 24);

    define_int_param(paramSet, "trackRadius", "Next Point Range (px)", 45, 5, 300);
    define_int_param(paramSet, "maxHoldFrames", "Max Hold Frames (0=Inf)", 60, 0, 300);

    define_bool_param(paramSet, "showBoxes", "Show Boxes", 1);
    define_int_param(paramSet, "boxWidth", "Box Width", 22, 4, 150);
    define_int_param(paramSet, "boxHeight", "Box Height", 22, 4, 150);
    define_int_param(paramSet, "boxThickness", "Box Thickness", 2, 1, 10);
    define_rgba_param(paramSet, "boxColor", "Box Color", 1.0, 1.0, 1.0, 0.9);

    define_bool_param(paramSet, "showLines", "Show Lines", 1);
    define_int_param(paramSet, "linkRadius", "Link Radius", 180, 0, 600);
    define_int_param(paramSet, "maxLinks", "Max Links Per Point", 4, 1, 10);
    define_double_param(paramSet, "lineOpacity", "Line Opacity", 0.65, 0.0, 1.0);
    define_rgba_param(paramSet, "lineColor", "Line Color", 1.0, 1.0, 1.0, 0.9);

    define_bool_param(paramSet, "showIds", "Show Values", 1);
    define_int_param(paramSet, "labelMode", "Value Mode (0:ID 1:XY 2:Luma 3:Age)", 0, 0, 3);
    define_int_param(paramSet, "textScale", "Text Scale", 2, 1, 6);
    define_rgba_param(paramSet, "textColor", "Text Color", 1.0, 1.0, 1.0, 0.95);

    /* Flat Regions section */
    define_bool_param(paramSet, "flatEnable", "Flat: Enable Regions", 1);
    define_int_param(paramSet, "flatMax", "Flat: Max Regions", 15, 1, 60);
    define_double_param(paramSet, "flatTol", "Flat: Tolerance", 0.06, 0.01, 0.30);
    define_int_param(paramSet, "flatMinSize", "Flat: Min Size", 20, 8, 200);
    define_int_param(paramSet, "flatMaxSize", "Flat: Max Size", 240, 20, 600);
    define_int_param(paramSet, "flatMinDist", "Flat: Min Distance", 60, 10, 300);
    define_int_param(paramSet, "flatThick", "Flat: Border Thickness", 2, 1, 10);
    define_double_param(paramSet, "flatFill", "Flat: Fill Opacity", 0.15, 0.0, 1.0);
    define_bool_param(paramSet, "flatShowVal", "Flat: Show Size (W-H)", 1);
    define_rgba_param(paramSet, "flatColor", "Flat: Color", 0.2, 0.85, 1.0, 0.85);

    return kOfxStatOK;
}

static OfxStatus action_render(OfxImageEffectHandle effect, OfxPropertySetHandle inArgs) {
    OfxTime time = 0.0;
    gPropSuite->propGetDouble(inArgs, kOfxImageEffectPropTime, 0, &time);

    OfxImageClipHandle srcClip = NULL, dstClip = NULL;
    gEffectSuite->clipGetHandle(effect, kOfxImageEffectSimpleSourceClipName, &srcClip, NULL);
    gEffectSuite->clipGetHandle(effect, kOfxImageEffectOutputClipName, &dstClip, NULL);

    OfxPropertySetHandle srcImg = NULL, dstImg = NULL;
    if (gEffectSuite->clipGetImage(srcClip, time, NULL, &srcImg) != kOfxStatOK || !srcImg) {
        return kOfxStatFailed;
    }
    if (gEffectSuite->clipGetImage(dstClip, time, NULL, &dstImg) != kOfxStatOK || !dstImg) {
        gEffectSuite->clipReleaseImage(srcImg);
        return kOfxStatFailed;
    }

    void *srcData = NULL, *dstData = NULL;
    int srcRowBytes = 0, dstRowBytes = 0;
    int srcBounds[4] = {0, 0, 0, 0};
    int dstBounds[4] = {0, 0, 0, 0};
    int rw[4] = {0, 0, 0, 0};
    char *depthStr = NULL;

    gPropSuite->propGetIntN(inArgs, kOfxImageEffectPropRenderWindow, 4, rw);
    gPropSuite->propGetPointer(srcImg, kOfxImagePropData, 0, &srcData);
    gPropSuite->propGetInt(srcImg, kOfxImagePropRowBytes, 0, &srcRowBytes);
    gPropSuite->propGetIntN(srcImg, kOfxImagePropBounds, 4, srcBounds);
    gPropSuite->propGetPointer(dstImg, kOfxImagePropData, 0, &dstData);
    gPropSuite->propGetInt(dstImg, kOfxImagePropRowBytes, 0, &dstRowBytes);
    gPropSuite->propGetIntN(dstImg, kOfxImagePropBounds, 4, dstBounds);
    gPropSuite->propGetString(dstImg, kOfxImagePropPixelDepth, 0, &depthStr);

    int isFloat = (depthStr && strcmp(depthStr, kOfxBitDepthFloat) == 0);
    int x1 = rw[2] > rw[0] ? rw[0] : dstBounds[0];
    int y1 = rw[3] > rw[1] ? rw[1] : dstBounds[1];
    int x2 = rw[2] > rw[0] ? rw[2] : dstBounds[2];
    int y2 = rw[3] > rw[1] ? rw[3] : dstBounds[3];
    if (x1 < srcBounds[0]) x1 = srcBounds[0];
    if (y1 < srcBounds[1]) y1 = srcBounds[1];
    if (x1 < dstBounds[0]) x1 = dstBounds[0];
    if (y1 < dstBounds[1]) y1 = dstBounds[1];
    if (x2 > srcBounds[2]) x2 = srcBounds[2];
    if (y2 > srcBounds[3]) y2 = srcBounds[3];
    if (x2 > dstBounds[2]) x2 = dstBounds[2];
    if (y2 > dstBounds[3]) y2 = dstBounds[3];

    int w = x2 - x1;
    int h = y2 - y1;
    int pxSize = isFloat ? 16 : 4;
    int bytesPerRow = w * pxSize;

    if (!srcData || !dstData || w <= 0 || h <= 0) {
        gEffectSuite->clipReleaseImage(srcImg);
        gEffectSuite->clipReleaseImage(dstImg);
        return kOfxStatFailed;
    }

    for (int y = y1; y < y2; ++y) {
        memcpy((uint8_t *)dstData + (ptrdiff_t)(y - dstBounds[1]) * (ptrdiff_t)dstRowBytes + (ptrdiff_t)(x1 - dstBounds[0]) * pxSize,
               (const uint8_t *)srcData + (ptrdiff_t)(y - srcBounds[1]) * (ptrdiff_t)srcRowBytes + (ptrdiff_t)(x1 - srcBounds[0]) * pxSize,
               (size_t)bytesPerRow);
    }

    OfxParamSetHandle paramSet;
    gEffectSuite->getParamSet(effect, &paramSet);

    double threshold = 0.72, lineOpacity = 0.65;
    int maxPoints = 40, minDist = 45, gridStep = 8;
    int trackRadius = 45, maxHoldFrames = 60;
    int showBoxes = 1, boxWidth = 22, boxHeight = 22, boxThickness = 2;
    int showLines = 1, linkRadius = 180, maxLinks = 4;
    int showIds = 1, labelMode = 0, textScale = 2;
    double bR = 1.0, bG = 1.0, bB = 1.0, bA = 0.9;
    double lR = 1.0, lG = 1.0, lB = 1.0, lA = 0.9;
    double tR = 1.0, tG = 1.0, tB = 1.0, tA = 0.95;

    int flatEnable = 1, flatMax = 15, flatMinSize = 20, flatMaxSize = 240, flatMinDist = 60, flatThick = 2, flatShowVal = 1;
    double flatTol = 0.06, flatFill = 0.15;
    double fR = 0.2, fG = 0.85, fB = 1.0, fA = 0.85;

    OfxParamHandle ph;
    if (gParamSuite->paramGetHandle(paramSet, "threshold", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &threshold);
    if (gParamSuite->paramGetHandle(paramSet, "maxPoints", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &maxPoints);
    if (gParamSuite->paramGetHandle(paramSet, "minDist", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &minDist);
    if (gParamSuite->paramGetHandle(paramSet, "gridStep", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &gridStep);
    if (gParamSuite->paramGetHandle(paramSet, "trackRadius", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &trackRadius);
    if (gParamSuite->paramGetHandle(paramSet, "maxHoldFrames", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &maxHoldFrames);
    if (gParamSuite->paramGetHandle(paramSet, "showBoxes", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &showBoxes);
    if (gParamSuite->paramGetHandle(paramSet, "boxWidth", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &boxWidth);
    if (gParamSuite->paramGetHandle(paramSet, "boxHeight", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &boxHeight);
    if (gParamSuite->paramGetHandle(paramSet, "boxThickness", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &boxThickness);
    if (gParamSuite->paramGetHandle(paramSet, "boxColor", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &bR, &bG, &bB, &bA);
    if (gParamSuite->paramGetHandle(paramSet, "showLines", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &showLines);
    if (gParamSuite->paramGetHandle(paramSet, "linkRadius", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &linkRadius);
    if (gParamSuite->paramGetHandle(paramSet, "maxLinks", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &maxLinks);
    if (gParamSuite->paramGetHandle(paramSet, "lineOpacity", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &lineOpacity);
    if (gParamSuite->paramGetHandle(paramSet, "lineColor", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &lR, &lG, &lB, &lA);
    if (gParamSuite->paramGetHandle(paramSet, "showIds", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &showIds);
    if (gParamSuite->paramGetHandle(paramSet, "labelMode", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &labelMode);
    if (gParamSuite->paramGetHandle(paramSet, "textScale", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &textScale);
    if (gParamSuite->paramGetHandle(paramSet, "textColor", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &tR, &tG, &tB, &tA);

    if (gParamSuite->paramGetHandle(paramSet, "flatEnable", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatEnable);
    if (gParamSuite->paramGetHandle(paramSet, "flatMax", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatMax);
    if (gParamSuite->paramGetHandle(paramSet, "flatTol", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatTol);
    if (gParamSuite->paramGetHandle(paramSet, "flatMinSize", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatMinSize);
    if (gParamSuite->paramGetHandle(paramSet, "flatMaxSize", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatMaxSize);
    if (gParamSuite->paramGetHandle(paramSet, "flatMinDist", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatMinDist);
    if (gParamSuite->paramGetHandle(paramSet, "flatThick", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatThick);
    if (gParamSuite->paramGetHandle(paramSet, "flatFill", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatFill);
    if (gParamSuite->paramGetHandle(paramSet, "flatShowVal", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &flatShowVal);
    if (gParamSuite->paramGetHandle(paramSet, "flatColor", &ph, NULL) == kOfxStatOK) gParamSuite->paramGetValueAtTime(ph, time, &fR, &fG, &fB, &fA);

    if (gridStep < 2) gridStep = 2;

    ImageBuf dstBuf = { dstData, dstRowBytes, dstBounds[0], dstBounds[1], dstBounds[2], dstBounds[3], isFloat };

    int maxCands = 65536;
    TrackPoint *cands = (TrackPoint *)malloc(sizeof(TrackPoint) * (size_t)maxCands);
    int candCount = 0;

    if (cands) {
        for (int y = dstBuf.y1 + gridStep; y < dstBuf.y2 - gridStep && candCount < maxCands; y += gridStep) {
            for (int x = dstBuf.x1 + gridStep; x < dstBuf.x2 - gridStep && candCount < maxCands; x += gridStep) {
                float c = sample_luma(&dstBuf, x, y);
                if (c < (float)threshold) continue;
                float n1 = sample_luma(&dstBuf, x - gridStep, y);
                float n2 = sample_luma(&dstBuf, x + gridStep, y);
                float n3 = sample_luma(&dstBuf, x, y - gridStep);
                float n4 = sample_luma(&dstBuf, x, y + gridStep);
                if (c >= n1 && c >= n2 && c >= n3 && c >= n4) {
                    float contrast = c - 0.25f * (n1 + n2 + n3 + n4);
                    cands[candCount].x = x;
                    cands[candCount].y = y;
                    cands[candCount].luma = c;
                    cands[candCount].score = c + contrast * 0.5f;
                    cands[candCount].id = 0;
                    cands[candCount].age = 0;
                    candCount++;
                }
            }
        }

        qsort(cands, (size_t)candCount, sizeof(TrackPoint), cmp_points_desc);

        TrackPoint selected[150];
        int selCount = 0;
        int minDistSq = minDist * minDist;
        int limit = maxPoints > 150 ? 150 : (maxPoints < 1 ? 1 : maxPoints);

        for (int i = 0; i < candCount && selCount < limit; ++i) {
            int ok = 1;
            for (int j = 0; j < selCount; ++j) {
                int dx = cands[i].x - selected[j].x;
                int dy = cands[i].y - selected[j].y;
                if (dx * dx + dy * dy < minDistSq) {
                    ok = 0;
                    break;
                }
            }
            if (ok) {
                selected[selCount++] = cands[i];
            }
        }

        /* Temporal tracking for ID persistence and maxHoldFrames */
        int isNewFrame = (fabs(time - gLastTime) > 1e-6);
        int trackRadSq = trackRadius * trackRadius;
        int usedTrack[150] = {0};

        for (int i = 0; i < selCount; ++i) {
            int bestIdx = -1;
            int bestD2 = trackRadSq + 1;
            for (int t = 0; t < 150; ++t) {
                if (!gTracks[t].active || usedTrack[t]) continue;
                int dx = selected[i].x - gTracks[t].x;
                int dy = selected[i].y - gTracks[t].y;
                int d2 = dx * dx + dy * dy;
                if (d2 < bestD2) {
                    bestD2 = d2;
                    bestIdx = t;
                }
            }
            if (bestIdx >= 0) {
                usedTrack[bestIdx] = 1;
                int nextAge = gTracks[bestIdx].age + (isNewFrame ? 1 : 0);
                if (maxHoldFrames > 0 && nextAge >= maxHoldFrames) {
                    selected[i].id = gNextId++;
                    selected[i].age = 0;
                } else {
                    selected[i].id = gTracks[bestIdx].id;
                    selected[i].age = nextAge;
                }
            } else {
                selected[i].id = gNextId++;
                selected[i].age = 0;
            }
            if (gNextId > 9999) gNextId = 1000;
        }

        if (isNewFrame) {
            memset(gTracks, 0, sizeof(gTracks));
            for (int i = 0; i < selCount; ++i) {
                gTracks[i].x = selected[i].x;
                gTracks[i].y = selected[i].y;
                gTracks[i].id = selected[i].id;
                gTracks[i].age = selected[i].age;
                gTracks[i].active = 1;
            }
            gLastTime = time;
        }

        int scaleMul = (int)roundf((float)h / 540.0f);
        if (scaleMul < 1) scaleMul = 1;
        int effBoxThick = boxThickness * scaleMul;
        int effTextScale = textScale * scaleMul;
        int effHalfW = (boxWidth * scaleMul) / 2;
        int effHalfH = (boxHeight * scaleMul) / 2;

        if (showLines && linkRadius > 0) {
            int effLinkRad = linkRadius * scaleMul;
            int linkSq = effLinkRad * effLinkRad;
            for (int i = 0; i < selCount; ++i) {
                int links = 0;
                for (int j = i + 1; j < selCount && links < maxLinks; ++j) {
                    int dx = selected[i].x - selected[j].x;
                    int dy = selected[i].y - selected[j].y;
                    int d2 = dx * dx + dy * dy;
                    if (d2 <= linkSq) {
                        float falloff = 1.0f - (float)d2 / (float)linkSq;
                        float la = (float)lA * (float)lineOpacity * falloff;
                        for (int t = 0; t < scaleMul; ++t) {
                            draw_line(&dstBuf, selected[i].x, selected[i].y + t,
                                      selected[j].x, selected[j].y + t, (float)lR, (float)lG, (float)lB, la);
                        }
                        links++;
                    }
                }
            }
        }

        for (int i = 0; i < selCount; ++i) {
            if (showBoxes) {
                draw_box(&dstBuf, selected[i].x, selected[i].y, effHalfW, effHalfH, effBoxThick, (float)bR, (float)bG, (float)bB, (float)bA);
            }
            if (showIds) {
                char label[24];
                if (labelMode == 1) {
                    snprintf(label, sizeof(label), "%d-%d", selected[i].x, selected[i].y);
                } else if (labelMode == 2) {
                    snprintf(label, sizeof(label), "%d", (int)(selected[i].luma * 255.0f));
                } else if (labelMode == 3) {
                    snprintf(label, sizeof(label), "%d", selected[i].age);
                } else {
                    snprintf(label, sizeof(label), "%d", selected[i].id);
                }
                draw_text(&dstBuf, selected[i].x + effHalfW + 4 * scaleMul, selected[i].y - effHalfH, label, effTextScale, (float)tR, (float)tG, (float)tB, (float)tA);
            }
        }

        free(cands);
    }

    /* Flat Regions mode: scan full frame, sort by area desc, pick evenly */
    if (flatEnable && flatMax > 0) {
        typedef struct { int lx, rx, ty, by, area; } FlatCand;
        FlatCand fCands[512];
        int fCandCount = 0;

        int scaleMul = (int)roundf((float)h / 540.0f);
        if (scaleMul < 1) scaleMul = 1;
        int effFlatThick = flatThick * scaleMul;
        int effTextScale = textScale * scaleMul;
        int effMinSize = flatMinSize * scaleMul;
        int effMaxSize = flatMaxSize * scaleMul;
        int effMinDist = flatMinDist * scaleMul;
        int maxHalf = effMaxSize / 2;
        int fStep = h / 24;
        if (fStep < 16) fStep = 16;
        int growStep = 4 * scaleMul;

        for (int y = dstBuf.y1 + fStep; y < dstBuf.y2 - fStep && fCandCount < 512; y += fStep) {
            for (int x = dstBuf.x1 + fStep; x < dstBuf.x2 - fStep && fCandCount < 512; x += fStep) {
                float c = sample_luma(&dstBuf, x, y);
                float tol = (float)flatTol;
                int probe = 8 * scaleMul;
                if (fabsf(sample_luma(&dstBuf, x - probe, y) - c) > tol ||
                    fabsf(sample_luma(&dstBuf, x + probe, y) - c) > tol ||
                    fabsf(sample_luma(&dstBuf, x, y - probe) - c) > tol ||
                    fabsf(sample_luma(&dstBuf, x, y + probe) - c) > tol) {
                    continue;
                }

                int lx = x, rx = x, ty = y, by = y;
                while (x - lx < maxHalf && lx - growStep >= dstBuf.x1 && fabsf(sample_luma(&dstBuf, lx - growStep, y) - c) <= tol) lx -= growStep;
                while (rx - x < maxHalf && rx + growStep < dstBuf.x2 && fabsf(sample_luma(&dstBuf, rx + growStep, y) - c) <= tol) rx += growStep;
                while (y - ty < maxHalf && ty - growStep >= dstBuf.y1 && fabsf(sample_luma(&dstBuf, x, ty - growStep) - c) <= tol) ty -= growStep;
                while (by - y < maxHalf && by + growStep < dstBuf.y2 && fabsf(sample_luma(&dstBuf, x, by + growStep) - c) <= tol) by += growStep;

                int rw = rx - lx;
                int rh = by - ty;
                if (rw >= effMinSize && rh >= effMinSize) {
                    fCands[fCandCount].lx = lx;
                    fCands[fCandCount].rx = rx;
                    fCands[fCandCount].ty = ty;
                    fCands[fCandCount].by = by;
                    fCands[fCandCount].area = rw * rh;
                    fCandCount++;
                }
            }
        }

        /* Simple selection sort by area descending */
        for (int i = 0; i < fCandCount - 1; ++i) {
            int best = i;
            for (int j = i + 1; j < fCandCount; ++j) {
                if (fCands[j].area > fCands[best].area) best = j;
            }
            if (best != i) {
                FlatCand tmp = fCands[i];
                fCands[i] = fCands[best];
                fCands[best] = tmp;
            }
        }

        int fCount = 0;
        int fCx[60], fCy[60];
        int fMinDistSq = effMinDist * effMinDist;

        for (int i = 0; i < fCandCount && fCount < flatMax && fCount < 60; ++i) {
            int cx = (fCands[i].lx + fCands[i].rx) / 2;
            int cy = (fCands[i].ty + fCands[i].by) / 2;
            int near = 0;
            for (int k = 0; k < fCount; ++k) {
                int dx = cx - fCx[k], dy = cy - fCy[k];
                if (dx * dx + dy * dy < fMinDistSq) { near = 1; break; }
            }
            if (near) continue;

            fCx[fCount] = cx;
            fCy[fCount] = cy;
            fCount++;

            int rw = fCands[i].rx - fCands[i].lx;
            int rh = fCands[i].by - fCands[i].ty;

            if (flatFill > 0.001) {
                float fa = (float)fA * (float)flatFill;
                for (int py = fCands[i].ty; py <= fCands[i].by; ++py) {
                    for (int px = fCands[i].lx; px <= fCands[i].rx; ++px) {
                        blend_pixel(&dstBuf, px, py, (float)fR, (float)fG, (float)fB, fa);
                    }
                }
            }
            draw_box(&dstBuf, cx, cy, rw / 2, rh / 2, effFlatThick, (float)fR, (float)fG, (float)fB, (float)fA);
            if (flatShowVal) {
                char flabel[24];
                snprintf(flabel, sizeof(flabel), "%d-%d", rw, rh);
                draw_text(&dstBuf, fCands[i].lx + 4 * scaleMul, fCands[i].ty + 4 * scaleMul, flabel, effTextScale, (float)fR, (float)fG, (float)fB, (float)fA);
            }
        }
    }

    gEffectSuite->clipReleaseImage(srcImg);
    gEffectSuite->clipReleaseImage(dstImg);
    return kOfxStatOK;
}

static OfxStatus plugin_main(const char *action, const void *handle, OfxPropertySetHandle inArgs, OfxPropertySetHandle outArgs) {
    (void)outArgs;
    if (strcmp(action, kOfxActionLoad) == 0) {
        gPropSuite = (const OfxPropertySuiteV1 *)gHost->fetchSuite(gHost->host, kOfxPropertySuite, 1);
        gEffectSuite = (const OfxImageEffectSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxImageEffectSuite, 1);
        gParamSuite = (const OfxParameterSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxParameterSuite, 1);
        return (gPropSuite && gEffectSuite && gParamSuite) ? kOfxStatOK : kOfxStatErrMissingHostFeature;
    }
    if (strcmp(action, kOfxActionDescribe) == 0) {
        return action_describe((OfxImageEffectHandle)handle);
    }
    if (strcmp(action, kOfxImageEffectActionDescribeInContext) == 0) {
        return action_describe_in_context((OfxImageEffectHandle)handle);
    }
    if (strcmp(action, kOfxImageEffectActionRender) == 0) {
        return action_render((OfxImageEffectHandle)handle, inArgs);
    }
    if (strcmp(action, kOfxActionCreateInstance) == 0 ||
        strcmp(action, kOfxActionDestroyInstance) == 0 ||
        strcmp(action, kOfxActionUnload) == 0 ||
        strcmp(action, "OfxImageEffectActionBeginSequenceRender") == 0 ||
        strcmp(action, "OfxImageEffectActionEndSequenceRender") == 0) {
        return kOfxStatOK;
    }
    return kOfxStatReplyDefault;
}

static void set_host(OfxHost *host) {
    gHost = host;
}

static OfxPlugin gPlugin = {
    kOfxImageEffectPluginApi,
    kOfxImageEffectPluginApiVersion,
    "com.iris.BlobTracker",
    1,
    0,
    set_host,
    plugin_main
};

OfxExport int OfxGetNumberOfPlugins(void) {
    return 1;
}

OfxExport OfxPlugin *OfxGetPlugin(int nth) {
    return (nth == 0) ? &gPlugin : NULL;
}
