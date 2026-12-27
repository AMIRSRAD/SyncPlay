#version 440
// Rounds the film's corners by painting the window colour over them, draws the frame of the
// framed themes and its shadow. The film itself stays a plain, untouched texture.
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 outColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float pad;
    float radius;
    float ring;
    float shadow;
    float px;
    vec2 box;
    vec4 corner;
    vec4 cornerLow;
    vec4 ringColor;
};
float roundBox(vec2 p, vec2 h, float r) {
    vec2 q = abs(p) - h + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
void main() {
    vec2 c = qt_TexCoord0 * (box + 2.0 * pad) - pad - box * 0.5;
    float d = roundBox(c, box * 0.5, radius);
    vec2 e = abs(c) - box * 0.5;
    float outside = clamp(0.5 + d / px, 0.0, 1.0);
    float onRing = outside * clamp(0.5 - (d - ring) / px, 0.0, 1.0) * step(0.001, ring);
    float inRect = step(max(e.x, e.y), 0.0);
    float k = clamp(1.0 - (roundBox(c - vec2(0.0, pad * 0.25), box * 0.5 + ring, radius + ring) + pad * 0.2) / (pad * 0.95), 0.0, 1.0);
    float dark = shadow * k * k;
    vec4 o = vec4(0.0, 0.0, 0.0, dark * outside * (1.0 - inRect));
    float corners = outside * inRect * (1.0 - onRing);
    vec3 behind = mix(corner.rgb, cornerLow.rgb, clamp(c.y / box.y + 0.5, 0.0, 1.0));
    o = mix(o, vec4(behind * (1.0 - dark), 1.0), corners);
    o = mix(o, vec4(ringColor.rgb, 1.0), onRing * ringColor.a);
    outColor = o * qt_Opacity;
}
