#version 330 core
out vec4 FragColor;

in vec2 Uv;
in vec3 Normal;
in vec3 Position;

#define PI 3.14159265359
#define MAX_POINT_LIGHTS 16
#define MAX_SPOT_LIGHTS 16

struct Material {
    vec4 albedo;
    float metallic;
    float roughness;
    float ao;
    float uvOffsetX;
    float uvOffsetY;
    float uvRepeatX;
    float uvRepeatY;
};

struct DirLight {
    vec3 direction;
    vec3 color;
    float intensity;
    vec3 ambient;
};

struct PointLight {
    vec3 position;
    vec3 color;
    float intensity;
    float constant;
    float linear;
    float quadratic;
};

struct SpotLight {
    vec3 position;
    vec3 direction;
    vec3 color;
    float intensity;
    float constant;
    float linear;
    float quadratic;
    float innerCutoff;
    float outerCutoff;
    bool shadowEnabled;
    mat4 shadowMatrix;
    float shadowBias;
    float shadowStrength;
};

uniform bool foliageEnabled = false;
uniform bool shadowEnabled;
uniform sampler2D shadowMap;
uniform sampler2D spotShadowMap;
uniform mat4 lightSpaceMatrix;
uniform float shadowBias;
uniform float shadowStrength;

// Fog
uniform bool fogEnabled;
uniform vec3 fogColor;
uniform float fogDensity;
uniform float fogMinDistance;
uniform float fogMaxDistance;
uniform float fogBaseHeight = 0.0;
uniform float fogHeightFalloff = 0.0;
uniform float fogScatteringStrength = 1.0;

float shadowVisibility(vec3 normal, vec3 lightDirection, bool enabled, sampler2D depthMap,
                       mat4 matrix, float depthBias, float strength, vec2 offset, float scale) {
    if (!enabled) return 1.0;
    vec4 lightPosition = matrix * vec4(Position, 1.0);
    vec3 projected = lightPosition.xyz / lightPosition.w * 0.5 + 0.5;
    ivec2 dimensions = textureSize(depthMap, 0);
    vec2 atlasTexel = 1.0 / vec2(dimensions);
    vec3 dx = dFdx(projected);
    vec3 dy = dFdy(projected);
    if (lightPosition.w <= 0.0 || any(lessThan(projected, vec3(0.0))) || any(greaterThan(projected, vec3(1.0)))) return 1.0;
    float determinant = dx.x * dy.y - dx.y * dy.x;
    vec2 depthGradient = vec2(0.0);
    if (abs(determinant) > 1e-12) {
        depthGradient = vec2(dy.y * dx.z - dx.y * dy.z,
                             dx.x * dy.z - dy.x * dx.z) / determinant;
    }
    float blocked = 0.0;
    if (scale < 1.0) {
        const float depthUnit = 1.0 / 16777215.0;
        ivec2 tileSize = dimensions / 4;
        vec2 tileTexel = 1.0 / vec2(tileSize);
        // Correct each tap to the receiver plane, leaving only a small residual bias.
        float residualLimit = 4.0 * depthUnit + 0.25 * dot(abs(depthGradient), tileTexel);
        float bias = clamp(depthBias, 2.0 * depthUnit, residualLimit);
        ivec2 tileMin = ivec2(offset / scale) * tileSize;
        ivec2 tileMax = tileMin + tileSize - 1;
        vec2 samplePosition = vec2(tileMin) + projected.xy * vec2(tileSize) - 0.5;
        ivec2 base = ivec2(floor(samplePosition));
        vec2 fraction = fract(samplePosition);
        // The combined footprint of nine bilinear depth comparisons is 4x4.
        for (int x = -1; x <= 2; ++x)
            for (int y = -1; y <= 2; ++y) {
                ivec2 texel = clamp(base + ivec2(x, y), tileMin, tileMax);
                float depth = texelFetch(depthMap, texel, 0).r;
                float wx = x == -1 ? 1.0 - fraction.x : (x == 2 ? fraction.x : 1.0);
                float wy = y == -1 ? 1.0 - fraction.y : (y == 2 ? fraction.y : 1.0);
                vec2 tapOffset = (vec2(texel) - samplePosition) * tileTexel;
                float receiverDepth = projected.z + dot(depthGradient, tapOffset);
                blocked += receiverDepth - bias > depth ? wx * wy : 0.0;
            }
    } else {
        // Allow for depth quantization and subpixel rasterization error.
        float bias = max(depthBias * (1.0 - dot(normal, lightDirection)), depthBias);
        bias = max(bias, 2.0 / 16777215.0) + dot(abs(depthGradient), atlasTexel) / 128.0;
        for (int x = -1; x <= 1; ++x)
            for (int y = -1; y <= 1; ++y) {
                vec2 uv = projected.xy + vec2(x, y) * atlasTexel;
                vec2 sampleCenter = (floor(uv / atlasTexel) + 0.5) * atlasTexel;
                float receiverDepth = projected.z + dot(depthGradient, sampleCenter - projected.xy);
                blocked += receiverDepth - bias > texture(depthMap, uv).r ? 1.0 : 0.0;
            }
    }
    return 1.0 - strength * blocked / 9.0;
}

uniform Material material;
uniform DirLight dirLight;
uniform PointLight pointLights[MAX_POINT_LIGHTS];
uniform int pointLightCount;
uniform SpotLight spotLights[MAX_SPOT_LIGHTS];
uniform int spotLightCount;
uniform vec3 viewPos;

uniform sampler2D tex_albedo;
uniform sampler2D tex_metallic;
uniform sampler2D tex_roughness;
uniform sampler2D tex_normal;
uniform sampler2D tex_ao;
uniform sampler2D tex_height;

uniform bool use_tex_albedo;
uniform bool use_tex_metallic;
uniform bool use_tex_roughness;
uniform bool use_tex_normal;
uniform bool use_tex_ao;
uniform bool use_tex_height;
uniform bool uvMundo;

uniform bool recebe_luz;

vec3 fresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(1.0 - clamp(cosTheta, 0.0, 1.0), 5.0);
}

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;

    float nom = a2;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;

    return nom / denom;
}

float GeometrySchlickGGX(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    float ggx2 = GeometrySchlickGGX(NdotV, roughness);
    float ggx1 = GeometrySchlickGGX(NdotL, roughness);
    return ggx1 * ggx2;
}

vec3 calculateLightLo(vec3 L, vec3 radiance, vec3 N, vec3 V, vec3 albedo, float metallic, float roughness) {
    vec3 H = normalize(V + L);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    float NDF = DistributionGGX(N, H, roughness);
    float G = GeometrySmith(N, V, L, roughness);
    vec3 F = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 numerator = NDF * G * F;
    float denominator = 4.0 * max(dot(N, V), 0.0) * max(dot(N, L), 0.0) + 0.001;
    vec3 specular = numerator / denominator;

    vec3 kS = F;
    vec3 kD = (vec3(1.0) - kS) * (1.0 - metallic);
    float NdotL = max(dot(N, L), 0.0);
    return (kD * albedo / PI + specular) * radiance * NdotL;
}

float fogHash(vec3 p) {
    return fract(sin(dot(p, vec3(127.1, 311.7, 74.7))) * 43758.5453);
}

float fogNoise(vec3 p) {
    vec3 cell = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = fogHash(cell);
    float n100 = fogHash(cell + vec3(1.0, 0.0, 0.0));
    float n010 = fogHash(cell + vec3(0.0, 1.0, 0.0));
    float n110 = fogHash(cell + vec3(1.0, 1.0, 0.0));
    float n001 = fogHash(cell + vec3(0.0, 0.0, 1.0));
    float n101 = fogHash(cell + vec3(1.0, 0.0, 1.0));
    float n011 = fogHash(cell + vec3(0.0, 1.0, 1.0));
    float n111 = fogHash(cell + vec3(1.0, 1.0, 1.0));
    float a = mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y);
    float b = mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y);
    return mix(a, b, f.z);
}

float fogSunVisibility(vec3 worldPosition) {
    if (!shadowEnabled) return 1.0;
    vec4 clip = lightSpaceMatrix * vec4(worldPosition, 1.0);
    if (clip.w <= 0.0) return 1.0;
    vec3 projected = clip.xyz / clip.w * 0.5 + 0.5;
    if (any(lessThan(projected, vec3(0.0))) ||
        any(greaterThan(projected, vec3(1.0)))) return 1.0;
    float occluderDepth = texture(shadowMap, projected.xy).r;
    return mix(1.0, projected.z - max(shadowBias, 0.0005) <= occluderDepth ? 1.0 : 0.0,
               clamp(shadowStrength, 0.0, 1.0));
}

float fogPhase(float cosAngle) {
    float g = 0.35;
    float g2 = g * g;
    return (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * g * cosAngle, 0.001), 1.5);
}

vec3 applyVolumetricFog(vec3 surfaceColor) {
    vec3 ray = Position - viewPos;
    float totalDistance = length(ray);
    float start = max(fogMinDistance, 0.0);
    float endDistance = min(totalDistance, max(fogMaxDistance, start));
    if (endDistance <= start || fogDensity <= 0.0) return surfaceColor;

    const int FOG_STEPS = 12;
    vec3 rayDirection = ray / max(totalDistance, 0.0001);
    float stepLength = (endDistance - start) / float(FOG_STEPS);
    float transmittance = 1.0;
    vec3 inScattering = vec3(0.0);
    vec3 fogTint = pow(max(fogColor, vec3(0.0)), vec3(2.2));
    float sunPhase = fogPhase(dot(-rayDirection, normalize(-dirLight.direction)));

    for (int i = 0; i < FOG_STEPS; ++i) {
        float sampleDistance = start + (float(i) + 0.5) * stepLength;
        vec3 samplePosition = viewPos + rayDirection * sampleDistance;
        float heightFactor = exp(-max(samplePosition.y - fogBaseHeight, 0.0)
                                 * max(fogHeightFalloff, 0.0));
        float variation = mix(0.55, 1.45, fogNoise(samplePosition * 0.065));
        float density = max(fogDensity, 0.0) * heightFactor * variation;
        float opacity = 1.0 - exp(-density * stepLength);

        vec3 illumination = vec3(0.30);
        illumination += max(dirLight.ambient, vec3(0.0)) * 0.45;
        illumination += max(dirLight.color, vec3(0.0)) *
                        max(dirLight.intensity, 0.0) *
                        fogSunVisibility(samplePosition) * sunPhase * 0.22;

        for (int j = 0; j < min(pointLightCount, 4); ++j) {
            PointLight light = pointLights[j];
            vec3 towardLight = light.position - samplePosition;
            float d = length(towardLight);
            float attenuation = 1.0 / max(light.constant + light.linear * d +
                                          light.quadratic * d * d, 0.0001);
            float phase = fogPhase(dot(-rayDirection, towardLight / max(d, 0.0001)));
            illumination += max(light.color, vec3(0.0)) * max(light.intensity, 0.0) *
                            attenuation * phase * 0.12;
        }

        for (int j = 0; j < min(spotLightCount, 2); ++j) {
            SpotLight light = spotLights[j];
            vec3 fromLight = samplePosition - light.position;
            float d = length(fromLight);
            vec3 lightToSample = fromLight / max(d, 0.0001);
            float cone = dot(lightToSample, normalize(light.direction));
            float width = max(light.innerCutoff - light.outerCutoff, 0.0001);
            float coneFactor = smoothstep(0.0, 1.0,
                                         clamp((cone - light.outerCutoff) / width, 0.0, 1.0));
            float attenuation = 1.0 / max(light.constant + light.linear * d +
                                          light.quadratic * d * d, 0.0001);
            float phase = fogPhase(dot(-rayDirection, -lightToSample));
            illumination += max(light.color, vec3(0.0)) * max(light.intensity, 0.0) *
                            attenuation * coneFactor * phase * 0.12;
        }

        vec3 scattered = fogTint * illumination * max(fogScatteringStrength, 0.0);
        inScattering += transmittance * opacity * scattered;
        transmittance *= 1.0 - opacity;
        if (transmittance < 0.005) break;
    }

    return surfaceColor * transmittance + inScattering;
}

void main() {
    vec2 novoUv = Uv;
    if (uvMundo) {
        vec3 axis = abs(cross(dFdx(Position), dFdy(Position)));
        novoUv = axis.y >= axis.x && axis.y >= axis.z ? Position.xz
            : axis.x >= axis.z ? Position.zy : Position.xy;
    }
    novoUv = novoUv * vec2(material.uvRepeatX, material.uvRepeatY)
        + vec2(material.uvOffsetX, material.uvOffsetY);

    vec4 albedo = (use_tex_albedo ? texture(tex_albedo, novoUv) : vec4(1.0)) * material.albedo;
    if (foliageEnabled) {
        if (albedo.a < .4) discard;
        // Foliage carries its deterministic brightness in normal length; lighting normalizes it below.
        albedo.rgb *= length(Normal);
    }
    float metallic = clamp(material.metallic * (use_tex_metallic ? texture(tex_metallic, novoUv).r : 1.0), 0.0, 1.0);
    float roughness = clamp(material.roughness * (use_tex_roughness ? texture(tex_roughness, novoUv).r : 1.0), 0.04, 1.0);
    float ao = clamp(material.ao * (use_tex_ao ? texture(tex_ao, novoUv).r : 1.0), 0.0, 1.0);

    vec3 N = dot(Normal, Normal) > 1e-8
        ? normalize(Normal)
        : vec3(0.0, 1.0, 0.0);
    if (use_tex_normal) {
        // Normal maps are tangent-space vectors, not world-space normals.
        vec3 dpdx = dFdx(Position);
        vec3 dpdy = dFdy(Position);
        vec2 duvdx = dFdx(novoUv);
        vec2 duvdy = dFdy(novoUv);
        float determinant = duvdx.x * duvdy.y - duvdx.y * duvdy.x;
        if (abs(determinant) > 1e-8) {
            vec3 T = (dpdx * duvdy.y - dpdy * duvdx.y) / determinant;
            vec3 sourceB = (dpdy * duvdx.x - dpdx * duvdy.x) / determinant;
            T -= N * dot(N, T);
            vec3 mapped = texture(tex_normal, novoUv).rgb * 2.0 - 1.0;
            if (dot(T, T) > 1e-8 && dot(mapped, mapped) > 1e-8) {
                T = normalize(T);
                vec3 B = normalize(cross(N, T));
                B *= dot(B, sourceB) < 0.0 ? -1.0 : 1.0;
                N = normalize(mat3(T, B, N) * mapped);
            }
        }
    }

    vec3 V = normalize(viewPos - Position);
    vec3 result = vec3(0.0);

    vec3 ambient = dirLight.ambient * albedo.rgb * ao * dirLight.intensity;
    result += ambient;

    vec3 L_dir = normalize(-dirLight.direction);
    vec3 radiance_dir = dirLight.color * dirLight.intensity;
    float directionalVisibility = shadowVisibility(N, L_dir, shadowEnabled, shadowMap,
        lightSpaceMatrix, shadowBias, shadowStrength, vec2(0.0), 1.0);
    result += directionalVisibility * calculateLightLo(L_dir, radiance_dir, N, V, albedo.rgb, metallic, roughness);

    for (int i = 0; i < pointLightCount && i < MAX_POINT_LIGHTS; ++i) {
        PointLight light = pointLights[i];
        vec3 L = normalize(light.position - Position);
        float distanceToLight = length(light.position - Position);
        float attenuation = 1.0 / (light.constant + light.linear * distanceToLight + light.quadratic * distanceToLight * distanceToLight);
        vec3 radiance = light.color * light.intensity * attenuation;
        result += calculateLightLo(L, radiance, N, V, albedo.rgb, metallic, roughness);
    }

    for (int i = 0; i < spotLightCount && i < MAX_SPOT_LIGHTS; ++i) {
        SpotLight light = spotLights[i];
        vec3 toLight = light.position - Position;
        float distanceToLight = length(toLight);
        vec3 L = normalize(toLight);
        float visibility = shadowVisibility(N, L, light.shadowEnabled, spotShadowMap,
            light.shadowMatrix, light.shadowBias, light.shadowStrength,
            vec2(i % 4, i / 4) * 0.25, 0.25);
        float cone = dot(normalize(-L), normalize(light.direction));
        if (cone <= light.outerCutoff || light.intensity == 0.0) continue;
        float coneIntensity = smoothstep(light.outerCutoff, light.innerCutoff, cone);
        float attenuation = 1.0 / (light.constant + light.linear * distanceToLight
            + light.quadratic * distanceToLight * distanceToLight);
        vec3 radiance = light.color * light.intensity * attenuation * coneIntensity;
        result += visibility * calculateLightLo(L, radiance, N, V, albedo.rgb, metallic, roughness);
    }

    if (fogEnabled && fogDensity > 0.0) {
        result = applyVolumetricFog(result);
    }
    // Conversão gamma
    float gamma = 2.2;
    FragColor = vec4(pow(result.rgb, vec3(1.0 / gamma)), albedo.a);
}
