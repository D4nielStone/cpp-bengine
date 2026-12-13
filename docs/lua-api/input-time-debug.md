# Lua: entrada, tempo e diagnóstico

## `Input`

| Função | Retorno | Contrato |
|---|---|---|
| `Input.GetKey(key)` | boolean | `true` enquanto a tecla mapeada está pressionada. |
| `Input.GetAxis(name)` | número | Eixos `Horizontal` e `Vertical`, derivados de D/A e W/S. Nomes diferentes retornam 0. |
| `Input.GetMouseDelta()` | dois números | Deslocamento X e Y desde a leitura anterior. |
| `Input.SetMouseCaptured(captured)` | nenhum | Captura/oculta o cursor quando verdadeiro; restaura quando falso. |

Teclas aceitas por `GetKey`: letras A–Z e dígitos 0–9 (um caractere), além de
`Space`, `Escape`, `Return`, `Tab`, `LeftShift`, `RightShift`,
`LeftControl`, `RightControl`, `UpArrow`, `DownArrow`, `LeftArrow` e
`RightArrow`. `Space` também aceita formas maiúscula/minúscula. Uma chave não
reconhecida retorna `false`.

```lua
if Input.GetKey("Space") then
    Debug.Log("Space pressionado")
end

local mouse_x, mouse_y = Input.GetMouseDelta()
```

Sem contexto GLFW ativo, a consulta de tecla retorna `false`, o delta do mouse
é `(0, 0)` e a captura não altera uma janela. A primeira leitura do mouse após
inicializar/redefinir a captura retorna delta zero.

## `Time`

| Campo | Tipo | Atualização |
|---|---|---|
| `Time.deltaTime` | número | Segundos desde a atualização anterior; inicia em 0 e é limitado a 0,1. |
| `Time.time` | número | Acumulado dos `deltaTime` entregues a este script; inicia em 0. |

`Time` é atualizado antes de chamar `update`. Portanto, dentro de `setup`, os
valores ainda estão nos padrões.

## `Debug.Log` e `print`

`Debug.Log(value)` grava uma mensagem no log Lua com o identificador da
entidade do script. A função padrão `print(...)` também está registrada pelo
engine, converte cada argumento para texto e envia uma linha ao mesmo sistema
de log.

```lua
Debug.Log("posição: " .. tostring(transform.position.x))
print("speed", 5, true)
```

O painel **Debug** interpreta sequências ANSI SGR de cor no texto da mensagem.
Por exemplo, use `\27[31m` para vermelho e `\27[0m` para voltar à cor padrão:

```lua
Debug.Log("\27[32mCarregamento concluído\27[0m")
```

São aceitas as cores ANSI padrão e brilhantes, a paleta de 256 cores (`38;5;n`)
e RGB (`38;2;r;g;b`). Os códigos de controle não aparecem no painel nem são
incluídos no texto copiado.

Erros de `setup` e `update` são registrados com o identificador da entidade.
Uma falha de script impede novas atualizações daquele script durante a vida
da instância do sistema de scripts; ela não encerra automaticamente o processo
do runtime.

### Esperar em um callback

`Time.Wait(secs)` aceita um número finito maior ou igual a zero. A espera usa
os segundos de jogo de `Time.deltaTime`. Zero cede até o próximo quadro.
Enquanto `setup` ou `update` espera, a engine continua atualizando os outros
scripts. Uma nova execução de `update` começa somente após a anterior terminar.
Use a chamada dentro desses callbacks ou de funções chamadas por eles.

```lua
function onCreate()
    Debug.Log("Abrindo a estufa")
    Time.Wait(1.5)
    Debug.Log("Porta aberta")
end
```

No editor visual, o comando **Time → Aguardar** possui o campo **Segundos**.

### Sugestões do editor

O catálogo `commons/assets/lua/completion.json` lista nomes em `root` e membros
por receptor e operador, como `Time.` e `transform:`. Em `details`, cada nome
qualificado aceita `kind`, `detail` e `description`. A tabela `components` associa o nome passado a `GetComponent`
ao receptor correspondente no catálogo. O editor lê o catálogo
ao iniciar. A descrição aparece ao deixar o ponteiro sobre a sugestão.

O editor também indexa declarações nos arquivos Lua do projeto e prioriza os
nomes locais visíveis no cursor. O valor exibido vem do texto da atribuição.
Um comentário Lua na linha anterior a uma função serve como descrição.
Cada componente de script executa em seu próprio estado Lua. Para compartilhar
valores entre componentes durante o jogo, use `Globals.Set` e `Globals.Get`.
Ao digitar `Globals.Get("...`, o editor sugere chaves literais de letras, dígitos
e sublinhados encontradas em chamadas a `Globals.Set`.
