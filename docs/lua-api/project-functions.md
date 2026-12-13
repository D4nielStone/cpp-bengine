# Funções Lua compartilhadas do projeto

Crie arquivos `.bfunc` em `<projeto>/funcs/` pelo menu Files → **Nova função
global...** ou adicione-os nessa pasta. Cada arquivo é carregado em todos os
scripts Lua do projeto; declare funções globais com `function nome(...)`.
Arquivos em subpastas também são carregados. A ordem é determinística pelo
caminho relativo.

O runtime detecta criação, edição, renomeação e remoção enquanto o jogo está
rodando. A atualização ocorre sem reiniciar Play; uma versão inválida mantém a
última versão válida carregada e informa o erro no log Lua. Nomes globais de
função duplicados entre arquivos `.bfunc`, ou em conflito com outro global,
impedem a inicialização do script e indicam os arquivos envolvidos. Cada projeto
tem sua própria lista de funções.

O editor abre `.bfunc` com syntax highlighting e sugere funções e assinaturas
encontradas nos arquivos do projeto. As sugestões refletem arquivos abertos e
alterações externas durante a edição.

## Exemplo: fade entre cenas

Copie [fade_to_scene.bfunc](examples/fade_to_scene.bfunc) para
`<projeto>/funcs/`. Associe um script a um objeto controlador dedicado com
HUD; ele não precisa ser a câmera. Marque-o persistente e tente o fade-in no
`setup()`:

```lua
function onCreate()
    SceneManager.DontDestroyOnLoad(gameObject)
    fade_from_black(0.6) -- sem overlay, não faz nada (por exemplo, no primeiro boot)
end
```

Chame `fade_to_scene("assets/levels/arena.scene", 0.6)` no controlador para
escurecer e enfileirar a troca. O objeto persistente mantém seu `column` preto
na cena de destino; o `setup()` executado após a troca reutiliza esse widget,
anima o fade-in e o destrói ao terminar. Diferente do pós-processamento da
câmera, o overlay HUD também cobre a interface. O widget ocupa 10000 × 10000
unidades de layout, centralizado no viewport, na camada HUD 10000.

Os helpers usam `coroutine.yield(0)` para continuar entre frames. Se o
carregamento falhar, `fade_to_scene` restaura a imagem e remove o overlay.
