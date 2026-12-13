# Lua: primeiros passos

## Associar um script

No editor, crie ou importe um arquivo `.lua` e associe-o a uma entidade pelo
Inspector ou arraste-o para a entidade. O componente `code` armazena o caminho
do script e pode conter scripts adicionais, cada um com seu próprio estado Lua.
Os caminhos do projeto devem ser relativos à raiz do projeto sempre que
possível.

## Scripts prontos

No painel **Arquivos**, abra **Novo script Lua…**. O único modelo disponível é
**Controle FPP (jogador e câmera)**, copiado para a pasta atual. Ele reúne WASD e
rotação X/Y. Anexe-o uma vez e selecione `player` e `camera` no Inspector.
WASD segue a projeção horizontal da câmera, preservando a velocidade vertical
do Rigidbody; sem Rigidbody, usa Transform e `Time.deltaTime`. Câmeras fora da
hierarquia mantêm o deslocamento inicial. Velocidade e sensibilidade ficam no
Inspector. Novos projetos FPP usam `scripts/fpp_controller.lua` no jogador, com
as duas referências preenchidas. Scripts de projetos existentes são preservados.

Projetos Empty e FPP começam com céu cinza (`Camera.backgroundColor` com RGB
0.16 e alfa 1); personalizar o céu não exige mudar os scripts de navegação.

## Funções de ciclo de vida

```lua
function onCreate()
    -- Executada uma vez quando este script é inicializado.
end

function onCollide(other)
    -- Executada ao iniciar contato físico; other é o outro GameObject.
end

function onUpdate()
    -- Executada em cada atualização do sistema de scripts.
end
```

As três funções são opcionais. O runtime carrega e executa o arquivo e chama
`onCreate` uma vez antes das atualizações normais. `onCollide(other)` dispara
uma vez quando começa um contato entre dois colliders; um novo contato após
separação dispara novamente. `other` é um `GameObject`, tanto para colisões
sólidas como para triggers. `onUpdate` é chamado a cada atualização. Os aliases
legados `setup` e `update` continuam funcionando quando o respectivo callback
`onCreate` ou `onUpdate` não está definido. `Time`
começa com `deltaTime == 0` e `time == 0`; antes de cada `update`, o sistema
atualiza ambos. O `deltaTime` entregue ao script é limitado a 0,1 segundo.

Cada script adicional é inicializado e atualizado separadamente. Erros Lua em
inicialização ou atualização são registrados no log e aquele script deixa de
ser atualizado; os demais scripts continuam.

## Exemplo: movimentação horizontal

```lua
local speed = 5.0
local body

function onCreate()
    body = gameObject:GetComponent("Rigidbody")
    if not body then
        Debug.Log("Esta entidade precisa de um Rigidbody.")
    end
end

function onUpdate()
    if not body then return end

    local horizontal = Input.GetAxis("Horizontal")
    local vertical = Input.GetAxis("Vertical")
    local velocity = body.velocity
    body.velocity = Vector3(
        horizontal * speed,
        velocity.y,
        vertical * speed
    )
end
```

Os eixos usam WASD e retornam valores de -1 a 1. Para consultar teclas
individualmente, use `Input.GetKey`; veja [Input e tempo](./input-time-debug.md).

## Exemplo: câmera em uma entidade filha

```lua
local pitch = 0.0

function onCreate()
    pitch = transform.localEulerAngles.x
    Input.SetMouseCaptured(true)
end

function onUpdate()
    local _, mouse_y = Input.GetMouseDelta()
    pitch = math.max(-89.0, math.min(89.0, pitch - mouse_y * 0.12))
    transform.localEulerAngles = Vector3(pitch, 0.0, 0.0)
end
```

Esse exemplo controla apenas o eixo local X. A rotação global pode continuar
sendo herdada do pai. Veja [Transform e objetos](./objects-and-transforms.md).

## Bibliotecas Lua

O estado abre as bibliotecas padrão `base` e `math`. Não presuma que
`io`, `os`, `package`, `debug`, `string`, `table` ou `coroutine` estejam
abertas. Em runtime empacotado, `loadfile` e `dofile` são adaptados para ler
recursos embutidos.

## Coletar uma lanterna

Copie [flashlight_pickup.lua](./examples/flashlight_pickup.lua) para a pasta
`scripts` do projeto e associe-o à entidade da lanterna. Adicione um
`Rigidbody` com colisão habilitada à lanterna para que o raycast possa
detectá-la. No Inspector, atribua as entidades da câmera e do jogador a
`cam` e `player`. Em Play, mire na lanterna e pressione **E**.

O texto **E** acompanha a lanterna enquanto ela está ao alcance e dentro da
imagem da câmera. O script projeta um ponto acima dela com `worldToScreen`
e move o texto 2D com `SetScreenPosition`. Ajuste `prompt_height` para mudar
a altura do aviso.

Na coleta, a lanterna vira filha do jogador e seu `Rigidbody` é removido,
assim ela acompanha a transformação do jogador. Ajuste `hold_x`, `hold_y`
e `hold_z` no Inspector para posicioná-la no referencial do jogador.

## Próximos tópicos

- [Referência de objetos e Transform](./objects-and-transforms.md)
- [Componentes registrados](./components.md)
- [Propriedades editáveis no Inspector](./script-properties.md)
