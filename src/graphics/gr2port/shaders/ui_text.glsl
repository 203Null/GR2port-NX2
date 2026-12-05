// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

// The end of the UI's vertex programs, after their Blanked, Position and Outputs. Built without
// TEXT_STAGE, the vertex is the game's. Built with it, for an aspect other than 16:9, a vertex is a
// corner of one of the draw's triangles: it finds the triangle's three corners from its place in
// the draw, as the input assembly makes a list's or a strip's triangles, and moves its own corner
// as the whole triangle asks. A strip is drawn as a list of its triangles. The stage
// gives text its 16:9 shape on a wider or taller screen, where the game stretches its whole screen
// drawing. A text draw is one string; it narrows by the scale around the point the game lays it
// out from, the origin of its matrix, so it keeps its alignment and its letters keep their
// spacing. Text without that matrix narrows around each triangle's middle. The photo viewfinder's
// window narrows by the scale to the square the photo takes. Everything else stays as the game
// draws it.
// With a fit scale, the whole screen drawing instead goes to the middle of the target at its 16:9
// shape, and text keeps its place in it. A corner at the target's edge along a scaled axis stays
// there, so a layer that reaches the edge, such as a backdrop, a fade or the vignette's sides,
// still reaches it. A triangle drawn in perspective, such as a pause menu button, stays as drawn:
// its camera already has the screen's shape. A comic page's camera keeps the 16:9 shape, with depth
// or without, so a triangle in perspective by such a camera fits too. Its panels slide past the
// screen's edges, so there a corner stays at the edge only on an axis where the triangle reaches
// both edges, as the page's paper does. A movie the game plays on the screen keeps its 16:9 shape
// too, its sides included. A marker follows an object into the screen's sides, past the 16:9
// canvas, so it fits with no corner kept at the edge. The viewfinder narrows as before, by the fit
// scale.

#ifdef TEXT_STAGE

// Scene::UiDraw's flags.
const uint DrawText = 1u;
const uint DrawAnchored = 2u;
const uint DrawFinder = 4u;
const uint DrawMovie = 8u;
const uint DrawCanvasCamera = 16u;
const uint DrawMarker = 32u;
// The viewfinder's window: the middle 1024 x 1024 of the game's 1920 x 1080 canvas.
const vec2 FinderEdge = vec2(512.0 / 960.0, 512.0 / 540.0);

// A viewfinder position along one axis: inside the window it narrows by scale around the middle;
// between the window and the picture's edge it stretches, so the dimmed surround still meets the
// edge.
float Finder(float position, float edge, float scale) {
    const float outside = abs(position) - edge;
    if (outside <= 0.0) {
        return position * scale;
    }
    return sign(position) * (edge * scale + outside * (1.0 - edge * scale) / (1.0 - edge));
}

// A position in the viewport's -1 to 1 range in the target's, and back.
vec2 ToTarget(vec2 at) {
    return (viewport.xy + (at * 0.5 + 0.5) * viewport.zw) / target_size * 2.0 - 1.0;
}
vec2 FromTarget(vec2 at) {
    return ((at * 0.5 + 0.5) * target_size - viewport.xy) / viewport.zw * 2.0 - 1.0;
}

// How near a corner must be to the target's edge to reach it.
const float EdgeReach = 0.99;

// Where corner `corner` of the triangle at `positions` goes, from the bounds and the kind of the
// whole triangle.
vec4 TextCorner(UiDraw draw, vec4 positions[3], uint corner) {
    const uint flags = draw.flags;
    bool narrow = (flags & DrawText) != 0u;
    vec2 low = vec2(1.0e30);
    vec2 high = vec2(-1.0e30);
    for (int i = 0; i < 3; i++) {
        narrow = narrow && positions[i].w > 0.0;
        low = min(low, positions[i].xy / positions[i].w);
        high = max(high, positions[i].xy / positions[i].w);
    }
    vec2 anchor = 0.5 * (low + high);
    if (narrow && (flags & DrawAnchored) != 0u) {
        // The matrix's translation: constants 12 and 13 give x and y, constant 15 gives w.
        UiConstants constants = VertexConstants(draw);
        const float w = constants.constants[15];
        if (abs(w) > 1.0e-6) {
            anchor = vec2(constants.constants[12], constants.constants[13]) / w;
        }
    }
    const bool finder = (flags & DrawFinder) != 0u;
    const bool scaled = any(lessThan(fit_scale, vec2(1.0)));
    bool affine = true;
    bool canvas_camera = (flags & DrawCanvasCamera) != 0u;
    for (int i = 0; i < 3; i++) {
        affine = affine && abs(positions[i].w - 1.0) < 1.0e-3;
        canvas_camera = canvas_camera && positions[i].w > 0.0;
    }
    const bool fit = scaled && !finder && (affine || canvas_camera);
    // The axes on which the triangle reaches both of the target's edges.
    bvec2 spans = bvec2(true);
    if (fit && !affine) {
        vec2 target_low = vec2(1.0e30);
        vec2 target_high = vec2(-1.0e30);
        for (int i = 0; i < 3; i++) {
            const vec2 at = ToTarget(positions[i].xy / positions[i].w);
            target_low = min(target_low, at);
            target_high = max(target_high, at);
        }
        spans = bvec2(lessThanEqual(target_low, vec2(-EdgeReach)).x &&
                          greaterThanEqual(target_high, vec2(EdgeReach)).x,
                      lessThanEqual(target_low, vec2(-EdgeReach)).y &&
                          greaterThanEqual(target_high, vec2(EdgeReach)).y);
    }
    const vec2 finder_scale = scaled ? fit_scale : text_scale;
    const bool free_corners = (flags & (DrawMovie | DrawMarker)) != 0u;
    vec4 position = positions[corner];
    if (narrow) {
        position.xy = (anchor + (position.xy / position.w - anchor) * text_scale) * position.w;
    } else if (finder && position.w > 0.0) {
        const vec2 at = position.xy / position.w;
        position.xy = vec2(Finder(at.x, FinderEdge.x, finder_scale.x),
                           Finder(at.y, FinderEdge.y, finder_scale.y)) *
                      position.w;
    }
    if (fit) {
        const vec2 at = ToTarget(position.xy / position.w);
        const bvec2 reach = greaterThanEqual(abs(at), vec2(EdgeReach));
        const bvec2 edge =
            free_corners ? bvec2(false) : bvec2(reach.x && spans.x, reach.y && spans.y);
        position.xy = FromTarget(mix(at * fit_scale, at, edge)) * position.w;
    }
    return position;
}

#endif

void main() {
    UiDraw draw = Draw();
    SpriteValues(draw);
    if (Blanked(draw)) {
        gl_Position = vec4(0.0);
        return;
    }
#ifdef TEXT_STAGE
    // The places in the draw of the triangle's corners: a list's triangle t is 3t, 3t + 1 and
    // 3t + 2, and a strip's triangle t is t, t + 1 + t % 2 and t + 2 - t % 2.
    const uint triangle = uint(gl_VertexIndex) / 3u;
    const uint corner = uint(gl_VertexIndex) - 3u * triangle;
    const uint odd = triangle & 1u;
    const uvec3 places = strip != 0u ? uvec3(triangle, triangle + 1u + odd, triangle + 2u - odd)
                                     : 3u * triangle + uvec3(0u, 1u, 2u);
    vec4 positions[3];
    for (int i = 0; i < 3; i++) {
        positions[i] = Position(draw, VertexAt(draw, places[i]));
    }
    gl_Position = TextCorner(draw, positions, corner);
    Outputs(draw, VertexAt(draw, places[corner]));
#else
    const uint vertex = Vertex(draw);
    gl_Position = Position(draw, vertex);
    Outputs(draw, vertex);
#endif
}
