#version 440
// A panel in one draw: blurred film behind it, tint, rounded shape, border, top shine, shadow.
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 outColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float pad;          // room around the panel for its shadow
    float radius;
    float borderWidth;
    vec4 tint;
    vec4 border;
    vec4 stage;         // where the film is in the window: x, y, width, height in device pixels
    vec2 box;           // panel size
    float shine;
    float shadow;
    float blurOn;
    float px;           // one device pixel in item units
};
layout(binding = 1) uniform sampler2D source;

float roundBox(vec2 p, vec2 half_, float r) {
    vec2 q = abs(p) - half_ + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
void main() {
    vec2 c = qt_TexCoord0 * (box + 2.0 * pad) - pad - box * 0.5;
    float r = min(radius, min(box.x, box.y) * 0.5);
    float d = roundBox(c, box * 0.5, r);
    float inside = clamp(0.5 - d / px, 0.0, 1.0);

    vec3 col = tint.rgb;
    float a = tint.a;
    if (blurOn > 0.5) {
        // Beside the film it goes on as in a mirror, so nothing shows where it ends.
        vec2 uv = 1.0 - abs(1.0 - abs((gl_FragCoord.xy - stage.xy) / stage.zw));
        vec3 b = texture(source, clamp(uv, 0.0, 1.0)).rgb;
        float l = dot(b, vec3(0.2126, 0.7152, 0.0722));
        b = mix(vec3(l), b, 1.35);
        col = mix(b, tint.rgb, tint.a);
        a = 1.0;
        // breaks up banding in dark scenes
        col += (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 160.0;
    }
    float edge = clamp(0.5 + (d + borderWidth) / px, 0.0, 1.0);
    float top = smoothstep(0.35, -0.5, c.y / box.y) * clamp(1.5 - abs(d + borderWidth + 0.5 * px) / px, 0.0, 1.0);
    col = mix(col, border.rgb, edge * border.a);
    col += top * shine;

    float s = 0.0;
    if (shadow > 0.0 && pad > 0.0) {
        float ds = roundBox(c - vec2(0.0, pad * 0.3), box * 0.5, r);
        float k = clamp(1.0 - (ds + pad * 0.25) / (pad * 0.95), 0.0, 1.0);
        s = shadow * k * k * (3.0 - 2.0 * k) * (1.0 - inside);
    }
    float ia = a * inside;
    outColor = vec4(col * ia, ia + s * (1.0 - ia)) * qt_Opacity;
}
