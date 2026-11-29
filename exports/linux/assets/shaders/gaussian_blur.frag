#version 330 core
in vec2 uv;
out vec4 FragColor;
uniform sampler2D sceneColor;
uniform vec2 viewportSize;
uniform float radius = 1.0;

void main() {
    vec2 stepUV = vec2(max(radius, 0.0)) / max(viewportSize, vec2(1.0));
    const float weights[3] = float[](1.0, 2.0, 1.0);
    vec4 sum = vec4(0.0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            sum += texture(sceneColor, clamp(uv + vec2(x, y) * stepUV, 0.0, 1.0))
                 * weights[x + 1] * weights[y + 1];
    FragColor = sum / 16.0;
}
