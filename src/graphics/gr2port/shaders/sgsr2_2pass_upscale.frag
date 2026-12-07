#version 320 es
// SPDX-FileCopyrightText: Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: BSD-3-Clause

// Snapdragon Game Super Resolution 2's upscale pass, of Qualcomm's 2-pass fragment variant
// (sgsr/v2/include/glsl_2_pass_fs/sgsr2_upscale.fs): operates directly in linear scene color
// without YCoCg conversion or Activate pass. Built with SRGB, location 1 writes sRGB directly to
// the swap/picture R8G8B8A8_UNORM target.

#extension GL_GOOGLE_include_directive : require

precision highp float;
precision highp int;

layout(set = 0, binding = 0) uniform highp sampler2D PrevOutput;
layout(set = 0, binding = 1) uniform highp sampler2D MotionDepthClipAlphaBuffer;
layout(set = 0, binding = 2) uniform highp sampler2D InputColor;
layout(location = 0) out highp vec4 HistoryOutput;
layout(location = 1) out highp vec4 SceneColorOutput;

#ifdef SRGB
float Encode(float x) {
    float curve = uintBitsToFloat(0x3f870a3du) *
                      exp2(uintBitsToFloat(0x3ed55555u) * log2(max(1.0e-7, x))) +
                  uintBitsToFloat(0xbd6147aeu);
    return uintBitsToFloat(0x3b4d2e1cu) > x ? uintBitsToFloat(0x414eb852u) * x : curve;
}
#endif

#include "sgsr2_2pass_params.glsl"

float FastLanczos(float base) {
    float y = base - 1.0f;
    float y2 = y * y;
    float y_temp = 0.75f * y + y2;
    return y_temp * y2;
}

highp vec4 BilinearFetch(highp sampler2D tex, highp vec2 uv, ivec2 expected_size) {
    ivec2 tex_size = min(expected_size, textureSize(tex, 0));
    ivec2 max_pos = max(tex_size - ivec2(1), ivec2(0));
    highp vec2 coord = uv * vec2(tex_size) - vec2(0.5);
    highp vec2 base_f = floor(coord);
    highp vec2 frac = clamp(coord - base_f, vec2(0.0), vec2(1.0));
    ivec2 base_i = ivec2(base_f);
    ivec2 p0 = clamp(base_i, ivec2(0), max_pos);
    ivec2 p1 = clamp(base_i + ivec2(1), ivec2(0), max_pos);
    highp vec4 c00 = texelFetch(tex, ivec2(p0.x, p0.y), 0);
    highp vec4 c10 = texelFetch(tex, ivec2(p1.x, p0.y), 0);
    highp vec4 c01 = texelFetch(tex, ivec2(p0.x, p1.y), 0);
    highp vec4 c11 = texelFetch(tex, ivec2(p1.x, p1.y), 0);
    return mix(mix(c00, c10, frac.x), mix(c01, c11, frac.x), frac.y);
}

vec3 FetchInputColor(ivec2 pos, ivec2 max_pos) {
    vec3 raw = texelFetch(InputColor, clamp(pos, ivec2(0), max_pos), 0).xyz;
    return clamp(mix(raw, vec3(0.0), isnan(raw)), vec3(0.0), vec3(65504.0));
}

void main() {
    float Biasmax_viewportXScale = params.scaleRatio.x;
    float scalefactor = params.scaleRatio.y;

    highp vec2 Hruv = (vec2(uvec2(gl_FragCoord.xy)) + vec2(0.5)) * params.displaySizeRcp;
    highp vec2 Jitteruv;
    Jitteruv.x = clamp(Hruv.x + (params.jitterOffset.x * params.renderSizeRcp.x), 0.0, 1.0);
    Jitteruv.y = clamp(Hruv.y + (params.jitterOffset.y * params.renderSizeRcp.y), 0.0, 1.0);

    ivec2 MaxPos = max(min(ivec2(params.renderSize), textureSize(InputColor, 0)) - ivec2(1), ivec2(0));
    ivec2 InputPos = clamp(ivec2(Jitteruv * vec2(params.renderSize)), ivec2(0), MaxPos);

    highp vec2 render_half = 0.5 * params.renderSizeRcp;
    highp vec2 MdaUV = clamp(Jitteruv, render_half, vec2(1.0) - render_half);
    highp vec3 raw_mda = BilinearFetch(MotionDepthClipAlphaBuffer, MdaUV, ivec2(params.renderSize)).xyz;
    highp vec3 mda = mix(raw_mda, vec3(0.0), isnan(raw_mda));
    highp vec2 Motion = mda.xy;

    // GR2port's clip space has y up (REQUEST_NDC_Y_UP convention).
    highp vec2 rawPrevUV = vec2(-0.5 * Motion.x + Hruv.x, 0.5 * Motion.y + Hruv.y);
    highp vec2 edge_pad = 0.25 * params.displaySizeRcp;
    bool prev_oob =
        any(lessThan(rawPrevUV, edge_pad)) || any(greaterThan(rawPrevUV, vec2(1.0) - edge_pad));
    highp vec2 hist_half = 0.5 * params.displaySizeRcp;
    highp vec2 PrevUV = clamp(rawPrevUV, hist_half, vec2(1.0) - hist_half);

    float depthfactor = clamp(mda.z, 0.0, 1.0);
    highp vec3 raw_hist = BilinearFetch(PrevOutput, PrevUV, ivec2(params.displaySize)).xyz;
    vec3 HistoryColor = clamp(mix(raw_hist, vec3(0.0), isnan(raw_hist)), vec3(0.0), vec3(65504.0));

    // Upsample and compute neighborhood box.
    vec4 Upsampledcw = vec4(0.0);
    float biasmax = Biasmax_viewportXScale;
    float biasmin = max(1.0f, 0.3f + 0.3f * biasmax);
    float biasfactor = 0.25f * depthfactor;
    float kernelbias = mix(biasmax, biasmin, biasfactor);
    highp float motion_viewport_len = length(Motion * vec2(params.displaySize));
    float curvebias = mix(-2.0f, -3.0f, clamp(motion_viewport_len * 0.02f, 0.0f, 1.0f));

    vec3 rectboxcenter = vec3(0.0);
    vec3 rectboxvar = vec3(0.0);
    float rectboxweight = 0.0;
    highp vec2 srcpos = vec2(InputPos) + vec2(0.5) - params.jitterOffset;

    kernelbias *= 0.5f;
    float kernelbias2 = kernelbias * kernelbias;
    vec2 srcpos_srcOutputPos = srcpos - Hruv * vec2(params.renderSize);

    vec3 rectboxmin;
    vec3 rectboxmax;

    vec3 topMid = FetchInputColor(InputPos + ivec2(0, 1), MaxPos);
    {
        vec3 samplecolor = topMid;
        vec2 baseoffset = srcpos_srcOutputPos + vec2(0.0, 1.0);
        float baseoffset_dot = dot(baseoffset, baseoffset);
        float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
        float weight = FastLanczos(base);
        Upsampledcw += vec4(samplecolor * weight, weight);
        float boxweight = exp(baseoffset_dot * curvebias);
        rectboxmin = samplecolor;
        rectboxmax = samplecolor;
        vec3 wsample = samplecolor * boxweight;
        rectboxcenter = wsample;
        rectboxvar = samplecolor * wsample;
        rectboxweight = boxweight;
    }

    vec3 rightMid = FetchInputColor(InputPos + ivec2(1, 0), MaxPos);
    {
        vec3 samplecolor = rightMid;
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
        rectboxvar += samplecolor * wsample;
        rectboxweight += boxweight;
    }

    vec3 leftMid = FetchInputColor(InputPos + ivec2(-1, 0), MaxPos);
    {
        vec3 samplecolor = leftMid;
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
        rectboxvar += samplecolor * wsample;
        rectboxweight += boxweight;
    }

    vec3 centerMid = FetchInputColor(InputPos, MaxPos);
    {
        vec3 samplecolor = centerMid;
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
        rectboxvar += samplecolor * wsample;
        rectboxweight += boxweight;
    }

    vec3 btmMid = FetchInputColor(InputPos + ivec2(0, -1), MaxPos);
    {
        vec3 samplecolor = btmMid;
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
        rectboxvar += samplecolor * wsample;
        rectboxweight += boxweight;
    }

    if (params.bSameCamera != 0u) {
        ivec2 diag_offsets[4] = ivec2[4](ivec2(1, 1), ivec2(-1, 1), ivec2(1, -1), ivec2(-1, -1));
        vec2 diag_f[4] = vec2[4](vec2(1.0, 1.0), vec2(-1.0, 1.0), vec2(1.0, -1.0), vec2(-1.0, -1.0));
        for (int i = 0; i < 4; ++i) {
            vec3 samplecolor = FetchInputColor(InputPos + diag_offsets[i], MaxPos);
            vec2 baseoffset = srcpos_srcOutputPos + diag_f[i];
            float baseoffset_dot = dot(baseoffset, baseoffset);
            float base = clamp(baseoffset_dot * kernelbias2, 0.0f, 1.0f);
            float weight = FastLanczos(base);
            Upsampledcw += vec4(samplecolor * weight, weight);
            float boxweight = exp(baseoffset_dot * curvebias);
            rectboxmin = min(rectboxmin, samplecolor);
            rectboxmax = max(rectboxmax, samplecolor);
            vec3 wsample = samplecolor * boxweight;
            rectboxcenter += wsample;
            rectboxvar += samplecolor * wsample;
            rectboxweight += boxweight;
        }
    }

    rectboxweight = 1.0f / max(rectboxweight, 1.0e-6f);
    rectboxcenter *= rectboxweight;
    rectboxvar *= rectboxweight;
    rectboxvar = sqrt(abs(rectboxvar - rectboxcenter * rectboxcenter));

    vec3 safe_upsample = (Upsampledcw.w > 1.0e-3f)
                             ? clamp(Upsampledcw.xyz / Upsampledcw.w, rectboxmin, rectboxmax)
                             : rectboxcenter;
    Upsampledcw.xyz = (prev_oob || params.reset != 0u) ? rectboxcenter : safe_upsample;
    Upsampledcw.w = max(Upsampledcw.w * (1.0f / 3.0f), 1.0e-4f);

    float baseupdate = 1.0f - depthfactor;
    baseupdate = min(baseupdate, mix(baseupdate, Upsampledcw.w * 10.0f,
                                     clamp(10.0f * motion_viewport_len, 0.0f, 1.0f)));
    baseupdate = min(baseupdate, mix(baseupdate, Upsampledcw.w,
                                     clamp(motion_viewport_len * 0.05f, 0.0f, 1.0f)));
    float basealpha = baseupdate;

    const float EPSILON = 1.192e-07f;
    float boxscale = max(depthfactor, clamp(motion_viewport_len * 0.05f, 0.0f, 1.0f));
    float boxsize = mix(scalefactor, 1.0f, boxscale);
    vec3 sboxvar = rectboxvar * boxsize;
    vec3 boxmin = rectboxcenter - sboxvar;
    vec3 boxmax = rectboxcenter + sboxvar;
    rectboxmax = min(rectboxmax, boxmax);
    rectboxmin = max(rectboxmin, boxmin);

    vec3 clampedcolor = clamp(HistoryColor, rectboxmin, rectboxmax);
    float startLerpValue = params.minLerpContribution;
    if ((abs(mda.x) + abs(mda.y)) > 0.000001f) {
        startLerpValue = 0.0f;
    }
    float lerpcontribution =
        (any(greaterThan(rectboxmin, HistoryColor)) || any(greaterThan(HistoryColor, rectboxmax)))
            ? startLerpValue
            : 1.0f;

    HistoryColor = mix(clampedcolor, HistoryColor, clamp(lerpcontribution, 0.0f, 1.0f));
    float basemin = min(basealpha, 0.1f);
    basealpha = mix(basemin, basealpha, clamp(lerpcontribution, 0.0f, 1.0f));

    // Blend color.
    float reset_pixel = (params.reset != 0u || prev_oob) ? 1.0f : 0.0f;
    float alphasum = max(EPSILON, basealpha + Upsampledcw.w);
    float alpha = clamp(Upsampledcw.w / alphasum + reset_pixel, 0.0f, 1.0f);
    vec3 out_rgb = (prev_oob || params.reset != 0u)
                       ? Upsampledcw.xyz
                       : mix(HistoryColor, Upsampledcw.xyz, alpha);

    HistoryOutput = vec4(out_rgb, 0.0);
#ifdef SRGB
    SceneColorOutput = vec4(Encode(out_rgb.x), Encode(out_rgb.y), Encode(out_rgb.z), 1.0);
#else
    SceneColorOutput = vec4(out_rgb, Upsampledcw.w);
#endif
}
