#version 440
// Shrinks the film to a small picture. Sixteen spread taps instead of one, so fine detail
// does not flicker in the blur behind the panels.
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(std140, binding = 0) uniform buf { vec2 texel; };
layout(binding = 1) uniform sampler2D source;
void main() {
    vec3 c = vec3(0.0);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            c += texture(source, uv + (vec2(x, y) - 1.5) * 0.25 * texel).rgb;
    outColor = vec4(c / 16.0, 1.0);
}
