#version 440
// The picture on Home when there is no film to show: folds of cloth in a soft light, in the colours of
// the theme. Drawn once into a layer, then again only when its size or the theme changes.
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 outColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec2 size;
    vec4 deep;
    vec4 mid;
    vec4 light;
};
float cloth(vec2 p) {
    const float c = 0.8678, s = -0.4969;
    vec2 q = vec2(p.x * c - p.y * s, p.x * s + p.y * c);
    q.y += 0.20 * sin(q.x * 1.5 + 0.7) + 0.07 * sin(q.x * 3.1 + q.y * 1.6 + 2.1);
    q.x += 0.18 * sin(q.y * 2.2 + 1.3);
    float f = q.y * 5.2 + 0.9 * sin(q.x * 1.2 + 0.4);
    return 0.16 * sin(f) + 0.055 * sin(f * 2.0 + q.x * 2.3 + 1.0) + 0.018 * sin(f * 4.3 - q.x * 3.0 + 0.5);
}
vec3 lin(vec3 c) { return pow(c, vec3(2.2)); }
float noise(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
void main() {
    // Never narrower than 1.5 : 1, so the folds keep their shape in a tall window.
    vec2 p = (qt_TexCoord0 - 0.5) * vec2(max(size.x / size.y, 1.5), 1.0);
    const float e = 0.002;
    float h = cloth(p);
    vec3 n = normalize(vec3(-(cloth(p + vec2(e, 0.0)) - h) / e, -(cloth(p + vec2(0.0, e)) - h) / e, 1.0));
    float d = clamp(dot(n, vec3(0.45, -0.62, 0.64)), 0.0, 1.0);
    float gloss = pow(clamp(dot(n, vec3(0.27, -0.37, 0.89)), 0.0, 1.0), 28.0);
    vec2 g = (p - vec2(0.46, -0.10)) / vec2(0.62, 0.50);
    float k = 0.07 + 0.80 * exp(-dot(g, g));
    vec3 c = lin(deep.rgb) * (0.35 + 0.65 * d) + lin(mid.rgb) * pow(d, 1.8) * k
           + lin(light.rgb) * (gloss * 0.42 + (1.0 - n.z) * d * 0.22) * k * k;
    c = pow(1.0 - exp(-1.2 * c), vec3(1.0 / 2.2));
    c += (noise(gl_FragCoord.xy) - 0.5) / 255.0;    // no visible steps in the dark parts
    outColor = vec4(clamp(c, 0.0, 1.0), 1.0) * qt_Opacity;
}
