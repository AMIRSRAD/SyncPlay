#version 440
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(std140, binding = 0) uniform buf { vec2 texel; };
layout(binding = 1) uniform sampler2D source;
// 17-tap gaussian in 9 bilinear reads.
const float o[4] = float[](1.4584, 3.4040, 5.3518, 7.3029);
const float w[4] = float[](0.2269, 0.1387, 0.0548, 0.0140);
void main() {
    vec3 c = texture(source, uv).rgb * 0.1312;
    for (int i = 0; i < 4; ++i)
        c += (texture(source, uv + texel * o[i]).rgb
            + texture(source, uv - texel * o[i]).rgb) * w[i];
    outColor = vec4(c, 1.0);
}
