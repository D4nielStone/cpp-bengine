#version 330 core

in vec2 uv;
out vec4 result;

uniform sampler2D previousMap;
uniform bool resetMap;
uniform bool hasPlayer;
uniform float decay;
uniform float radius;
uniform float interactionBlend;
uniform vec2 fieldSize;
uniform vec2 segmentStart;
uniform vec2 segmentEnd;

void main() {
    vec2 previous = resetMap ? vec2(0.0) : texture(previousMap, uv).xy;
    vec2 relaxed = previous * decay;
    vec2 position = (uv - 0.5) * fieldSize;
    vec2 segment = segmentEnd - segmentStart;

    float factor = clamp(
        dot(position - segmentStart, segment) / max(dot(segment, segment), 0.000001),
        0.0, 1.0
    );

    vec2 offset = position - mix(segmentStart, segmentEnd, factor);
    float distance = length(offset);
    float influence = 1.0 - smoothstep(0.0, max(radius, 0.0001), distance);

    vec2 push = vec2(0.0);
    if (hasPlayer && influence > 0.0) {
        vec2 direction = offset / max(distance, 0.001);
        push = direction * influence * 1.5;
    }

    vec2 bend = relaxed;
    if (dot(push, push) > dot(relaxed, relaxed)) {
        bend = mix(previous, push, clamp(interactionBlend, 0.0, 1.0));
    }

    result = vec4(bend, 0.0, 1.0);
}
