# Escrever um shader de câmera e aplicar Gaussian blur

![Amostras de um filtro gaussiano com pesos 1 2 1, 2 4 2, 1 2 1](../screenshots/gaussian-kernel.png)

Em **Files → Novo shader GLSL**, escolha um fragmento de câmera. Selecione a câmera e atribua o arquivo em **Camera Post-processing**. Para começar com um filtro executável, use **Copiar exemplos de efeitos** na Referência da API e selecione **assets/shaders/gaussian_blur.frag**.

```glsl
#version 330 core
in vec2 uv;
out vec4 FragColor;
uniform sampler2D sceneColor;
uniform vec2 viewportSize;
void main() {
    vec2 pixel = 1.0 / viewportSize;
    vec4 sum = vec4(0.0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float weight = float((2 - abs(x)) * (2 - abs(y)));
            sum += weight * texture(sceneColor, clamp(uv + vec2(x,y)*pixel, 0.0, 1.0));
        }
    FragColor = sum / 16.0;
}
```

Cada passo UV corresponde a um pixel da imagem de entrada. O centro contribui quatro vezes e cada canto uma vez. Dividir pela soma dos pesos mantém o brilho de áreas uniformes. No exemplo instalado, ajuste **radius** para mudar a distância entre amostras. Comece com 1 e compare com 0 para ver a imagem original.

![A mesma cena com o shader em raio zero e raio três](../screenshots/gaussian-estufa.png)

Para destacar apenas áreas claras, use **bloom_grade.frag** em **Passes adicionais em ordem** e ajuste bloomStrength. Para o flare solar, use **sun_atmosphere.frag** como passe principal, direcione a luz para a cena e enquadre o sol. O [tutorial ilustrado da estufa](../lua-api/visual-effects.md) mostra a mesma câmera antes e depois dos raios volumétricos e explica a ordem de composição.

## Motion blur da câmera

Copie `assets/shaders/motion_blur.frag` em **Copiar exemplos de efeitos** e
atribua-o como shader principal em **Camera Post-processing**. O passe reprojeta
a profundidade opaca pela matriz da câmera do frame anterior e desfoca ao longo
do deslocamento aparente causado pelo movimento da câmera. Ajuste
`motionBlurStrength` (padrão `1.0`) e `maxMotionPixels` (padrão `24.0`) nos
uniforms da câmera para controlar a intensidade e limitar o comprimento do
rastro. O fundo sem profundidade permanece nítido. Este exemplo trata movimento
da câmera; objetos que se movem com a câmera parada não têm vetores individuais
de movimento no pipeline atual.
