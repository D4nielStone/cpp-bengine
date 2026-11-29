#version 330 core
in vec2 Uv;
in vec3 Position;
uniform bool uvMundo;
struct Material {
    vec4 albedo;
    float metallic, roughness, ao, uvOffsetX, uvOffsetY, uvRepeatX, uvRepeatY;
};
uniform Material material;
uniform sampler2D tex_albedo;
uniform bool use_tex_albedo;
void main() {
    vec2 sourceUv=Uv;
    if(uvMundo) {
        vec3 axis=abs(cross(dFdx(Position),dFdy(Position)));
        sourceUv=axis.y>=axis.x && axis.y>=axis.z ? Position.xz : axis.x>=axis.z ? Position.zy : Position.xy;
    }
    vec2 uv=sourceUv*vec2(material.uvRepeatX,material.uvRepeatY)+vec2(material.uvOffsetX,material.uvOffsetY);
    float alpha=material.albedo.a*(use_tex_albedo ? texture(tex_albedo,uv).a : 1.0);
    if(alpha<.4) discard;
}
