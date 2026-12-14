#version 450

layout(location = 0) in vec4 instanceRect;
layout(location = 1) in vec4 instanceData;
layout(location = 2) in vec4 instanceStyle;
layout(location = 3) in vec4 instanceLow;
layout(location = 4) in vec4 instanceHigh;
layout(location = 0) flat out vec4 rect;
layout(location = 1) flat out vec4 data;
layout(location = 2) flat out vec4 style;
layout(location = 3) flat out vec4 low;
layout(location = 4) flat out vec4 high;

void main() {
    vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
    float kind = instanceStyle.w;
    float pad = kind == 0.0 || kind == 6.0 || kind == 8.0 || kind == 9.0 ? 1.0 :
        kind == 1.0 ? max(instanceStyle.y, instanceStyle.z) + 1.0 : 0.0;
    vec2 p = instanceRect.xy + corner * instanceRect.zw + (2.0 * corner - 1.0) * pad;
    if (kind == 2.0 && instanceStyle.x > 0.0)
        p += corner; // Room for the one-pixel glyph shadow at the bottom right.
    // Convert panel pixels with a top-left origin to clip coordinates.
    gl_Position = vec4(2.0 * p.x / 448.0 - 1.0, 1.0 - 2.0 * p.y / 720.0, 0.0, 1.0);
    rect = instanceRect;
    data = instanceData;
    style = instanceStyle;
    low = instanceLow;
    high = instanceHigh;
}
