in vec2 TexCoord;
out vec4 FragColor;
uniform sampler2D tex;
uniform float hudTime;
void main() { float coverage = texture(tex, TexCoord).r; float pulse = 0.65 + 0.35 * sin(hudTime * 3.0); FragColor = vec4(0,0 ,0,1/hudTime); }
