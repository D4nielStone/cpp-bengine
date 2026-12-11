#version 330 core
in vec2 uv;
out vec4 FragColor;

uniform sampler2D sceneColor;
uniform sampler2D sceneDepth;
uniform bool hasSceneDepth;
uniform mat4 inverseViewProjection;
uniform mat4 previousViewProjection;
uniform vec2 viewportSize;
uniform float motionBlurStrength = 1.0;
uniform float maxMotionPixels = 24.0;

void main() {
    vec4 currentColor = texture(sceneColor, uv);
    if (!hasSceneDepth || texture(sceneDepth, uv).r >= 1.0) {
        FragColor = currentColor;
        return;
    }

    float depth = texture(sceneDepth, uv).r;
    vec4 worldPosition = inverseViewProjection * vec4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    if (abs(worldPosition.w) < 1e-6) {
        FragColor = currentColor;
        return;
    }
    worldPosition /= worldPosition.w;

    vec4 previousClip = previousViewProjection * worldPosition;
    if (previousClip.w <= 1e-6) {
        FragColor = currentColor;
        return;
    }

    vec2 previousUV = previousClip.xy / previousClip.w * 0.5 + 0.5;
    vec2 pixelMotion = (uv - previousUV) * viewportSize * max(motionBlurStrength, 0.0);
    float motionLength = length(pixelMotion);
    float maximumLength = max(maxMotionPixels, 0.0);
    if (motionLength > maximumLength && motionLength > 0.0)
        pixelMotion *= maximumLength / motionLength;
    vec2 motionUV = pixelMotion / max(viewportSize, vec2(1.0));

    vec4 accumulated = vec4(0.0);
    const int sampleCount = 8;
    for (int sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
        float amount = (float(sampleIndex) + 0.5) / float(sampleCount);
        accumulated += texture(sceneColor, clamp(uv - motionUV * amount, 0.0, 1.0));
    }
    FragColor = accumulated / float(sampleCount);
}
