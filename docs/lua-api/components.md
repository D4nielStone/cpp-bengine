# Lua: componentes

Todos os componentes abaixo são consultados em uma entidade existente com
`gameObject:GetComponent("Nome")`. `GetComponent` retorna `nil` se o componente
não existir. Lua não oferece uma função geral para adicionar componentes ou
entidades.

## `HUD`

`HUD:Remove(id)` remove um elemento da interface e todos os seus descendentes.
Retorna `true` se removeu o ID e `false` se ele não existir. Consulte o guia de
[HUD modular](../HUD.md) para criar e configurar colunas e outros widgets.

## `Renderer`

| Campo | Acesso | Observação |
|---|---|---|
| `enabled` | leitura/escrita | Alias de `visible`. |
| `visible` | leitura/escrita | Ativa ou oculta a renderização da entidade. |
| `castShadows` | leitura/escrita | Controla se o Renderer projeta sombras. |
| `receiveShadows` | leitura/escrita | Controla se recebe sombras. |

`enabled` e `visible` referem-se ao mesmo estado.

## `Rigidbody`

| Campo/método | Acesso | Contrato |
|---|---|---|
| `mass` | leitura/escrita | Escrita usa `setMass`; valores não positivos tornam o corpo estático. |
| `friction` | leitura/escrita | Coeficiente de atrito. |
| `restitution` | leitura/escrita | Coeficiente de restituição. |
| `velocity` | leitura/escrita | Velocidade linear, como `Vector3`. A escrita ativa o corpo. |
| `AddForce(vector)` | método | Aplica força central e ativa o corpo. |
| `SetLinearFactor(vector)` | método | Define os fatores de movimento linear. |
| `SetAngularFactor(vector)` | método | Define os fatores de movimento angular. |

Esses métodos operam em um corpo já existente. A API Lua não configura shape,
colisor, massa do corpo de forma inicial, nem troca seu tipo para character.
Consulte [Física e colisão](../PHYSICS.md) para os tipos usados pelo editor e
pelo formato de cena.

## `Camera`

| Propriedade | Acesso | Semântica |
|---|---|---|
| `forward` | leitura | Direção mundial atual da visão, como `Vector3`. |
| `fieldOfView` | leitura/escrita | Campo de visão em graus. |
| `aspect` | somente leitura | Aspecto calculado/armazenado pela câmera. |
| `viewportWidth`, `viewportHeight` | somente leitura | Largura e altura da imagem da câmera em pixels. |
| `nearClipPlane` | leitura/escrita | Plano próximo. |
| `farClipPlane` | leitura/escrita | Plano distante. |
| `orthographic` | leitura/escrita | Ativa projeção ortográfica. |
| `orthographicSize` | leitura/escrita | Escala ortográfica. |
| `backgroundColor` | leitura/escrita | Cor sólida de fundo (`Color`); padrão de câmeras novas: `Color(0.16, 0.16, 0.16, 1)`. |
| `useSkybox` | leitura/escrita | Ativa o skybox da câmera. |
| `skyboxImage` | leitura/escrita | Caminho da imagem de skybox. |
| `fogEnabled` | leitura/escrita | Ativa neblina. |
| `fogColor` | leitura/escrita | Cor da neblina (`Color`). |
| `fogDensity` | leitura/escrita | Densidade da neblina. |

O céu e o zênite de câmeras novas são cinza neutro. Os projetos Empty/FPP
herdam esse padrão; cores já salvas continuam valendo. Veja
[o exemplo de câmera cinza](examples/neutral_camera.lua).

O binding escreve diretamente nas configurações da câmera; não faz validação
adicional para cada atribuição Lua. A validade final depende do uso pelo
renderizador.

| Método | Resultado |
|---|---|
| `camera:worldToScreen(position)` | `Vector3(x, y, depth)` para uma posição global, ou `nil` se a projeção for inválida ou o ponto estiver atrás de uma câmera em perspectiva. |
| `camera:screenToWorld(Vector3(x, y, depth))` | Posição global como `Vector3`, ou `nil` se a conversão for inválida. |
| `camera:traceRay(maxDistance, ignore, x, y)` | Primeiro impacto no mundo de física, ou `nil`. O impacto contém `entity` (`GameObject`), `point`, `normal` e `distance`. |

As coordenadas de tela são pixels da imagem da câmera, com origem no canto
superior esquerdo. A profundidade projetada vai de 0 no plano próximo a 1 no
plano distante. Pontos fora da imagem podem produzir valores fora desses
limites. A profundidade em perspectiva varia de forma não linear.

`traceRay()` usa o centro da imagem e alcance de 300 unidades. Passe um
`GameObject` como segundo argumento para ignorar seu colisor, como no caso
do jogador. Para mirar em outro ponto, informe os dois pixels e use `nil`
no segundo argumento se desejar incluir todos os colisores. A distância é
medida a partir da câmera em perspectiva ou do plano próximo em ortográfica.
A consulta usa os colisores ativos do runtime e retorna o impacto mais
próximo, inclusive em sensores com colisão habilitada.

Veja o [exemplo de coleta de lanterna](./getting-started.md#coletar-uma-lanterna).

## Iluminação

`DirectionalLight` expõe campos graváveis `direction`, `ambient`, `color`
(vetores), `intensity`, `shadows`, `shadowDistance`, `shadowBias` e
`shadowStrength`.

`PointLight` expõe `position`, `color` (vetores), `intensity`, `constant`,
`linear` e `quadratic`.

`SpotLight` expõe os campos de ponto `position`, `color`, `intensity`,
`constant`, `linear` e `quadratic`, além de `direction`, `worldPosition`,
`worldDirection`, `innerCutoff`, `outerCutoff`, `shadows`, `shadowDistance`,
`shadowBias` e `shadowStrength`. Também oferece `GetWorldDirection()`,
`SetInnerCutoff(value)` e `SetOuterCutoff(value)`. Os métodos/setters de cutoff
limitam os ângulos para manter `innerCutoff < outerCutoff`.

As cores dos componentes de iluminação são `Vector3`, não `Color`. A API Lua
não registra membros para alterar resolução de sombra.

## Áudio

`SoundListener` expõe `enabled`, leitura/escrita.

`SoundPlayer` expõe os campos leitura/escrita `clip`, `volume`, `pitch`,
`radius`, `looping` e `playOnAwake`. Esses campos editam a configuração do componente. `Play()` reinicia o clipe,
`Pause()` preserva o cursor, `Resume()` continua (ou inicia se não houver voz),
e `Stop()` libera a voz. Retornam `false` para componentes removidos; Play/Resume
exigem clip não vazio. A última solicitação antes da atualização de áudio prevalece.
`isPlaying` é somente leitura e reflete a última atualização do backend; uma
solicitação aceita não garante que arquivo/dispositivo estejam disponíveis.
Controles explícitos substituem playOnAwake até o componente ser recriado.
Trocar clip recria a voz; um one-shot concluído só reinicia com Play. Estado de
reprodução não é salvo nem copiado. Não há seek nem múltiplas vozes por componente.
O listener segue a orientação global sem decomposição Euler; a câmera usa +X
como frente e +Z como direita com rotação local zero. A direção lateral é normalizada,
inclusive em hierarquias com escala não uniforme. Fonte coincidente usa pan central.
O backend reduz os clipes espaciais a mono e aplica uma única curva estéreo, com
potência constante por padrão e suavização por amostra de 20 ms. A atenuação continua
linear, `max(0, 1 - distância / radius)`, separada do pan; `volume` multiplica ambos
os canais. Essa correção altera o balanço audível de cenas existentes.

No Inspector, arraste os pontos azuis (L) e laranja (R), clique no gráfico para ver
os ganhos em um pan de -1 a +1, use **Mirror pan edits** para espelhar as edições e
**Reset stereo pan** para restaurar o padrão. A interpolação é linear em potência
(quadrado do ganho), com continuidade nos pontos. Curvas personalizadas podem
alterar a potência total. Os pontos e a opção de espelhamento são salvos na cena,
copiados com a entidade e suportam desfazer/refazer. Cenas antigas recebem o padrão.
Essas opções são exclusivas do Inspector; não adicionam campos nem comandos Lua.
Veja [controle espacial de áudio](examples/spatial_audio.lua).

## `Animation`

`gameObject:GetComponent("Animation")` retorna o componente existente ou `nil`.
`Play(clip?)`, `Pause()`, `Stop()`, `Seek(seconds)`, `CrossFade(clip, seconds)` e
`SetSpeed(multiplier)` retornam booleano. Os comandos são aplicados na próxima
atualização de animação; caminhos são relativos ao projeto. `speed` é editável
entre 0 e 100; `time`, `isPlaying` e `isBlending` são somente leitura e refletem
a última atualização. Controles sobre um componente removido retornam `false`.

Veja [Animação: prévia, controle Lua e blending](../ANIMATION.md#controle-lua-e-blending)
para contratos de transição, exemplos e comportamento de canais discretos.

- [Gerenciamento de cenas e Pathfinder para inimigos](./scenes-and-navigation.md)

## Shaders personalizados

`Renderer:SetShader(malha, vertex, fragment)`, `SetUniform(malha, nome, tipo, valor)`
e `RemoveUniform(malha, nome)` editam materiais com índice de malha começando em 1.
`Camera.postProcessShader` seleciona o filtro, `Camera:SetUniform(nome, tipo, valor)`
e `RemoveUniform(nome)` controlam seus parâmetros. Consulte os
[tipos aceitos e uniforms reservados](globals-and-shaders.md).

### Renderer foliage

`ConfigureFoliage(json)` and `ClearFoliage()` control a rectangular field using existing model meshes/materials. The JSON recipe is serialized with Renderer. See [Foliage fields](foliage.md) for defaults, bounds, coordinate conventions and a complete setup example.

[Alinhar e dimensionar uma HUD](../tutoriais/hud.md) mostra como usar `HudElement.anchorX` e `anchorY`. [Gerar terreno e grama](../tutoriais/terreno.md) usa o campo opcional `heights` de `Renderer:ConfigureFoliage`. Os templates Empty e FPP podem receber os exemplos sem modificar os scripts iniciais.

`HudElement.layer` controla a ordem de desenho entre widgets: `0` representa
o viewport e inteiros positivos são desenhados em ordem crescente acima dele.
