# Plantar grama no relevo de um terreno procedural

![Corte do terreno com raízes sobre os triângulos e três níveis de detalhe](../screenshots/terrain-lod.png)

## Terreno procedural por chunks

O streamer procedural usa uma seed fixa, tamanho de chunk, resolução e raios de
carregamento configuráveis. A altura é calculada pelas coordenadas mundiais,
não pelo índice da malha local, portanto bordas adjacentes continuam suaves e
a mesma seed produz o mesmo relevo. Ao mover o centro de referência, chunks
novos entram no cache e chunks distantes são removidos sem recriar áreas já
residentes.

Vegetação procedural segue as regras de altura mínima e inclinação máxima. Os
pontos são determinísticos por seed/chunk e usam a altura calculada da superfície.

1. Em **Files**, abra o menu de contexto da pasta do projeto e escolha **Gerar terreno procedural**. Comece com largura 32 e 32 células por eixo. A expressão Lua recebe a posição local `x, z` em unidades da cena.
2. Para colinas suaves, use `3 * perlin(x / 12, z / 12)`. Para acrescentar ondulações menores, some `0.45 * perlin(x / 3, z / 3)`. Para um vale, experimente `math.abs(x) * 0.18 + perlin(x / 8, z / 8)`. A largura controla a extensão do terreno. O número de células controla a menor ondulação que a malha consegue representar.
3. Clique em **Gerar**. Arraste o **terrain.obj** da nova pasta para a cena. Para a vegetação, use **Copiar exemplos de efeitos** na Referência da API. Arraste **assets/models/grass_clump.obj** para uma segunda entidade. Mantenha posição, rotação e escala iguais às do terreno.
4. Anexe **grass.lua**, gerado ao lado do terreno, à entidade da grama. Inicie Play. Cada planta recebe a altura do triângulo sob sua raiz. O script configura o campo uma vez em setup. Para trocar o relevo, gere outro par de arquivos.
5. Para reproduzir a variedade da estufa, use um modelo com uma touceira e uma flor em malhas separadas. Na receita de grass.lua, use `"species":[0,1]` se essas forem as duas primeiras malhas. Ajuste `density` (plantas por unidade quadrada), `wind` e `seed`. Aumente a densidade aos poucos e acompanhe o frametime no Profiler.

## Ajustar LOD e corte por visibilidade

Insira estes campos no objeto JSON de ConfigureFoliage, junto a width, depth e heights:

```json
"near_distance": 8, "middle_distance": 20, "far_distance": 45,
"transition": 3, "shadow_distance": 18, "chunk_size": 6
```

Caminhe para longe do campo. A densidade passa de 100% para 45%, depois 15%, até desaparecer em 45 unidades. Para trocar também a geometria de uma espécie, prepare três malhas e use `"species":[0],"lod1":[1],"lod2":[2]`. Use uma touceira completa perto e menos lâminas nos modelos distantes. O campo corta grupos fora do frustum da câmera e avalia as sombras separadamente. Grupos menores reduzem a vegetação enviada nas bordas da imagem e aumentam o número potencial de chamadas de desenho.

A grade de alturas descreve o terreno gerado. Ao esculpir o OBJ depois da geração, atualize também as amostras. Para outras opções consulte [Campos de vegetação](../lua-api/foliage.md).

Instâncias comuns de Renderer também são testadas individualmente contra o frustum antes de formar os lotes de desenho. Em materiais que deformam a malha pelo vertex shader, ajuste **Shader Bounds Padding** para incluir a excursão máxima e evitar cortes na borda do quadro.

## Gerar um terreno em Play com Lua

Para terreno em blocos, crie uma entidade com um cubo unitário centrado na origem. Em **Copiar exemplos de efeitos**, instale os scripts e anexe **scripts/examples/terrain_columns.lua** ao cubo. Ajuste **seed** e **amplitude** no inspetor e inicie Play. O [código completo](../lua-api/examples/terrain_columns.lua) calcula ruído de gradiente com interpolação quíntica e envia as 1.024 colunas para a primeira malha em uma chamada a SetInstances. Cada coluna tem a base em Y = 0. As instâncias são visuais e compartilham o material do cubo.

Na vegetação, cada grupo inteiramente fora do quadro deixa de gerar chamadas de desenho. Nos grupos que cruzam a borda, a GPU também descarta as plantas completamente externas antes de calcular vento e interação. A margem considera a escala e a deformação da planta para preservar folhas que ainda entram na imagem.
