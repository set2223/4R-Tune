#version 450

#include "latitude_pixel.glsl"

layout(binding = 0) uniform sampler2D glyphs;
layout(binding = 1) uniform sampler2D cover;
layout(binding = 2) uniform sampler2D backdrop;
layout(std140, binding = 1) uniform AppearanceFrame {
    vec4 c0, c1, c2, c3;
    vec4 wheel; // x: rotation in turns
} appearance;
layout(location = 0) flat in vec4 rect;
layout(location = 1) flat in vec4 data;
layout(location = 2) flat in vec4 style;
layout(location = 3) flat in vec4 low;
layout(location = 4) flat in vec4 high;
layout(location = 0) out vec4 pixel;

float roundedField(vec2 centerOffset, vec2 halfSize, float radius) {
    float r = min(radius, min(halfSize.x, halfSize.y));
    vec2 d = abs(centerOffset) - (halfSize - r);
    return min(max(d.x, d.y), 0.0) + length(max(d, 0.0)) - r;
}

float roundedBox(vec2 p) {
    return roundedField(p - rect.xy - rect.zw * 0.5, rect.zw * 0.5, style.x);
}

float coverage(float d) {
    // d is in target-buffer pixels. Integer-aligned one-pixel rules cover one row.
    return clamp(0.5 - d, 0.0, 1.0);
}

vec3 conicColor(vec2 p, vec2 halfSize) {
    float t = fract(atan(p.y / max(halfSize.y, 1.0),
                         p.x / max(halfSize.x, 1.0)) * 0.15915494309 + appearance.wheel.x);
    float f = t * 4.0;
    int i = int(floor(f)) & 3;
    float s = fract(f);
    s = s * s * (3.0 - 2.0 * s);
    if (i == 0) return mix(appearance.c0.rgb, appearance.c1.rgb, s);
    if (i == 1) return mix(appearance.c1.rgb, appearance.c3.rgb, s);
    if (i == 2) return mix(appearance.c3.rgb, appearance.c2.rgb, s);
    return mix(appearance.c2.rgb, appearance.c0.rgb, s);
}

vec4 systemBorder(vec2 p) {
    vec2 halfSize = rect.zw * 0.5;
    vec2 origin = p - rect.xy - halfSize;
    float radius = min(style.x, min(halfSize.x, halfSize.y));
    float halfStroke = style.y * 0.5;
    vec2 b = max(halfSize - halfStroke, vec2(0.5));
    float r = min(max(radius - halfStroke, 0.0), min(b.x, b.y));
    vec2 d = abs(origin) - b + r;
    float sdMid = min(max(d.x, d.y), 0.0) + length(max(d, 0.0)) - r;
    float ringA = clamp(1.0 - (abs(sdMid) - halfStroke), 0.0, 1.0) * low.a;
    if (data.x < 0.5)
        return vec4(low.rgb * ringA, ringA);
    float dInner = -sdMid - halfStroke;
    float t = clamp(dInner / max(style.z, 0.5), 0.0, 1.0);
    float glow = dInner > 0.0 && style.z >= 0.5
        ? exp(-4.0 * t) * (1.0 - smoothstep(0.80, 1.0, t)) : 0.0;
    float alpha = ringA + 0.28 * glow * low.a * (1.0 - ringA);
    return vec4(conicColor(origin, halfSize) * alpha, alpha);
}

float segment(vec2 p, vec2 a, vec2 b) {
    vec2 v = b - a;
    return length((p - a) - v * clamp(dot(p - a, v) / max(dot(v, v), 0.001), 0.0, 1.0));
}

float side(vec2 p, vec2 a, vec2 b) {
    vec2 v = b - a;
    vec2 d = p - a;
    return v.x * d.y - v.y * d.x;
}

vec4 neon(vec2 local) {
    float phase = data.x + (local.x + local.y) * 0.5;
    return mix(low, high, 0.5 - 0.5 * cos(6.2831853 * phase));
}

float squareField(vec2 p, vec2 center, float halfSize) {
    vec2 q = abs(p - center);
    return max(q.x, q.y) - halfSize;
}

float starField(vec2 p, vec2 center, float radius) {
    vec2 q = abs(p - center);
    return (q.x + q.y + 1.9 * min(q.x, q.y) - radius) * 0.7;
}

float dseeIconField(vec2 p) {
    // Coordinates in the 24 px icon: beamed eighth notes, pixel breakup, sparkles.
    float leftHead = length((p - vec2(8.8, 19.6)) * vec2(0.76, 1.0)) - 2.7;
    leftHead = max(leftHead, -squareField(p, vec2(5.5, 19.5), 1.0));
    leftHead = max(leftHead, -squareField(p, vec2(7.5, 20.5), 0.6));
    float rightHead = length((p - vec2(16.2, 17.6)) * vec2(0.76, 1.0)) - 2.7;
    float d = min(leftHead, rightHead);
    d = min(d, segment(p, vec2(11.0, 8.0), vec2(11.0, 19.5)) - 0.9);
    d = min(d, segment(p, vec2(18.4, 5.9), vec2(18.4, 17.5)) - 0.9);
    d = min(d, segment(p, vec2(11.0, 8.0), vec2(18.4, 5.9)) - 1.4);
    d = min(d, squareField(p, vec2(1.5, 17.5), 0.5));
    d = min(d, squareField(p, vec2(3.5, 15.5), 0.6));
    d = min(d, squareField(p, vec2(6.0, 15.0), 0.9));
    d = min(d, squareField(p, vec2(4.0, 18.0), 0.8));
    d = min(d, squareField(p, vec2(2.5, 20.5), 0.6));
    d = min(d, squareField(p, vec2(4.5, 22.5), 0.5));
    d = min(d, squareField(p, vec2(7.5, 23.0), 0.55));
    d = min(d, starField(p, vec2(15.5, 2.25), 2.1));
    return min(d, starField(p, vec2(21.5, 4.5), 1.65));
}

vec3 linearRgb(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

vec3 srgb(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

float glyphMask(vec2 local) {
    if (any(lessThan(local, vec2(0.0))) || any(greaterThanEqual(local, vec2(1.0))))
        return 0.0;
    return texture(glyphs, data.xy + local * data.zw).r;
}

void main() {
    vec2 p = gl_FragCoord.xy;
    vec2 local = (p - rect.xy) / rect.zw;
    float kind = style.w;
    float alpha;
    vec4 ink = mix(low, high, clamp((local.x + local.y) * 0.5, 0.0, 1.0));

    if (kind == 8.0) {
        pixel = systemBorder(p);
        return;
    } else if (kind == 9.0) {
        pixel = latitudePixel(low.rgb, roundedBox(p));
        return;
    } else if (kind == 2.0) {
        alpha = glyphMask(local) * ink.a;
        float shadow = style.x > 0.0
            ? style.x * glyphMask(local - 1.0 / rect.zw) * (1.0 - alpha) : 0.0;
        const vec3 shadowInk = vec3(16.0, 16.0, 25.0) / 255.0;
        pixel = vec4(ink.rgb * alpha + shadowInk * shadow, alpha + shadow);
        return;
    } else if (kind == 3.0) {
        // The decoder stores premultiplied texels, including transparent padding.
        pixel = texture(cover, data.xy + local * data.zw) * (style.y * coverage(roundedBox(p)));
        return;
    } else if (kind == 4.0) {
        alpha = coverage(segment(p, data.xy, data.zw) - style.x * 0.5);
    } else if (kind == 5.0) {
        vec2 a = data.xy, b = data.zw, c = style.xy;
        float s = sign(side(c, a, b));
        bool inside = s * side(p, a, b) >= 0.0 && s * side(p, b, c) >= 0.0 && s * side(p, c, a) >= 0.0;
        float d = min(segment(p, a, b), min(segment(p, b, c), segment(p, c, a)));
        alpha = coverage(inside ? -d : d);
    } else if (kind == 1.0) {
        ink = mix(low, high, clamp(local.x, 0.0, 1.0));
        if (data.x >= 0.0)
            ink = neon(local);
        float edgeDistance = roundedBox(p);
        float width = style.y * 0.5;
        // Center the outer panel stroke inside its own rounded silhouette.
        float d = abs(edgeDistance + data.z * width);
        float glow = style.z > width ? (1.0 - smoothstep(width, style.z, d)) * 0.28 : 0.0;
        alpha = max(coverage(d - width), glow) * mix(1.0, coverage(edgeDistance), data.z);
        if (data.y > 0.0) {
            vec2 edge = min(local, 1.0 - local) * rect.zw;
            float along = edge.x < edge.y ? p.y - rect.y : p.x - rect.x;
            alpha *= 1.0 - smoothstep(0.56, 0.64, fract(along / data.y));
        }
    } else if (kind == 6.0) {
        vec4 art = texture(backdrop, local);
        const vec3 luma = vec3(0.2126, 0.7152, 0.0722);
        vec3 source = linearRgb(art.rgb + ink.rgb * (1.0 - art.a));
        float level = dot(source, luma);
        float peak = max(source.r, max(source.g, source.b));

        // Exposure depends on artwork luma, with the same curve at every texel.
        // Retain the low-key palette on dark covers and roll off bright peaks
        // with a uniform RGB gain so saturated highlights keep their hue.
        float bright = smoothstep(0.29, 0.42, data.y);
        float exposed = 0.90 * level;
        float over = max(0.0, exposed - 0.063);
        const float span = 0.102;
        float darkGain = 0.90 * min(1.0, (0.063 + span * over / (span + over)) / max(exposed, 0.001));
        float brightGain = 0.77 / (1.0 + 0.65 * peak);
        vec3 color = mix(source, vec3(level), 0.035 * bright) * mix(darkGain, brightGain, bright);
        color *= mix(0.65, 1.0, data.z);
        vec3 artwork = srgb(clamp(color, 0.0, 1.0));
        uvec2 cell = uvec2(p);
        uint dither = (cell.x * 197u + cell.y * 101u + cell.x * cell.y * 17u) & 255u;
        ink.rgb = clamp(mix(ink.rgb, artwork + (float(dither) / 255.0 - 0.5) / 255.0, data.x), 0.0, 1.0);
        alpha = coverage(roundedBox(p));
    } else if (kind == 7.0) {
        float d = dseeIconField(local * 24.0);
        alpha = coverage(d);
        if (data.x >= 0.0) {
            ink = neon(local);
            alpha = max(alpha, (1.0 - smoothstep(0.0, 1.45, d)) * 0.23);
        }
    } else if (kind == 0.0 && data.x > 0.0) {
        vec2 centerOffset = p - rect.xy - rect.zw * 0.5;
        if (data.x == 2.0) {
            float d = length(centerOffset) - data.y;
            float core = coverage(d);
            float halo = 1.0 - smoothstep(0.0, data.z, d);
            alpha = core + (1.0 - core) * 0.34 * halo * halo;
            pixel = vec4(vec3(alpha), alpha);
            return;
        }
        if (data.x == 1.0) {
            float s = clamp(local.x, 0.0, 1.0) * 2.0;
            const vec3 blue = vec3(68, 136, 255) / 255.0;
            ink.rgb = s < 1.0 ? mix(low.rgb, blue, smoothstep(0.0, 1.0, s))
                              : mix(blue, high.rgb, smoothstep(1.0, 2.0, s));
            float core = coverage(roundedField(centerOffset, vec2(rect.z, data.y) * 0.5, style.x));
            float vertical = 1.0 - smoothstep(data.y * 0.5, data.y * 0.5 + data.z, abs(centerOffset.y));
            float endFade = smoothstep(0.0, 4.0, rect.z * min(local.x, 1.0 - local.x));
            alpha = core + (1.0 - core) * 0.23 * vertical * vertical * endFade;
        } else {
            ink.rgb = conicColor(centerOffset, rect.zw * 0.5);
            alpha = coverage(roundedBox(p));
        }
    } else {
        alpha = coverage(roundedBox(p));
    }

    alpha *= ink.a;
    pixel = vec4(ink.rgb * alpha, alpha);
}
