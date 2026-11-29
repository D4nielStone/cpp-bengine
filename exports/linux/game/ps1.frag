#version 330 core
in vec2 uv;
out vec4 FragColor;

uniform sampler2D sceneColor;
uniform vec2 viewportSize;

// Configurações ajustáveis do efeito PS1
const vec2 targetResolution = vec2(320.0, 240.0); // Resolução nativa clássica
const float colorDepth = 32.0;                   // 32 níveis por canal (15-bit RGB / 5 bits por canal)
const float ditherStrength = 1.0;                // Intensidade do pontilhado (0.0 desativa)

// Matriz de Bayer 4x4 para Dithering Ordenado
float getBayer4x4(vec2 pos) {
    int x = int(mod(pos.x, 4.0));
    int y = int(mod(pos.y, 4.0));
    int index = y * 4 + x;
    
    const float bayer[16] = float[16](
        -0.5000,  0.0000, -0.3750,  0.1250,
         0.2500, -0.2500,  0.3750, -0.1250,
        -0.3125,  0.1875, -0.4375,  0.0625,
         0.4375, -0.0625,  0.3125, -0.1875
    );
    
    return bayer[index];
}

void main() {
    // 1. Pixelização (Downsampling)
    // Ajusta a proporção (aspect ratio) da tela para evitar pixels esticados em monitores widescreen
    float aspect = viewportSize.x / viewportSize.y;
    vec2 res = vec2(targetResolution.y * aspect, targetResolution.y);
    
    vec2 pixelCoord = floor(uv * res);
    vec2 snappedUV = (pixelCoord + 0.5) / res;
    
    vec4 texColor = texture(sceneColor, snappedUV);
    
    // 2. Dithering (Pontilhado)
    // Aplica um pequeno ruído ordenado baseado na posição do pixel virtual antes de cortar as cores
    float dither = getBayer4x4(pixelCoord) * (ditherStrength / colorDepth);
    vec3 color = texColor.rgb + dither;
    
    // 3. Quantização de Cores (Posterização 15-bit)
    // Reduz a precisão das cores de 256 níveis (8-bit) para 32 níveis (5-bit) por canal
    color = floor(color * colorDepth + 0.5) / colorDepth;
    
    FragColor = vec4(clamp(color, 0.0, 1.0), texColor.a);
}
