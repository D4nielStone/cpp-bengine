#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUV;
uniform samplerBuffer instanceBuffer;
uniform int instanceOffset;
out vec3 Normal;
out vec3 Position;
out vec2 Uv;
uniform mat4 model, view, projection;
uniform vec3 foliageEye, geometryLevels;
uniform bool shadowPass, cullPlants;
uniform vec4 cullPlane[6];
uniform float plantRadius;
uniform float foliageShadowDistance;
uniform vec4 foliageLOD;
uniform float engineTime, windStrength;
uniform sampler2D interactionMap;
uniform vec2 fieldSize;
float density(float d) {
    float v=1.0-.55*smoothstep(foliageLOD.x-foliageLOD.w,foliageLOD.x,d);
    v-=.30*smoothstep(foliageLOD.y-foliageLOD.w,foliageLOD.y,d);
    return v*(1.0-smoothstep(foliageLOD.z-foliageLOD.w,foliageLOD.z,d));
}
void main() {
    vec4 positionYaw=texelFetch(instanceBuffer,(instanceOffset+gl_InstanceID)*2);
    vec4 scaleTint=texelFetch(instanceBuffer,(instanceOffset+gl_InstanceID)*2+1);
    Uv=aUV;
    vec3 root=(model*vec4(positionYaw.xyz,1)).xyz;
    if (cullPlants) {
        for (int i=0; i<6; ++i) {
            if (dot(cullPlane[i],vec4(root,1.0)) < -plantRadius*scaleTint.x) {
                gl_Position=vec4(2.0,2.0,2.0,1.0);
                return;
            }
        }
    }
    float distance=length(root-foliageEye);
    float amount=density(distance);
    float fade=smoothstep(scaleTint.z,min(1.0,scaleTint.z+.025),amount);
    float t1=smoothstep(foliageLOD.x-foliageLOD.w,foliageLOD.x,distance);
    float t2=smoothstep(foliageLOD.y-foliageLOD.w,foliageLOD.y,distance);
    fade*=dot(geometryLevels,vec3(1.0-t1,t1-t2,t2));
    if(shadowPass) fade*=1.0-smoothstep(max(0.0,foliageShadowDistance-foliageLOD.w),max(.001,foliageShadowDistance),distance);
    float c=cos(positionYaw.w),s=sin(positionYaw.w);
    mat3 rotation=mat3(c,0,-s,0,1,0,s,0,c);
    vec3 local=rotation*aPos*scaleTint.x*fade;
    vec3 normal=rotation*aNormal;
    vec2 uv=positionYaw.xz/fieldSize+.5;
    vec2 interaction=texture(interactionMap,uv).xy;
    float phase=dot(root.xz,vec2(.41,.27))+engineTime*1.7;
    vec2 bend=interaction+vec2(.8,.2)*sin(phase)*windStrength;
    float height=max(local.y,0.0);
    local.xz+=bend*height;
    normal.y-=dot(normal.xz,bend);
    Normal=normalize(transpose(inverse(mat3(model)))*normal)*scaleTint.y;
    Position=(model*vec4(positionYaw.xyz+local,1)).xyz;
    gl_Position=projection*view*vec4(Position,1);
}
