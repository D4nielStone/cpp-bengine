
#version 330 core

in vec2 uv;
out vec4 FragColor;

uniform sampler2D sceneColor;
uniform sampler2D sceneDepth;
uniform sampler2D directionalShadowMap;

uniform bool hasSceneDepth;
uniform bool hasDirectionalShadow;

uniform mat4 inverseViewProjection;
uniform mat4 viewProjection;
uniform mat4 directionalLightSpace;

uniform vec3 sunDirection;
uniform vec3 sunColor;
uniform float sunIntensity;

uniform float volumeDensity = 0.085;
uniform float volumeDistance = 110.0;
uniform float volumeHeight = 3.5;
uniform float volumeBase = 0.0;
uniform vec3 volumeTint = vec3(0.69, 0.73, 0.66);

uniform float shaftStrength = 1.15;
uniform float flareStrength = 0.12;

uniform float fogNoiseStrength = 0.32;
uniform float fogNoiseScale = 0.055;
uniform float fogAnisotropy = 0.58;

uniform float fogAmbientStrength = 0.55;
uniform float fogShadowSoftness = 1.5;

uniform float time = 0.0;
uniform vec2 fogWind = vec2(0.35, 0.12);

uniform bool sceneColorIsGammaEncoded = true;

uniform int fogSteps = 48;
uniform float fogJitterStrength = 0.0;

const int MAX_FOG_STEPS = 64;
const float EPSILON = 0.00001;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float noise2D(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);

    f = f * f * (3.0 - 2.0 * f);

    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));

    return mix(
        mix(a, b, f.x),
        mix(c, d, f.x),
        f.y
    );
}

vec3 worldPosition(vec2 screen, float depth) {
    vec4 p = inverseViewProjection * vec4(
        screen * 2.0 - 1.0,
        depth * 2.0 - 1.0,
        1.0
    );

    float w = abs(p.w) < EPSILON
        ? (p.w < 0.0 ? -EPSILON : EPSILON)
        : p.w;

    return p.xyz / w;
}

float fogDensityAt(vec3 point) {
    float height = max(point.y - volumeBase, 0.0);

    float heightFactor = exp(
        -height / max(volumeHeight, 0.1)
    );

    vec2 noisePosition =
        point.xz * max(fogNoiseScale, 0.0001);

    noisePosition += fogWind * time * 0.025;

    float largeNoise = noise2D(noisePosition);

    float variation = mix(
        1.0,
        0.35 + largeNoise * 1.3,
        clamp(fogNoiseStrength, 0.0, 1.0)
    );

    return max(volumeDensity, 0.0) *
           heightFactor *
           variation;
}

float phaseHenyeyGreenstein(float cosTheta) {
    float g = clamp(fogAnisotropy, -0.85, 0.85);

    float denominator = max(
        1.0 + g * g - 2.0 * g * cosTheta,
        0.001
    );

    float phase = (1.0 - g * g) /
        pow(denominator, 1.5);

    return min(phase, 5.0);
}

float sunlight(vec3 point) {
    if (!hasDirectionalShadow) {
        return 1.0;
    }

    vec4 p = directionalLightSpace * vec4(point, 1.0);

    if (p.w <= 0.0) {
        return 1.0;
    }

    vec3 coord = p.xyz / p.w * 0.5 + 0.5;

    if (
        any(lessThan(coord, vec3(0.0))) ||
        any(greaterThan(coord, vec3(1.0)))
    ) {
        return 1.0;
    }

    vec2 texelSize =
        1.0 / vec2(textureSize(directionalShadowMap, 0));

    float visibility = 0.0;
    float bias = 0.00045;

    float softness = max(fogShadowSoftness, 0.0);

    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 offset =
                vec2(float(x), float(y)) *
                texelSize * softness;

            vec2 sampleUV = clamp(
                coord.xy + offset,
                texelSize * 0.5,
                vec2(1.0) - texelSize * 0.5
            );

            float shadowDepth = texture(
                directionalShadowMap,
                sampleUV
            ).r;

            visibility +=
                coord.z - bias <= shadowDepth
                    ? 1.0
                    : 0.0;
        }
    }

    return visibility / 9.0;
}

float radialFlare(vec3 toSun, vec2 dimensions) {
    if (flareStrength <= 0.0 || !hasSceneDepth) {
        return 0.0;
    }

    vec4 clip = viewProjection * vec4(toSun, 0.0);

    if (clip.w <= 0.0) {
        return 0.0;
    }

    vec2 light = clip.xy / clip.w * 0.5 + 0.5;

    if (
        any(lessThanEqual(light, vec2(0.0))) ||
        any(greaterThanEqual(light, vec2(1.0)))
    ) {
        return 0.0;
    }

    vec2 aspect = vec2(
        dimensions.x / max(dimensions.y, 1.0),
        1.0
    );

    float visible = 0.0;

    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 sampleUV = light +
                vec2(float(x), float(y)) *
                0.003 / aspect;

            float depth = texture(
                sceneDepth,
                clamp(sampleUV, vec2(0.0), vec2(1.0))
            ).r;

            visible += smoothstep(
                0.999,
                0.999999,
                depth
            );
        }
    }

    visible /= 9.0;

    vec2 d = (uv - light) * aspect;
    float r = length(d);

    float angle = atan(d.y, d.x + EPSILON);

    float glow =
        exp(-r * r * 190.0) +
        0.20 * exp(-r * 7.0);

    float streaks =
        pow(abs(cos(angle * 3.0)), 22.0) *
        exp(-r * 15.0) *
        0.22;

    vec2 ghostPosition =
        0.5 - (light - 0.5) * 0.54;

    float ghost = exp(
        -length((uv - ghostPosition) * aspect) * 29.0
    ) * 0.08;

    float edge = smoothstep(
        0.0,
        0.075,
        min(
            min(light.x, light.y),
            min(1.0 - light.x, 1.0 - light.y)
        )
    );

    return max(flareStrength, 0.0) *
           edge *
           visible *
           (glow + streaks + ghost);
}

void main() {
    vec4 scene = texture(sceneColor, uv);

    if (!hasSceneDepth) {
        FragColor = scene;
        return;
    }

    float depth = texture(sceneDepth, uv).r;
    bool isSky = depth >= 0.999999;

    vec3 start = worldPosition(uv, 0.0);

    vec3 endPosition = worldPosition(
        uv,
        isSky ? 0.9999 : depth
    );

    vec3 segment = endPosition - start;
    float segmentLength = length(segment);

    if (segmentLength <= EPSILON) {
        FragColor = scene;
        return;
    }

    vec3 ray = segment / segmentLength;

    float maxDistance = max(volumeDistance, 0.0);

    float marchDistance = isSky
        ? maxDistance
        : min(segmentLength, maxDistance);

    vec3 toSun = normalize(
        length(sunDirection) > EPSILON
            ? -sunDirection
            : vec3(0.0, 1.0, 0.0)
    );

    float cosTheta = clamp(
        dot(ray, toSun),
        -1.0,
        1.0
    );

    float phase = phaseHenyeyGreenstein(cosTheta);

    vec3 sunRadiance =
        max(sunColor, vec3(0.0)) *
        clamp(sunIntensity, 0.0, 8.0);

    vec3 ambientRadiance =
        max(volumeTint, vec3(0.0)) *
        max(fogAmbientStrength, 0.0);

    int steps = clamp(
        fogSteps,
        1,
        MAX_FOG_STEPS
    );

    float stepSize =
        marchDistance / float(steps);

    float jitter = mix(
        0.5,
        hash21(gl_FragCoord.xy),
        clamp(fogJitterStrength, 0.0, 1.0)
    );

    float transmission = 1.0;
    vec3 scatter = vec3(0.0);

    for (int i = 0; i < MAX_FOG_STEPS; ++i) {
        if (i >= steps) {
            break;
        }

        float t = (
            float(i) + jitter
        ) * stepSize;

        vec3 point = start + ray * t;

        float density = fogDensityAt(point);

        if (density <= 0.000001) {
            continue;
        }

        float stepTransmission = exp(
            -density * stepSize
        );

        float visibility = sunlight(point);

        vec3 directRadiance =
            sunRadiance *
            phase *
            max(shaftStrength, 0.0) *
            visibility *
            0.32;

        vec3 lighting =
            ambientRadiance +
            directRadiance * volumeTint;

        float scatteredFraction =
            1.0 - stepTransmission;

        scatter +=
            transmission *
            scatteredFraction *
            lighting;

        transmission *= stepTransmission;

        if (transmission < 0.005) {
            break;
        }
    }

    vec3 sceneLinear = scene.rgb;

    if (sceneColorIsGammaEncoded) {
        sceneLinear = pow(
            max(sceneLinear, vec3(0.0)),
            vec3(2.2)
        );
    }

    vec3 result =
        sceneLinear * transmission +
        scatter;

    float flare = radialFlare(
        toSun,
        vec2(textureSize(sceneDepth, 0))
    );

    result +=
        sunRadiance *
        flare *
        0.42;

    if (sceneColorIsGammaEncoded) {
        result = pow(
            max(result, vec3(0.0)),
            vec3(1.0 / 2.2)
        );
    }

    FragColor = vec4(
        max(result, vec3(0.0)),
        scene.a
    );
}
