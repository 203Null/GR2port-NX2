// SPDX-FileCopyrightText: Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: BSD-3-Clause

// Snapdragon Game Super Resolution 2 (2-pass fragment variant) push constants.
// Jitter is in render pixels (+x right, +y down); scaleRatio.x is min(display.x/render.x, 1.99)
// and scaleRatio.y is min(20.0, pow((display.x/render.x) * (display.y/render.y), 3.0)).
layout(push_constant) uniform Params {
    uvec2 renderSize;
    uvec2 displaySize;
    vec2 renderSizeRcp;
    vec2 displaySizeRcp;
    vec2 jitterOffset;
    vec2 scaleRatio;
    float cameraFovAngleHor;
    float minLerpContribution;
    uint bSameCamera;
    uint reset;
} params;
