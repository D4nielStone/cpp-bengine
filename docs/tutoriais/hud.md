# Centralizar um título na HUD

![Três posições de um título ancorado dentro do viewport](../screenshots/hud-anchors.png)

1. Selecione a câmera do jogo e escolha **HUD** em **Adicionar componente**.
2. Na seção **HUD**, escolha **text** em **Adicionar elemento**. O seletor de elementos também permite recuperar widgets ocultos ou sobrepostos. Para criar um irmão na raiz, volte à primeira opção do seletor antes de adicionar.
3. Na seção do texto, escreva o título, confirme com Enter e ajuste largura e altura. Ative posicionamento livre. Escolha **Center** nos dois eixos e deixe X e Y em zero. O centro acompanha o redimensionamento do viewport. O alinhamento do conteúdo controla o texto dentro da caixa.
4. Use **Escolher fonte do sistema**. O editor importa o arquivo para o projeto. Para uma imagem, crie um elemento **image** e indique o caminho da textura. O controle de remoção da seção do widget remove sua subárvore. Desfazer recupera os elementos.

```lua
function setup()
    local hud = gameObject:AddHUD()
    local title = hud:Find("title") or hud:Add("text", "Estufa")
    title.id = "title"
    title.width, title.height = 240, 52
    title.anchorX, title.anchorY = 1, 1
    title.position = Vector3(0, 0, 0)
    title.alignment = 1
end
```

Use 0 para início, 1 para centro e 2 para fim em cada eixo. Para prender um aviso ao canto inferior direito, use 2 nos dois eixos e um deslocamento negativo para a margem. [Referência da HUD](../HUD.md)
