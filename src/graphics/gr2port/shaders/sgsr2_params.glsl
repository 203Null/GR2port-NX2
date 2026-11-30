// SPDX-FileCopyrightText: Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: BSD-3-Clause

// Snapdragon Game Super Resolution 2's constants, which Sgsr2::Record pushes: Qualcomm's uniform
// block without the members GR2port's inputs leave unread. The jitter is in render pixels, +x right
// and +y down; the horizontal field of view is tan(vertical field of view / 2) times width over
// height.
layout(push_constant) uniform Params {
    uvec2 renderSize;
    uvec2 displaySize;
    vec2 renderSizeRcp;
    vec2 displaySizeRcp;
    vec2 jitterOffset;
    float preExposure;
    float cameraFovAngleHor;
    uint reset;
} params;
