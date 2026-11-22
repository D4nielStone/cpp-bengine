# Plano de desempenho da Bubble Engine

Comece pelo diagnóstico das **sombras** e do **segundo render do editor**.
As sombras dominaram o tempo de GPU medido. Para os piores frames, investigue
também o tempo de atualização e submissão do BGUI e a parte do intervalo de
render que os passes atuais deixam sem atribuição. Meça o culling em um escopo
próprio antes de decidir quanto trabalho dedicar a ele.

## Benchmark da captura do editor

O [JSON fornecido](https://chatgpt.com/library?file_id=libfile_bbb8da2561e48191b7b96d9343cc2432&account_id=personal)
contém 240 frames consecutivos, dos IDs 699 a 938, em uma única captura.
O export inclui uma thread de CPU instrumentada, 9.905 eventos e zero eventos
marcados como descartados. Por frame, houve 174 draws de mesh, 72.680 triângulos
submetidos e 218.040 referências a índices, com contadores constantes na janela.
O arquivo não identifica projeto, hardware, driver, resolução, modo de execução
do editor, configuração de VSync, versão do binário nem percurso da câmera.

| Medida | Média | Mediana | P95 | P99 | Mínimo | Máximo |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Frametime (ms) | 61,93 | 59,85 | 84,79 | 97,01 | 32,62 | 122,11 |
| Intervalos de render na GPU (ms) | 60,55 | 58,19 | 75,97 | 94,39 | 49,21 | 119,66 |
| Soma dos escopos raiz na CPU (ms) | 53,92 | 52,23 | 79,52 | 91,75 | 27,79 | 116,74 |

A captura corresponde a **16,15 FPS de média** em aproximadamente 14,86 s.
Dos 240 frames, 240 passaram de 16,67 ms, 239 de 33,33 ms, 205 de 50 ms,
68 de 66,67 ms e 2 de 100 ms. O frame 788 chegou a 122,11 ms e foi o único
acima do limiar de stutter de duas vezes a mediana. Em quatro blocos
consecutivos de 60 frames, as medianas foram **58,49 / 59,38 / 68,18 / 58,59 ms**.
Esse intervalo de 9,69 ms entre medianas serve de alerta contra decisões
baseadas em uma única janela.

### GPU por passe

| Passe | Frames com amostra | Mediana (ms) | P95 (ms) | P99 (ms) |
| --- | ---: | ---: | ---: | ---: |
| Sombras | 240 | **45,02** | 49,58 | 51,70 |
| Geometria e iluminação | 240 | 7,17 | 9,87 | 12,27 |
| SSAO/HBAO | 240 | 2,71 | 3,99 | 4,55 |
| Pós-processamento | 240 | 0,63 | 0,75 | 0,83 |

Por frame, a proporção entre sombras e o intervalo medido de render teve mediana
de **78,21%**. Todos os frames mostraram os quatro passes, mas o formato agrega
resultados pelo nome e não registra quantas queries foram concluídas por vista
e passe. As queries OpenGL medem intervalos no fluxo de comandos da GPU, que
podem incluir lacunas entre comandos. CPU e GPU podem trabalhar em paralelo.
Considere as duas medições separadamente e evite somar `Render` aos passes que
ele contém. [Coletor](../commons/src/profiling/profiler.cpp) · [OpenGL Timer Query](https://registry.khronos.org/OpenGL/extensions/ARB/ARB_timer_query.txt)

Os frames 788 e 864, os dois acima de 100 ms, tiveram respectivamente 119,66 e
108,09 ms nos intervalos de render da GPU, com sombras em 43,41 e 46,49 ms.
Subtraindo do intervalo medido de render a soma dos quatro passes reportados
no mesmo frame, a diferença teve **1,22 ms de mediana** e **39,34 ms de P99**.
Ela chegou a **68,35 ms** no frame 788. Essa diferença pode incluir lacunas,
trabalho fora dos passes ou resultados parciais de queries. Verifique cobertura
por vista e por passe antes de atribuir esses picos a uma fase específica.

### CPU e interface

| Escopo | Chamadas por frame com escopo | Total mediano (ms) | Próprio mediano (ms) | P95 total (ms) |
| --- | ---: | ---: | ---: | ---: |
| BGUI update and layout | 1 | 26,16 | **13,01** | 48,05 |
| BGUI render submission | 1 | 13,60 | **13,60** | 27,19 |
| Render | 2 | 22,19 | 10,52 | 34,06 |
| Shadows | 6 | 7,00 | 7,00 | 11,55 |
| Geometry and lighting | 2 | 4,43 | 4,42 | 7,42 |
| Skeleton update | 26 | 0,012 | 0,012 | 0,023 |
| Profiler panel | 1 em 65 de 240 frames | 7,89 | 7,89 | 12,14 |

As estatísticas somam as chamadas de cada escopo por frame. O tempo próprio
exclui escopos filhos instrumentados. `Render` aparece uma vez sob
`Window systems` (mediana de 11,27 ms) e outra sob `BGUI update and layout`
(10,45 ms), compatível com os caminhos de Cena e Game View no código. A
captura não tem identificadores de vista para confirmar essa atribuição na GPU.

Nos 65 frames com atualização do painel, a mediana de frametime foi **68,16 ms**.
Nos outros 175, foi **58,14 ms**. O escopo do painel é filho de
`BGUI update and layout`. A diferença é uma associação dentro da mesma
captura. Para medir o custo causal, repita o cenário com painel aberto e
fechado, mantendo a coleta ativa nos dois casos. Teste o custo da coleta
separadamente com o painel fechado e a coleta desligada.

### Reproduzir a leitura e o microbenchmark

```sh
python3 tools/benchmarks/analyze_capture.py captura.json
cmake -S . -B out/benchmarks -DCMAKE_BUILD_TYPE=Release -DBENGINE_BUILD_BENCHMARKS=ON
cmake --build out/benchmarks --target bengine_profiler_benchmark
out/benchmarks/tools/benchmarks/bengine_profiler_benchmark
```

O analisador usa mediana convencional e percentis por posto mais próximo
(`ceil(p × n)`). Todos os frametimes da captura eram positivos. Para CPU e GPU
por escopo, a amostra inclui apenas os frames com aquele valor disponível.

O microbenchmark foi recompilado com GCC 13.3, C++20, `-O3 -DNDEBUG` e
`BENGINE_PROFILING=1`, no Intel Core i3-1215U. Foram cinco execuções de 120
frames com 1.000 escopos curtos por frame. A mediana foi **220,34 ns/escopo
com coleta ativa** (208,27–271,94) e **13,63 ns/escopo com coleta inativa**
(9,76–13,87). A diferença entre medianas equivale a cerca de **0,21 ms por
1.000 escopos** nessa carga. A rodada anterior tinha registrado 253,8 e
12,4 ns/escopo respectivamente. O teste inclui o fechamento dos frames e
cobre uma thread. Escopos em uso real ainda acrescentam trabalho de GPU,
contadores de draw, snapshots do painel e possível contenção.

O runtime foi tentado com Vila Aurora e `--profile-json`, e a suíte BGUI
foi iniciada com o executável de benchmark. Ambos falharam na inicialização
do GLFW. O ambiente também não disponibilizou `/dev/dri`. Dos nove casos
do CTest relacionados ao profiler no build existente, oito passaram e o de
GPU foi pulado por falta de contexto gráfico. A captura fornecida sustenta
o diagnóstico inicial. A validação de mudanças exige capturas controladas
no desktop com os metadados abaixo.

## Pontos de perda e ordem de implementação

| Prioridade | Trabalho repetido observado | Mudança proposta e sinal de sucesso |
| --- | --- | --- |
| P1 · Sombras e grama | Cada spotlight com sombra percorre a lista completa de renderers. A luz direcional repete o percurso por câmera. Instâncias são enviadas em lotes de até 128 matrizes e têm poses reconstruídas e enviadas em cada passe que as desenha. [Sombras](../commons/src/systems/render_system.cpp#L567) · [Instâncias](../commons/src/util/mesh.cpp#L145) | Filtrar casters pelos limites do volume da luz. Dividir campos extensos em grupos espaciais para descartar blocos antes da submissão. Reutilizar matrizes estáticas entre passes. Testar atributos instanciados com buffers persistentes entre frames para shaders nativos, mantendo o contrato de uniforms dos shaders existentes. Medir casters, instâncias e triângulos submetidos por passe, além dos tempos CPU/GPU. |
| P1 · Duas vistas e uso ocioso do editor | A vista Cena usa o renderer da janela. Game View possui renderer próprio e desenha enquanto a superfície está ativa. O loop GLFW roda continuamente com `glfwSwapInterval(0)`. [Cena](../apps/editor_app.cpp#L717) · [Game View](../apps/editor/panels/game_view.cpp#L65) · [Loop GLFW](../external/cpp-bgui/backend/glfw/bgui_backend_glfw.cpp#L407) | Rotular as capturas por vista e medir Cena, Game View e ambas. Confirmar se abas inativas submetem frames. Se houver trabalho descartável, reutilizar o framebuffer até uma mudança relevante ou limitar previews secundários. Medir separadamente um limite de FPS do editor em repouso. Preservar resposta imediata a entrada, animação e shaders dependentes de tempo. |
| P1 · Painel Profiler | Nos frames que o atualizam, o painel tem 7,89 ms de tempo próprio mediano. A atualização copia o histórico sob mutex. [Profiler](../apps/editor/panels/runtime_tools_view.cpp#L80) | Medir separadamente snapshot, cálculo de métricas, layout e submissão. Se o snapshot dominar, usar resumo incremental e buscar eventos completos somente do frame selecionado. Preservar a captura completa para exportação. |
| P2 · Culling | O culling percorre duas vezes os vértices de cada modelo comum por câmera, inclusive de objetos que serão descartados. Modelos instanciados recalculam limites dos meshes e percorrem as instâncias. [Renderer](../commons/src/systems/render_system.cpp#L105) | Medir `Cull` e contar vértices visitados. Se o trecho dominar nos cenários de CPU, calcular limites locais conservadores por revisão da geometria e transformar o AABB local com a matriz mundial. Para instâncias, reutilizar limites agregados e recalculá-los ao mudar poses ou a transformação do pai no modo local. Após aquecimento, meshes estáticos devem ter zero vértices visitados para recalcular limites. |
| P2 · Materiais e assets | A disponibilidade do arquivo é consultada por modelo em cada chamada de render. A troca de programa ou material pode reaplicar uniforms de câmera e luzes, e o caminho customizado recria o wrapper do shader. O cache de localização de uniforms já existe. [Preparação](../commons/src/systems/render_system.cpp#L549) · [Geometria](../commons/src/systems/render_system.cpp#L806) · [Shader](../commons/src/loaders/shader.cpp#L269) | Separar preparação por vista e submissão nas métricas. Tirar verificações de arquivo do caminho quente com invalidação de assets no editor e resolução em load no runtime. Reduzir reaplicações de uniforms por programa e estado de sombras, preservando overrides de material, ordenação visual e recarga a quente. Medir verificações de arquivo, trocas de programa e atualizações de uniforms por frame. |
| P2 · HBAO e pós-processamento | HBAO usa uma máscara em resolução integral e seu laço testa até 128 posições de amostragem por pixel. O pós copia a cor da cena antes de cada passe. [HBAO](../commons/assets/shaders/ambient_occlusion.frag#L71) · [Pós-processamento](../commons/src/systems/render_system.cpp#L242) | Comparar efeitos isolados em 720p e 1080p. Se os passes dominarem o tempo de GPU, testar HBAO em meia resolução com reconstrução guiada pela profundidade. Usar dois alvos alternados para encadear efeitos e evitar a cópia integral por passe. Conferir contornos, resize, partículas e a combinação radial flare + god rays. |
| P2 · Hierarchy | A Hierarchy já virtualiza widgets a partir de 128 entidades, mas ainda coleta, ordena e compara a lista completa a cada 250 ms ou em eventos. Abaixo do limiar, executa a coleta a cada atualização. [Hierarchy](../apps/editor/panels/entities_view.hpp#L552) · [Snapshot da cena](../apps/editor/services/editor_api.cpp#L245) | Medir coleta de dados, montagem da árvore e atualização de linhas separadamente. Procurar picos periódicos de 250 ms. Atualizar estrutura e nomes por revisão, incluindo mudanças por Lua e MCP, se as medições mostrarem custo relevante. |
| P3 · ECS, Lua e física | `ecs::cada` varre o registro inteiro por consulta. Lua cria uma cópia das entradas de scripts por atualização, e busca de entidade por nome é linear. A física sincroniza o conjunto de corpos e chama `updateSingleAabb` duas vezes no caminho de corpos estáticos. [ECS](../commons/include/core/ecs.hpp#L113) · [Lua](../commons/src/systems/code_system.cpp#L68) · [Física](../commons/src/systems/physics_system.cpp#L133) | Separar tempo de sincronização, substeps e callbacks. Eliminar atualização redundante de AABB e medir com muitos corpos estáticos. Se a varredura dominar, indexar componentes incrementando nas operações de criação e remoção. Preservar descarte de componentes, troca de cena e busca ambígua por nome. |

## Baseline e critérios para aceitar mudanças

| Cenário | Variação controlada | Métricas para decidir |
| --- | --- | --- |
| Vila Aurora, sombras | Sombras desligadas, somente direcional, somente spots e todas. Fixar câmeras, resolução de sombra e demais luzes. | GPU por vista e por mapa direcional ou tile de spotlight. Submissões, casters e instâncias por passe. Comparar imagens usando a mesma configuração de sombras antes e depois da otimização. |
| Vila Aurora, vistas | Runtime, editor só Cena, só Game View e ambas. Fixar a área em pixels de cada vista ativa e medir prévia visível, aba oculta e editor ocioso em execuções próprias. | Renderizações por vista por frame, frametime e CPU/GPU de cada vista, BGUI e espera de apresentação. |
| Vila Aurora, custo do profiler | Compilado com profiler desativado, compilado com profiler ativo e coleta desligada, coleta ligada com painel fechado e painel aberto. | Usar um relógio externo ao coletor para medir os intervalos em todas as variantes. Com a coleta ativa, medir custo de snapshot e atualização do painel. No microbenchmark, incluir 1, 2 e 4 threads com a mesma contagem total de escopos. |
| Grama | 1.000, 10.000 e 50.000 instâncias estáticas, com um grupo único ou blocos espaciais. Repetir com câmera fixa e percurso reprodutível cruzando os limites dos blocos. | CPU de culling e preparação, GPU de sombras e geometria, matrizes enviadas, draws e densidade visível. Repetir com animação de vento para conferir o contorno. |
| Pós-processamento | 720p e 1080p. Baseline sem efeitos, HBAO isolado, radial flare isolado, god rays isolado e combinação dos dois efeitos. | GPU de cada passe e custo de cópia de framebuffer. Comparar imagem e tempo na mesma resolução. |
| Hierarchy | 100, 1.000 e 10.000 entidades. Repetir inatividade, rolagem, filtro e reparenting com a mesma sequência de entrada. | CPU de coleta, ordenação, layout e submissão, P95/P99 e latência de resposta. |
| Simulação | Escalar corpos estáticos e depois dinâmicos, mantendo a mesma carga de render. Para Lua e ECS, variar separadamente scripts ativos e tamanho do registro. | CPU por sistema, substeps, AABBs atualizados, callbacks Lua e entidades percorridas por consulta. |

1. Compilar em `Release` e registrar revisão e alterações locais, revisão do
   BGUI, CPU, GPU, driver, sistema, cena, resolução por vista, escala, perfil de
   energia, FPS/VSync e estado do profiler. Usar a Intel UHD como alvo inicial.
   Alternar a ordem baseline/candidato em pelo menos três pares de execuções
   por cenário. Manter constantes as demais configurações.
2. Descartar pelo menos 120 frames de aquecimento e esperar a conclusão do
   carregamento. Coletar pelo menos 600 frames úteis por repetição em blocos
   de até 240, com IDs sem sobreposição; para P99, preferir 1.200. O export
   atual guarda apenas os 240 frames mais recentes. Para o runtime, usar um
   modo de coleta contínua antes de automatizar a série longa, ou três janelas
   independentes e declaradas de 200+ frames cada. Agendar screenshots fora
   das amostras cronometradas.
3. Reportar estatísticas por repetição e a dispersão entre elas. Registrar
   mediana, P95/P99, tempos de CPU e GPU, espera de apresentação, contas de
   draws/triângulos e uso de CPU em repouso. Instrumentar contagem de queries
   esperadas, concluídas e puladas, por vista e passe, antes de usar os deltas
   de GPU para aceitar mudanças. Marcar amostras incompletas e reportar a
   cobertura por passe junto de cada percentil.
4. Usar **16,67 ms** como orçamento de referência para 60 FPS. Como meta inicial,
   exigir ganho de pelo menos **15% na mediana do trecho atacado** e limitar a
   **5% a piora do P95/P99** nos outros cenários, desde que esses deltas excedam
   a variação entre repetições. Ajustar o limiar após estabelecer uma baseline.
   Quando houver limite de FPS, comparar o tempo ativo e uso de CPU além do
   frametime. Usar `tools/benchmarks/run.py` para cenários BGUI já cobertos.
5. Validar em cada etapa com `scripts/build.sh <build-dir> --test` e regressões
   da mudança. Para sombras e culling, cobrir edição de mesh, escala não uniforme,
   reparenting, mudança de instâncias por Lua, rigs e vento perto das bordas
   de câmera ou sombra. Para o preview, verificar troca de aba, resize,
   Play/Stop, animação e shaders que usam tempo. Comparar imagens de referência
   nas alterações que afetam visibilidade.
