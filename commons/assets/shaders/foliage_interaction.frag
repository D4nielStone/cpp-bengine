#version 330 core
in vec2 uv;
out vec4 result;
uniform sampler2D previousMap;
uniform bool resetMap, hasPlayer;
uniform float decay, radius;
uniform vec2 fieldSize, segmentStart, segmentEnd;
void main() {
    vec2 old=resetMap ? vec2(0) : texture(previousMap,uv).xy*decay;
    vec2 p=(uv-.5)*fieldSize;
    vec2 segment=segmentEnd-segmentStart;
    float t=clamp(dot(p-segmentStart,segment)/max(dot(segment,segment),.000001),0.0,1.0);
    vec2 delta=p-(segmentStart+t*segment);
    float distance=length(delta);
    vec2 push=delta/max(distance,.001)*(1.0-smoothstep(0.0,radius,distance))*1.5;
    if(hasPlayer && length(push)>length(old)) old=push;
    result=vec4(old,0,1);
}
