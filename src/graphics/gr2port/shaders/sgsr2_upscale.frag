#version 320 es
// SPDX-FileCopyrightText: Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: BSD-3-Clause

// Snapdragon Game Super Resolution 2's upscale pass, of Qualcomm's 3-pass compute variant
// (sgsr/v2/include/glsl_3_pass_cs/sgsr2_upscale.comp), as a fragment program over the picture, as
// Qualcomm's faster 2-pass variant draws its upscale: the history goes to the first target and the
// colour to the second. Built with SRGB, the second target is the picture's R8G8B8A8_UNORM image,
// which takes the sRGB, encoded as the antialias program's output is.

#extension GL_GOOGLE_include_directive : require

// The packed colour needs 32-bit integers, which a fragment program does not take by default.
precision highp float;
precision highp int;

layout(set = 0, binding = 0) uniform highp sampler2D PrevHistoryOutput;
layout(set = 0, binding = 1) uniform highp sampler2D MotionDepthClipAlphaBuffer;
layout(set = 0, binding = 2) uniform highp usampler2D YCoCgColor;
layout(location = 0) out mediump vec4 HistoryOutput;
layout(location = 1) out mediump vec4 SceneColorOutput;

#ifdef SRGB
// The antialias program's encoding: 12.92 x below 0.0031308, else 1.055 x^(1/2.4) - 0.055.
float Encode(float x) {
    float curve = uintBitsToFloat(0x3f870a3du) *
                      exp2(uintBitsToFloat(0x3ed55555u) * log2(max(0.0, x))) +
                  uintBitsToFloat(0xbd6147aeu);
    return uintBitsToFloat(0x3b4d2e1cu) > x ? uintBitsToFloat(0x414eb852u) * x : curve;
}
#endif

#include "sgsr2_params.glsl"

// As Qualcomm's 2-pass fragment variant, the colour math runs at medium precision, which Adreno
// GPUs take at twice the rate, and the places in the pictures at high precision.
precision mediump float;

float FastLanczos(float base) {
    float y = base - 1.0f;
    float y2 = y * y;
    float y_temp = 0.75f * y + y2;
    return y_temp * y2;
}

// Each channel's bits shift down before they turn into floats: a medium-precision float does not
// hold the green channel's bits in place.
vec3 DecodeColor(uint sample32) {
    uint x11 = sample32 >> 21u;
    uint y11 = (sample32 >> 10u) & 2047u;
    uint z10 = sample32 & 1023u;
    vec3 samplecolor;
    samplecolor.x = (float(x11) * (1.0 / 2047.5));
    samplecolor.y = (float(y11) * (1.0 / 2047.5)) - 0.5;
    samplecolor.z = (float(z10) * (1.0 / 1023.5)) - 0.5;

    return samplecolor;
}

void main() {
    float Biasmax_viewportXScale =
        min(float(params.displaySize.x) / float(params.renderSize.x), 1.99);
    float scalefactor =
        min(20.0, pow((float(params.displaySize.x) / float(params.renderSize.x)) *
                          (float(params.displaySize.y) / float(params.renderSize.y)),
                      3.0));
    highp vec2 HistoryInfoViewportSizeInverse = params.displaySizeRcp;
    highp vec2 HistoryInfoViewportSize = vec2(params.displaySize);
    highp vec2 InputJitter = params.jitterOffset;
    highp vec2 InputInfoViewportSize = vec2(params.renderSize);
    highp vec2 Hruv =
        (vec2(uvec2(gl_FragCoord.xy)) + vec2(0.5)) * HistoryInfoViewportSizeInverse;
    highp vec2 Jitteruv;
    Jitteruv.x = clamp(Hruv.x + (InputJitter.x * params.renderSizeRcp.x), 0.0, 1.0);
    Jitteruv.y = clamp(Hruv.y + (InputJitter.y * params.renderSizeRcp.y), 0.0, 1.0);

    ivec2 InputPos = ivec2(Jitteruv * InputInfoViewportSize);

    //vec2 Motion = texelFetch(MotionDepthClipAlphaBuffer, InputPos, 0).xy;
    float alphab = texelFetch(MotionDepthClipAlphaBuffer, InputPos, 0).w;
    highp vec3 mda = textureLod(MotionDepthClipAlphaBuffer, Jitteruv, 0.0).xyz;
    highp vec2 Motion = mda.xy;

    ///ScreenPosToViewportScale&Bias
    highp vec2 PrevUV;
    PrevUV.x = clamp(-0.5 * Motion.x + Hruv.x, 0.0, 1.0);
    // GR2port's clip space has y up.
    PrevUV.y = clamp(0.5 * Motion.y + Hruv.y, 0.0, 1.0);

    float depthfactor = mda.z;
    float history_value = fract(alphab); // clamp(alpha, 0.0f, 1.0f);
    float alphamask = (alphab - history_value) * 0.001f;
    history_value *= 2.0;

    vec4 History = textureLod(PrevHistoryOutput, PrevUV, 0.0);
    vec3 HistoryColor = History.xyz;
    float Historyw = History.w;
    float Wfactor = max(clamp(abs(Historyw), 0.0, 1.0), alphamask);

    /////upsample and compute box
    vec4 Upsampledcw = vec4(0.0);
    float kernelfactor = clamp(Wfactor + float(params.reset), 0.0, 1.0);
    float biasmax = Biasmax_viewportXScale - Biasmax_viewportXScale * kernelfactor;
    float biasmin = max(1.0f, 0.3 + 0.3 * biasmax);
    float biasfactor = max(0.25f * depthfactor, kernelfactor);
    float kernelbias = mix(biasmax, biasmin, biasfactor);
    highp float motion_viewport_len = length(Motion * HistoryInfoViewportSize);
    float curvebias = mix(-2.0, -3.0, clamp(motion_viewport_len * 0.02, 0.0, 1.0));

    vec3 rectboxcenter = vec3(0.0);
    vec3 rectboxvar = vec3(0.0);
    float rectboxweight = 0.0;
    highp vec2 srcpos = vec2(InputPos) + vec2(0.5) - InputJitter;
    highp vec2 srcOutputPos = Hruv * InputInfoViewportSize;

    kernelbias *= 0.5f;
    float kernelbias2 = kernelbias * kernelbias;
    vec2 srcpos_srcOutputPos = srcpos - srcOutputPos;

    ivec2 InputPosBtmRight = ivec2(1) + InputPos;
    highp vec2 gatherCoord = vec2(InputPos) * params.renderSizeRcp;
    uint btmRight = texelFetch(YCoCgColor, InputPosBtmRight, 0).x;
    uvec4 topleft = textureGather(YCoCgColor, gatherCoord);
    uvec2 topRight =
        textureGather(YCoCgColor, gatherCoord + vec2(params.renderSizeRcp.x, 0.0)).yz;
    uvec2 bottomLeft =
        textureGather(YCoCgColor, gatherCoord + vec2(0.0, params.renderSizeRcp.y)).xy;

    vec3 rectboxmin;
    vec3 rectboxmax;
    {
        rectboxmin = DecodeColor(btmRight);
        vec2 baseoffset = srcpos_srcOutputPos + vec2(1.0, 1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0, 1.0);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(rectboxmin * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmax = rectboxmin;
        vec3 wsample = rectboxmin * boxweight;
        rectboxcenter = wsample;
        rectboxvar = rectboxmin * wsample;
        rectboxweight = boxweight;
    }
    {
        vec3 samplecolor = DecodeColor(bottomLeft.x);
        vec2 baseoffset = srcpos_srcOutputPos + vec2(-1.0, 1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    {
        vec3 samplecolor = DecodeColor(bottomLeft.y);
        vec2 baseoffset = srcpos_srcOutputPos + vec2(0.0, 1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    {
        vec3 samplecolor = DecodeColor(topRight.x);
        vec2 baseoffset = srcpos_srcOutputPos + vec2(1.0, 0.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    {
        vec3 samplecolor = DecodeColor(topRight.y);
        vec2 baseoffset = srcpos_srcOutputPos + vec2(1.0, -1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    {
        vec3 samplecolor = DecodeColor(topleft.x);
        vec2 baseoffset = srcpos_srcOutputPos + vec2(-1.0, 0.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    {
        vec3 samplecolor = DecodeColor(topleft.y);
        vec2 baseoffset = srcpos_srcOutputPos;
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    {
        vec3 samplecolor = DecodeColor(topleft.z);
        vec2 baseoffset = srcpos_srcOutputPos + vec2(0.0, -1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }
    {
        vec3 samplecolor = DecodeColor(topleft.w);
        vec2 baseoffset = srcpos_srcOutputPos + vec2(-1.0, -1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = min(rectboxmin, samplecolor);
        rectboxmax = max(rectboxmax, samplecolor);
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter += wsample;
        rectboxvar += (samplecolor * wsample);
        rectboxweight += boxweight;
    }

    rectboxweight = 1.0 / rectboxweight;
    rectboxcenter *= rectboxweight;
    rectboxvar *= rectboxweight;
    rectboxvar = sqrt(abs(rectboxvar - rectboxcenter * rectboxcenter));

    Upsampledcw.xyz = clamp(Upsampledcw.xyz / Upsampledcw.w, rectboxmin - vec3(0.05),
                            rectboxmax + vec3(0.05));
    Upsampledcw.w = Upsampledcw.w * (1.0f / 3.0f) ;

    float tcontribute = history_value * clamp(rectboxvar.x * 10.0f, 0.0, 1.0);
    float OneMinusWfactor = 1.0f - Wfactor;
    tcontribute = tcontribute * OneMinusWfactor;

    float baseupdate = OneMinusWfactor - OneMinusWfactor * depthfactor;
    baseupdate = min(baseupdate, mix(baseupdate, Upsampledcw.w * 10.0f,
                                     clamp(10.0f * motion_viewport_len, 0.0, 1.0)));
    baseupdate = min(baseupdate, mix(baseupdate, Upsampledcw.w,
                                     clamp(motion_viewport_len * 0.05f, 0.0, 1.0)));
    float basealpha = baseupdate;

    const float EPSILON = 1.192e-07f;
    float boxscale = max(depthfactor, clamp(motion_viewport_len * 0.05f, 0.0, 1.0));
    float boxsize = mix(scalefactor, 1.0f, boxscale);
    vec3 sboxvar = rectboxvar * boxsize;
    vec3 boxmin = rectboxcenter - sboxvar;
    vec3 boxmax = rectboxcenter + sboxvar;
    rectboxmax = min(rectboxmax, boxmax);
    rectboxmin = max(rectboxmin, boxmin);

    vec3 clampedcolor = clamp(HistoryColor, rectboxmin, rectboxmax);
    float lerpcontribution =
        (any(greaterThan(rectboxmin, HistoryColor)) || any(greaterThan(HistoryColor, rectboxmax)))
            ? tcontribute
            : 1.0f;
    lerpcontribution = lerpcontribution - lerpcontribution * sqrt(alphamask);
    HistoryColor = mix(clampedcolor, HistoryColor, clamp(lerpcontribution, 0.0, 1.0));
    float basemin = min(basealpha, 0.1f);
    basealpha = mix(basemin, basealpha, clamp(lerpcontribution, 0.0, 1.0));

    ////blend color
    float alphasum = max(EPSILON, basealpha + Upsampledcw.w);
    float alpha = clamp(Upsampledcw.w / alphasum + float(params.reset), 0.0, 1.0);
    Upsampledcw.xyz = mix(HistoryColor, Upsampledcw.xyz, alpha);

    HistoryOutput = vec4(Upsampledcw.xyz, Wfactor);

    ////ycocg to grb
    highp vec3 ycocg = Upsampledcw.xyz;
    highp float x_z = ycocg.x - ycocg.z;
    highp vec3 rgb = vec3(x_z + ycocg.y, ycocg.x + ycocg.z, x_z - ycocg.y);

    highp float compMax = max(max(rgb.x, rgb.y), rgb.z);
    highp float scale = params.preExposure / ((1.0f + 1.0f / 65504.0f) - compMax);

    rgb *= scale;
#ifdef SRGB
    SceneColorOutput = vec4(Encode(rgb.x), Encode(rgb.y), Encode(rgb.z), 1.0);
#else
    SceneColorOutput = vec4(rgb, Upsampledcw.w);
#endif
}
