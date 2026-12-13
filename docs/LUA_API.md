# API Lua

Esta página é o ponto de entrada legado e compatível para a referência Lua.
Consulte o [índice da documentação Lua](./lua-api/README.md) para a API
completa, organizada por tópico.

`SceneManager.SetLoadingScreen(caminho)` define a imagem de transição em Play e no jogo exportado. Passe `""` para desativar. `SceneManager.DontDestroyOnLoad(objeto)` mantém um objeto entre trocas de cena. [Exemplo de troca de cena](./lua-api/scenes-and-navigation.md)

## Céu padrão

Novas câmeras usam `Color(0.16, 0.16, 0.16, 1)` em `Camera.backgroundColor`,
com zênite também cinza. Cores explícitas de cenas existentes são preservadas.
Os templates Empty/FPP herdam esse padrão; o comando visual de cor da câmera
e a dica da conclusão de código usam o mesmo valor.

Em `setup` e `update`, `Time.Wait(secs)` suspende o callback e retoma na próxima linha após a espera. [Tempo e exemplos](./lua-api/input-time-debug.md)

## Início rápido

```lua
local move_speed = 5.0

function onCreate()
    local body = gameObject:GetComponent("Rigidbody")
    if body then
        Debug.Log("Controlador pronto para " .. gameObject.id)
    end
end

function onUpdate()
    local body = gameObject:GetComponent("Rigidbody")
    if not body then return end

    local forward = Input.GetAxis("Vertical")
    body.velocity = Vector3(0, body.velocity.y, forward * move_speed)
end
```

`onCollide(other)` é chamado uma vez quando dois colliders começam contato,
com o outro `GameObject` como argumento; separação e novo contato geram nova
chamada. `setup()` e `update()` seguem aceitos como aliases legados quando os
novos callbacks correspondentes não existem. [Ciclo de vida completo](./lua-api/getting-started.md#funções-de-ciclo-de-vida).

Consulte:

- [Primeiros passos e ciclo de vida](./lua-api/getting-started.md)
- [Objetos, transformações e funções globais](./lua-api/objects-and-transforms.md)
- [Componentes disponíveis](./lua-api/components.md)
- [Entrada, tempo e depuração](./lua-api/input-time-debug.md)
- [Propriedades configuráveis no Inspector](./lua-api/script-properties.md)
- [Compatibilidade, recursos e limitações](./lua-api/compatibility.md)

`math.lerp(a, b, t)` interpola números e permite extrapolação; para vetores,
use `a:lerp(b, t)`. A biblioteca padrão `math` continua disponível.

## Sombras em tempo real

Luzes direcionais e holofotes expõem propriedades de sombra listadas na
[referência de componentes](./lua-api/components.md). A API Lua
reflete os componentes que existem no código; ela não cria luzes nem entidades.

## HUD

`gameObject:AddHUD()` cria ou recupera a HUD; `GetComponent("HUD")` consulta.
Veja [HUD modular](HUD.md) para hierarquia em qualquer widget, posições relativas,
`HUD:Find(id)`/`Get(id ou índice)`, fontes TTF/OTF, imagens, cores, opacidade
e fragmentos GLSL. `Add(tipo,texto,pai)` aceita índice ou ID do pai; omitir
o pai cria na raiz. `SetScreenPosition` mantém coordenadas do viewport.
`HUD:Remove(id)` remove o elemento e seus descendentes, retornando se o ID foi
encontrado.
Novos widgets usam layout livre relativo ao pai e tamanho 160 × 40; use
`absolute=false` para fluxo BGUI. Cenas antigas preservam seus padrões salvos.
Novos campos de aparência e `id`/`callback` estão documentados no guia.

## Animações e consulta no editor

`GetComponent("Animation")` expõe reprodução, pausa, busca e transições por
`CrossFade`. Veja [controle Lua e blending](./ANIMATION.md#controle-lua-e-blending).
No painel **Arquivos**, o botão **Documentação** abre os guias no repositório.

- [Gerenciamento de cenas e Pathfinder para inimigos](./lua-api/scenes-and-navigation.md)

O modo **Gestão de cenas → Script em blocos** também oferece a API em uma
paleta por categorias, com busca e argumentos editáveis. Por exemplo,
`Translate(Vector3(x, y, z))` aparece como **Mover**, com alvo e três campos.
Veja [edição visual de scripts](./SCENE_WORKFLOW.md#script-em-blocos).

## Variáveis compartilhadas e uniforms GLSL

`Globals.Set/Get/Has/Remove/Clear` compartilham valores entre arquivos Lua da mesma
cena. `Renderer:SetShader/SetUniform/RemoveUniform`, `Camera.postProcessShader`,
`Camera:SetUniform/RemoveUniform` e `Shader.GetUniforms` expõem parâmetros de
materiais e filtros. Veja [contratos, exemplos, persistência e limites](lua-api/globals-and-shaders.md).

A API moderna usa `State.Scene/Entity/Session/Local` para escopos explícitos e
`Events.Subscribe/Emit/Unsubscribe/Clear` para comunicação desacoplada.
`Globals` permanece compatível como alias legado do estado de cena.

O [guia ilustrado de efeitos visuais](lua-api/visual-effects.md) mostra como
configurar god rays, neblina volumétrica, flare radial, GTAO, bloom e pólen
instanciado no Inspector e em Lua.

## Controle de áudio

`SoundPlayer:Play()`, `Pause()`, `Resume()` e `Stop()` solicitam transporte ao
backend espacial; `isPlaying` é somente leitura. O pan estéreo usa potência
constante por padrão e suavização de 20 ms por amostra. A curva é configurada
no Inspector e salva na cena, separada da atenuação linear por `radius`. Consulte o contrato
[de áudio](./lua-api/components.md#áudio) e o [exemplo](./lua-api/examples/spatial_audio.lua).

## HUD: alinhamento de texto

`HudElement.alignment` aplica Start/Center/End também ao texto renderizado,
com os mesmos valores 0/1/2 já disponíveis. Veja [HUD](HUD.md).
`HudElement.layer` aceita um inteiro de 0 a 10000; 0 representa o viewport e
camadas maiores são desenhadas acima.

### GPU foliage

`Renderer:ConfigureFoliage(json)` configures a GPU-instanced field on an existing model; `Renderer:ClearFoliage()` restores ordinary submission. Species indices in this JSON are zero-based. See [complete contract and example](lua-api/foliage.md).

### Procedural terrain

`gameObject:GetComponent("Terrain")` exposes `Update(worldX, worldZ, renderer)`,
which refreshes the resident chunks and rebuilds the triangle mesh at the
selected world position. Use the character camera transform in Lua to follow
the player; do not rely on the editor camera. `LoadedChunkCount` reports the
resident chunk count. The same settings are serialized with the terrain
component and are deterministic for a seed.

## Tutoriais

- [HUD com anchorX e anchorY](./tutoriais/hud.md)
- [Terreno Perlin e grama sobre uma grade de alturas](./tutoriais/terreno.md)
- [Gaussian blur, bloom e flare](./tutoriais/shaders.md)
