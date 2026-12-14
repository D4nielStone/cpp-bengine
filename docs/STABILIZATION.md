# Estabilização e validação

Este documento é um guia operacional, não um histórico automático de commits
nem um relatório de testes executados em cada máquina.

## Build e testes

Linux:

```sh
./scripts/build.sh
./scripts/build.sh /tmp/cpp-bengine-build --test
```

Windows:

```powershell
.\scripts\build.ps1
.\scripts\build.ps1 -RunTests
```

No Windows, `build.ps1 -RunTests` executa a suíte CTest completa, incluindo
`MenuBarTests` e `ImageTests` da BGUI. As exclusões desses testes foram
removidas na versão 0.1.3.

Para validar um alvo focado em um build CMake já configurado:

```sh
cmake --build out/build/Debug --target editor_app
ctest --test-dir out/build/Debug --output-on-failure
```

Use `ctest -R <expressão>` para selecionar casos específicos. Informe o comando
exato e o resultado observado; não descreva compilação como teste, nem declare
sucesso para uma execução que não terminou.

## Checklist de mudanças

- Reproduza a falha e identifique os módulos e formatos envolvidos.
- Faça a menor correção completa, sem remover trabalho local não relacionado.
- Adicione regressão para comportamento e para persistência quando aplicável.
- Valide build dos alvos afetados e testes relevantes.
- Revise warnings, recursos GPU e estado de projetos após falhas.
- Atualize a documentação e declare o que ficou sem validação.

### Formas adicionais no pipeline de desenho do BGUI

- `draw_list` agora gera arcos abertos/setoriais, retângulos arredondados,
  retângulos com gradiente por vértice, contornos de polígonos e preenchimento
  triangulado de polígonos simples côncavos. O recorte interpola cores de
  gradiente nas novas arestas.
- `draw_data::add_image` enfileira imagens texturizadas na ordem atual da
  geometria e captura recorte, UVs e posição de desenho. O material é emprestado
  e deve continuar vivo até a renderização.
- Validação: `cmake --build build-native-decoration --target all_tests -j2`
  compilou; `ctest --test-dir build-native-decoration -R '^DrawTests$'
  --output-on-failure` passou (1/1). A API de imagem foi verificada quanto à
  ordem/UVs via teste headless; validação visual em OpenGL/Vulkan permanece
  pendente.

### Transições visuais simplificadas no BGUI

- Elementos podem configurar `set_transition(duration, easing)` para interpolar
  mudanças de cor de fundo, borda e texto, além de raio e espessura da borda.
  Isso permite transições de estado normais/hover/pressed no estilo CSS, sem
  keyframes; layout, fonte e visibilidade mudam imediatamente.
- A atualização ocorre no ciclo normal da BGUI e invalida o cache de desenho
  enquanto a transição está ativa.
- Validação: `cmake --build build-native-decoration --target all_tests -j2`
  compilou; `ctest --test-dir build-native-decoration -R '^StyleTests$'
  --output-on-failure` passou (1/1), incluindo a regressão de transição
  linear para hover e conclusão no valor final. `DrawTests` também passou;
  os 200 testes headless executaram, com 198 aprovados e duas falhas existentes
  (`AuditTest.DefaultTextWrapUsesAvailableParentWidth` e
  `GridTest.WrapsAndReflowsInsideScrollableParent`). Validação visual
  interativa continua pendente.

### Procedural terrain chunks and Survival template

- Procedural chunks now use deterministic world-coordinate sampling, bounded
  load/unload radii, cached generation and chunk-local vegetation positions.
- The render loop rebuilds a combined triangle mesh from the resident chunks;
  the Survival template no longer uses cube instances for terrain.
- `procedural_terrain_streamer` was added for testable streaming behavior, and
  the terrain component can preserve streaming settings through project
  serialization.
- The editor and MCP can create a `survival` project containing a first-person
  survivor, procedural terrain script and portable project assets.
- Validation: `commons_tests` and `editor_persistence_tests` build successfully.
  CTest passed 11 terrain/foliage tests and 8 project creation regression tests.

### Project-wide Lua functions from `.bfunc` files (2026-12-11)

- Runtime scripts now load project functions recursively from `funcs/`, with
  project isolation, explicit duplicate diagnostics, hot reload/removal, and
  packed-resource support. The editor recognizes `.bfunc` files and refreshes
  function signatures for completions.
- BGUI resource providers gained optional directory listing; embedded archives
  provide it so packaged projects use the same discovery path as loose files.
- The fade-between-scenes example is documented in
  `docs/lua-api/project-functions.md`.
- Validation: the clean-build executables `lua_api_tests` (47/47),
  `editor_script_tests` (14/14), `lua_completion_tests` (25/25) and
  `executable_archive_tests` (12/12) passed. `runtime_app` built successfully.
  The integrated `./scripts/build.sh /tmp/cpp-bengine-bfunc-validation --test`
  did not complete: `scene_asset_loader_tests` failed to find
  `editor_features.hpp`. The BGUI `all_tests` executable ran 196 tests; 193
  passed and `DrawDataTest.RootStyleChangesInvalidateCachedOutput`,
  `GridTest.WrapsAndReflowsInsideScrollableParent` and
  `DockTest.TabWidthsReserveEachTabsMinimumWidth` failed. Editor application
  build and interactive fade/rendering validation remain unverified.

### BGUI resource listing and visual transitions (2026-12-13)

- A build exposed that the checked-out BGUI revision did not declare
  `resource_files::list` or `element::set_transition`, although the runtime,
  project-function loader, project manager and regression tests depend on them.
- Restored recursive local resource enumeration and an optional mounted-provider
  listing callback. Embedded listing rejects paths outside the package root.
- Added eased BGUI visual transitions for background, border, text, radius and
  border width; project-manager cards use this API for hover feedback.
- Organized the startup project manager into dockable Recent Projects,
  Templates and Project Settings panels. Recent projects use a scrollable panel
  with preview cards; template selection, project setup and footer actions
  remain available.
- Template-card transitions are shorter, and their visual contents pass clicks
  through to the full card target. Existing-project opening is in the header;
  the editor menu bar is hidden while the manager is open and restored on return.
- Regression coverage includes style interpolation, loose `.bfunc` discovery
  and embedded archive listing.
- Earlier validation, before the dock-panel adjustment: `cmake --build out
  --target editor_app -j2` and
  `cmake --build out --target all_tests executable_archive_tests -j2` passed.
  `ctest --test-dir out -R '^(StyleTests|ExecutableArchiveTest\..*)$'
  --output-on-failure` passed (13/13), as did
  `out/tests/editor_menu_tests --gtest_filter='EditorProjectTransition.*'`
  (1/1). BGUI API syntax checking, a local/embedded resource-list smoke test and
  `git diff --check` passed. Manual 1200x600 checks on that layout confirmed
  clicking the blank area of a template card selects it, Open Project opens its
  dialog, and the editor menu bar disappears/reappears across manager entry and
  return.
- The dock-panel adjustment is currently blocked from build validation:
  `cmake --build out --target editor_app -j2` fails while compiling the
  unmodified BGUI submodule because `core/include/elem/element.hpp:294`
  declares `commit_geometry()` with duplicate `virtual`. The BGUI worktree is
  clean, and the updated layout has not had interactive display validation.

### HUD text renaming (2026-12-11)

- The HUD text/button Title field used BGUI multiline input. In that mode,
  Enter inserts a newline and never dispatches `m_enter_func`, so changing the
  title could not be committed by Enter.
- The Inspector now uses the standard input mode for HUD Title fields; Enter
  commits the text and records one undo/redo edit. Existing serialized titles
  remain compatible.
- An editor interaction regression covers renaming and undo. Remaining
  validation: keyboard/build/CTest execution and visual layout verification.

### BGUI idle layout/style overhead (2026-12-11)

- Layout styles were recomputed every frame by `layout::cascade_style()`,
  including deep editor trees that had no style changes. The cost appeared
  inside the aggregate "BGUI update and layout" profiler bucket.
- Layout style computation now runs only when a layout is dirty or a theme
  invalidation marks it dirty. Clean layouts still recurse to find dirty child
  layouts and elements, preserving input and layout invalidation behavior.
- Remaining validation: integrated build/CTest and interactive frame-time
  comparison. A manual average below 13 ms and no layout invalidation
  regressions are still needed to confirm the improvement.

### BGUI idle layout/style traversal (2026-12-13)

- Follow-up investigation showed clean frames still traversed every nested
  layout in `cascade_style()` just to discover there were no dirty descendants.
- Layouts now propagate a style-subtree dirty bit to ancestors. Clean cascades
  return immediately; dirty cascades visit only branches containing invalid
  styles. Geometry commit likewise skips clean branches and elements.
- Regression coverage checks clean cascade/geometry fast paths and selective
  invalidation. Build and CTest results are pending; interactive frame-time
  comparison remains unverified.

### Clipboard shortcuts in every input mode (2026-12-11)

- Ctrl+C and Ctrl+V were handled only by multiline input boxes, so single-line
  text and numeric fields could not use the clipboard despite having selection
  support.
- Copy, cut and paste now work in every input mode. Numeric paste applies the
  same character validation as typed numeric input.
- Regression coverage exercises Ctrl+C and Ctrl+V in standard, numeric and
  multiline input boxes.
- Validation: `cmake --build /tmp/cpp-bgui-opengl-validation --target all_tests
  -j2` succeeded; `ctest --test-dir /tmp/cpp-bgui-opengl-validation -R
  '^InputAreaTests$' --output-on-failure` passed (1/1 test). Interactive
  clipboard verification on desktop backends remains untested.

### Lua diagnostics and Debug history (2026-12-11)

- Lua log records now keep a compatibility string list and a structured entry
  list containing timestamp, source and an optional parsed source line.
- The Debug panel renders one horizontal row per entry and provides copy-all
  and per-entry clipboard actions; the output area uses a dark surface.
- Existing binary log transport and `script_log::lines()` remain compatible.
- Validation: Lua API and editor document regressions cover bounded history,
  clearing, transport, row rendering and the copy-all action.
- Remaining manual validation: display wrapping, clipboard behavior on every
  desktop backend, and runtime source-line highlighting in the script editor.

### Exemplos GLFW/OpenGL e GLFW/Vulkan da BGUI

- Os presets são registrados independentemente em
  `external/cpp-bgui/examples/CMakeLists.txt`; com GLFW e ambos os backends
  gráficos habilitados, são gerados `example_glfw_gl3` e `example_glfw_vulkan`.
- O exemplo Vulkan cria a janela sem contexto OpenGL e inicializa a superfície
  e a swapchain pelo backend Vulkan. Ambos os exemplos carregam fontes antes de
  `on_update()` e oferecem escala ajustável pelo menu `Scale`.
- O showcase Vulkan agora inclui os widgets e interações do exemplo OpenGL:
  checkbox, combo box, controles de progresso, color picker, field, editor Lua
  com syntax highlighting, vector field, details, modal e janela flutuante, além
  dos menus de layout, tema e escala. `preview-vulkan.png` registra a interface.
- O shader Vulkan diferencia texturas RGBA de máscaras de um canal usadas pelo
  texto; o color picker e outros widgets texturizados mantêm suas cores.
- O README da BGUI documenta a configuração Vulkan, o loop de renderização, a
  galeria e a política de quebra de linha. `preview.png` continua mostrando o
  showcase OpenGL.
- Textos não quebram linha por padrão; `set_wrap(true)` ativa reflow para
  conteúdo dinâmico. Expressões regex incompatíveis com `std::regex` são
  registradas e ignoradas, sem impedir o carregamento das regras restantes.
- A escala padrão da biblioteca permanece em `1.0`; os exemplos iniciam em 75%
  para caberem melhor em displays comuns.
- Validação executada: `cmake --build /tmp/cpp-bgui-opengl-validation -j2`,
  `ctest --test-dir /tmp/cpp-bgui-opengl-validation --output-on-failure`
  (21/21 suites passaram), `cmake --build /tmp/cpp-bgui-vulkan-validation -j2`
  e `ctest --test-dir /tmp/cpp-bgui-vulkan-validation --output-on-failure`
  (20/20 passaram). Os exemplos foram fechados normalmente sob Valgrind; ambos
  reportaram zero bytes definitely/indirectly/possibly lost e zero erros de
  memória. O Vulkan emitiu avisos de `close(-1)` do driver/runtime, sem falhas
  de Memcheck.

## Áreas que pedem validação manual

Renderização e interação dependem de contexto OpenGL, drivers, display, DPI e
entrada nativa. Exportação depende do alvo, bibliotecas e recursos empacotados.
Os testes que pulam por falta de display não contam como confirmação gráfica.

Para uma avaliação de critérios mais ampla, veja
[STABILITY_ASSESSMENT.md](./STABILITY_ASSESSMENT.md).

### Editor workflow and viewport follow-up (2026-11-02)

- The model toolbar's distance input was inheriting a 100-pixel layout minimum;
  explicit bounds and pixel sizing now keep it inside the toolbar. Mode and tool
  buttons have explicit dimensions and spacing. A layout regression checks the
  distance field and adjacent action.
- Camera atmosphere, horizon, fog and directional-light RGB controls reuse the
  existing color picker with undo/redo. The editor camera is also inspectable
  when no scene entity is selected.
- `.editor-workflow.json` adds atomic session storage for workspace/model modes,
  orbital view, selection, inspector section expansion, collider visibility,
  extrusion distance and editor camera configuration/transform. Existing project
  and interface formats remain unchanged. Workspace saving precedes project
  replacement; malformed workflow JSON reports an error.
- `O` toggles normal/orbital navigation over the scene, respecting text focus and
  modal input. Losing the selected orbital target releases its retained pivot.
- Game remains available during playback and respects an explicitly closed panel.
  The runtime publishes transient transform/camera snapshots at up to 30 Hz;
  the editor consumes changed snapshots and restores pre-play values on stop.
  Save, project replacement and exit stop playback before persisting the scene.
  Preview files are removed with the runtime snapshot. Runtime-only entity
  creation/removal, material changes and HUD are not mirrored by this protocol.
- Files actions open from a left click on the file area's background. Existing
  per-file operations reuse the same lifetime-safe popup. Braces also correct a
  dangling `else` introduced by model filtering that omitted folders from the grid.
- BGUI button labels render `...` inside the available width without changing
  their original text; truncation preserves UTF-8 boundaries and expansion
  restores the full label. This required focused changes in the BGUI submodule.
- Validation: 398 CTest cases passed with `BENGINE_RUNTIME_SMOKE=1`, including
  OpenGL rendering, FPP start/pause/resume/stop/restart, preview publication and
  cleanup, workflow round trips, file context actions, model toolbar sizing,
  color undo/redo and label truncation. Interactive appearance and keyboard feel
  still require human review; Windows execution was not exercised on this host.

### Model panel selection and corner square (2026-11-02)

- Root cause: `model_editor_view::update()` had no per-frame caller in the running
  editor. The model surface now drives its panel update through BGUI's existing
  UI lifecycle. Selecting another scene entity loads its model without requiring
  a manual panel update or a separate file selection.
- The panel now has object/source identification, selection modes, a large preview
  and a tools sidebar. Geometry comes from the selected renderer's CPU meshes;
  source polygons are retained only when their vertices and indices match the
  live model. Models without an asset file are supported and can be saved into
  the project's `models` folder without overwriting an existing generated file.
  Saving preserves the selected model's material and instance settings.
- The corner square has a separate cause from the old distance-field layout:
  `ui_scale_system` and `undo_redo_shortcuts_system` inherited the default element
  renderer. Both keyboard-only controllers now emit no draw requirements, even
  if their visual style is marked visible. Keyboard behavior is unchanged.
- Regression coverage checks UI-frame selection changes, in-memory geometry,
  save/reload, component removal, sidebar bounds and both controllers' empty
  draw queues. Manual visual review and Windows execution remain unverified.

### Model transform gizmo (2026-11-03)

- The model preview reuses `editor::transform_gizmo` with an orthographic matrix
  matching its CPU projection. G/R/S manipulate the whole model or selected
  faces/vertices/edges around their centroid. Preview framing remains stable
  during editing, with an explicit frame-model action.
- Picking defers to the gizmo's axis hit test so a transform drag does not also
  change the geometry selection. Input respects modal windows and text fields;
  deleting or switching the source resets the retained gizmo target.
- Saving updates the selected renderer's CPU geometry in place and invalidates
  loaded mesh buffers for their next draw. This preserves materials, instances
  and shader state and avoids loading GPU resources merely to save model data.
- Validation completed: editor/runtime and test targets built successfully;
  `BENGINE_RUNTIME_SMOKE=1 ctest --test-dir out/build/Debug --output-on-failure -j 2`
  passed all 401 tests. This includes an actual projected-X gizmo drag followed
  by save/reload, checking that mesh geometry changes while the scene entity's
  transform stays unchanged. Full interactive visual review remains manual.

### Constant-size gizmo, model navigation and mesh materials (2026-11-03)

- Removed world-unit size clamps that changed gizmo size at extreme zoom. Axis
  endpoints now use a fixed screen length; rotation radii converge without
  world-unit clamps. Invisible axes no longer emit a line to the default screen
  origin. Regression coverage measures the gizmo at zoom factors 1e-6, 1 and 1e6.
- Model navigation reuses `camera_movement_system` with a private preview camera
  and right-button navigation. Normal view looks around from the current eye;
  orbital view moves around the model pivot. The O shortcut and button switch
  modes; workflow persistence stores the model camera mode independently of Scene.
- `Malhas` has one collapsible section per mesh. A shared material editor now
  supplies both Inspector and model controls, with PBR factors, texture maps,
  UV controls, texture previews, drop targets and undo/redo. Bindings validate the
  renderer's identity and lifetime before applying changes or history actions.
- CPU preview projects geometry with the preview camera, clips offscreen wire
  edges and samples the albedo map with perspective-correct UVs. Full PBR lighting
  remains in the engine renderer. Materials are saved with the project, whereas
  `.bmodel` continues to preserve its geometry-only format.
- Validation completed: build succeeded and all 403 CTest tests passed with
  `BENGINE_RUNTIME_SMOKE=1`. New checks cover extreme zoom and near-camera depth
  axes, independent per-mesh material/texture edits with undo, persisted model
  navigation mode, orbital eye movement and normal-view rotation in place.
  Inspector material regressions and the existing rendering/runtime tests also
  passed. Manual visual inspection and Windows execution remain unverified.

### v0.1.3 Windows release validation (2026-11-03)

- Retrieved failing Windows job 125448328382: removed demo fixtures caused missing
  files; Bullet shapes built without RTTI caused dynamic_cast access violations.
  Pending template fixtures and the directly retained convex hull pointer address
  these failures without changing public interfaces.
- BGUI popup measurement ignored wrap-content child minimum constraints (32px
  child in 31px popup). Clamp measured content to the same limits used to arrange
  children; add a platform-independent minimum-size regression.
- WIC maps the unprofiled CMYK red fixture to RGB (228, 50, 43); libjpeg uses
  the direct CMYK conversion. Assert the Windows conversion explicitly while
  preserving strict RGB/grayscale/progressive checks and opaque RGBA checks.
- Remove Windows test exclusions. Local Debug build and all 403 CTest entries
  passed before the final BGUI measurement regression and version bump; final
  local and native Windows results are recorded in the release validation.
- Native Windows CI 41604412601 passed MenuBarTests, ImageTests, collider and
  template regressions; its only failure was the new LinearTest being registered
  with TEST instead of the suite's existing TEST_F. Corrected that fixture use;
  local LinearTests, MenuBarTests and ImageTests all passed afterward.
- Include subsequent pending `.bmat` material persistence, GPU model preview,
  dependency import/export changes and their regression coverage in v0.1.3.
- Release workflow 41611609144 built/tested/packaged Linux successfully but MSVC
  rejected new preview locals named `near` and `far` (Windows macros). Rename
  them to `near_clip` and `far_clip`; no behavior or interface changes.
- Full updated local Debug suite passed all 410 CTest entries with runtime smoke.

## Entrada, layouts e backends da BGUI

### Estilos visuais declarativos do editor

- Os estilos visuais de widgets do editor que antes eram atribuídos inline
  agora usam regras por classe em `commons/assets/themes/editor-visual.cfg`.
  Estados transitórios usam classes semânticas, mantendo as atualizações de
  seleção, execução e visibilidade fora de atribuições visuais inline.
- O conversor de temas da BGUI aceita `visual.shadow` como
  `offset_x, offset_y, blur, spread, tint_r, tint_g, tint_b, tint_a,
  above_siblings`. Uma regressão headless verifica todos os campos.
- A validação de compilação e testes ainda será executada; aparência em contexto
  OpenGL, drivers, escala e interação continua exigindo revisão manual.

| Falha | Correção e cobertura |
| --- | --- |
| Um widget removido em `on_clicked()` causava acesso inválido em `on_pressed()`. | O despacho verifica se a captura foi cancelada antes de chamar o próximo callback. `AuditTests` reproduziu o crash antes da correção. |
| Contagens negativas ou enormes em arquivos de layout provocavam exceção. | O leitor rejeita contagens negativas e só aloca para registros lidos. Os formatos atual e legado continuam sendo aplicados depois que a leitura termina. `AuditTests` cobre arquivos malformados e `DockTests` cobre a restauração de layouts válidos. |
| Um pressionamento seguido de soltura entre quadros desaparecia da interface. | A BGUI despacha as transições do botão esquerdo na ordem recebida e usa a posição de cada evento. `GL3Tests` cobre dois cliques entre quadros e `ComboBoxTests` cobre o fechamento do menu por um clique rápido fora dele. |
| O teste de entrada ignorava a primeira interação em um layout com apenas `overlay`. A geometria da camada de base aparecia sobre retângulos da camada superior. | A entrada percorre as camadas existentes de trás para frente. O renderizador combina retângulos e primitivas na ordem dos widgets, inclusive quando os comandos vêm do cache. A geometria global dos gizmos continua sobre a interface. Cobertura em `AuditTests` e `GL3Tests`. |
| Filtrar `visual.visible=false` no hit-testing impedia a interação com alvos intencionalmente invisíveis, como alças de resize, divisores do dock e a superfície de edição HUD. | A visibilidade controla apenas o desenho. Hit-testing continua respeitando `set_enable` e `receives_input`, sem filtrar widgets por estilo visual. `AuditTests.InvisibleInteractiveWidgetStillReceivesInput` e `AuditTests.InvisibleLayoutDoesNotBlockVisibleChildInput` cobrem os contratos. |
| A inicialização sem contexto seguia chamando OpenGL, o desenho alterava o estado do chamador e a janela desconectada ainda encaminhava caracteres. | O backend encerra a inicialização se faltar contexto, restaura o estado alterado pelo desenho e devolve à janela GLFW os callbacks anteriores. `GL3Tests` cobre os três cenários. |
| Os círculos dos traffic lights usavam uma aproximação fixa de 32 segmentos, deixando arestas visivelmente mais facetadas em tamanhos maiores. | O `traffic_light` agora ajusta a resolução do polígono pelo diâmetro escalado, com limites entre 64 e 128 segmentos. `ElementTests.TrafficLightCircleUsesSmoothPolygonResolution` verifica a resolução em escala 1. A aparência final em diferentes drivers, escalas e displays ainda exige revisão visual. |
| Mudar a escala global ampliava o texto, mas mantinha o atlas FreeType na resolução original; a fonte default podia mudar para a fonte detectada pelo sistema nas novas resoluções. | A BGUI agora solicita variantes de atlas na resolução proporcional à escala e mantém o atlas existente como fallback enquanto a variante é carregada em segundo plano. O desenho normaliza métricas pela resolução do atlas para preservar o tamanho visual esperado, e a fonte default escolhida na resolução base é mantida nas variantes. `AuditTests.GlobalScaleLoadsFontAtlasAtMatchingResolution` cobre 96 px em escala 1,5; `AuditTests.ExplicitDefaultFontSelectionSurvivesScaleChange` verifica a permanência da fonte selecionada. |

Validação da correção de interação: `cmake --build out --target all_tests -j2`
passou, e os dois testes de visibilidade passaram. `ctest --test-dir out -R
'^AuditTests$' --output-on-failure` passou 17/18; o caso restante,
`ChangingOneTextDoesNotMeasureCleanSiblings`, falha na medição de texto e não
envolve o hit-testing. Validação de toque em dispositivo físico não foi feita.

Nesta alteração, `cmake --build out --target all_tests -j2` e
`ctest --test-dir out -R '^AuditTests$' --output-on-failure` passaram. A execução
`ctest --test-dir out -I 1,20 --output-on-failure` passou 12 das 20 entradas
BGUI; as falhas restantes foram em Element, MenuBar, InputArea, ValueControl,
ContextMenu, Image, Linear e Icon, com diferenças em expectativas de escala e
um padrão regex lookbehind não suportado. O build `editor_app` não terminou:
`bundle_game_libraries.cmake:8` reportou `file unknown error` ao preparar o
template nativo; `commons`, `runtime_app` e `editor_services` compilaram antes
desse erro.

Os testes de backend exigem um contexto OpenGL. Quando o GLFW não consegue
criá-lo, os casos que dependem de janela são pulados. A validação automatizada
em Linux não cobre interação manual no editor nem a execução nativa em Windows.

Na validação local, `ctest --test-dir out -I 1,20 --output-on-failure`
passou as 20 entradas da BGUI, incluindo os seis casos de OpenGL/GLFW com
contexto ativo. Outros 88 casos selecionados do editor passaram, cobrindo
documentos, interação, overlays, renderização e gizmos.

### Encerramento do editor

O Memcheck detectou leituras de memória liberada ao fechar uma cópia de um
projeto. O destrutor de um combo box tentava remover seu menu flutuante
enquanto o layout raiz destruía a coleção de camadas. Na reprodução sem
Valgrind, o processo continuou consumindo CPU após salvar a sessão e a prévia.

O layout agora separa a coleção antes de destruir os widgets. Assim, os
destrutores que consultam o layout encontram uma coleção vazia e válida.
`ComboBoxTest.DestroysOpenPopupWithRootLayout` cobre o caso com um menu aberto.
O caso passou no Memcheck sem erros nem vazamentos. Os 63 casos selecionados
de BGUI, interação e menus do editor passaram no CTest em Linux. O executável
recompilado também fechou a cópia do projeto com código 0 e, sob Memcheck,
zero erros e zero bytes perdidos. O fechamento em Windows e com o jogo em
execução permanece sem validação neste teste.

### Batching e instancing da interface

O backend OpenGL agrupava quadrados consecutivos com materiais idênticos e
expandia cada quadrado para seis vértices na CPU. Agora um buffer fixo define
os cantos e cada instância fornece posição, tamanho, UVs e estilo. Retângulos
sem textura do shader padrão podem compartilhar uma chamada mesmo com cores
e bordas diferentes. Imagens e glifos compartilham chamadas quando o material
e a textura são compatíveis. O lote termina quando muda o recorte ou quando
há geometria de widget entre os quadrados. O caminho de vértices continua
disponível para comandos legados e quando faltam as funções de instancing.

Os testes novos registram as chamadas instanciadas e verificam pixels para
sobreposição translúcida, bordas, recorte, ordem em relação a primitivas,
coordenadas de textura e compatibilidade com comandos legados. O editor e
o runtime compilaram em Linux. As 20 entradas CTest da BGUI passaram com
Mesa limitado a OpenGL 3.3, incluindo os nove casos de `GL3Tests` executados
sem pulos. Também passaram os 29 casos selecionados de renderização e overlays
do editor. O escopo é o backend OpenGL. Medições de tempo por quadro e
validação nativa em Windows permanecem pendentes.

#### UBOs no backend OpenGL

A projeção e os parâmetros compartilhados por lote eram enviados por
uniformes individuais. Agora os shaders usam blocos `std140`. A projeção
é vinculada uma vez por renderização e os buffers de projeção e material
só recebem novos dados quando o conteúdo muda. Os atributos por instância
continuam no buffer de instâncias. O sampler permanece separado, como exige
o GLSL 3.30.

A renderização restaura a ligação genérica de UBO e os buffers e intervalos
que o chamador vinculou aos dois índices usados pela BGUI. Os testes cobrem
essa restauração, a projeção após redimensionamento, as cores de glifos e
a recriação dos buffers ao reabrir o contexto OpenGL.

O editor e o runtime foram recompilados em Linux. Passaram as 20 entradas
CTest da BGUI com Mesa limitado a OpenGL 3.3, incluindo os 10 casos de
`GL3Tests`, e os 31 casos selecionados de renderização, overlays e ciclo de
vida de janela. O tempo de quadro e a execução nativa em Windows não foram
medidos.

### Fachada BGUI para painéis personalizados

A construção de painéis exigia configurar manualmente janela, corpo, rolagem
e grupos de controles. A inspeção de `editor_panel`, `window`, `dock` e
`layout` confirmou que esses recursos já existem na árvore retida; a nova
`bgui::panel_facade` apenas os compõe, sem um segundo gerenciador de painéis.
`bgui::panel_content` oferece linhas, colunas, rótulos, ações, campos e
checkboxes, além de `add<T>()` e acesso aos widgets nativos.

A API existente permanece disponível. O BGUI mantém a propriedade dos widgets;
as fachadas são referências temporárias e não removem conteúdo ao sair do
escopo. Estado de projeto/ECS, validação de valores, histórico e comandos
continuam nos serviços e painéis do editor. Os guias documentam a invalidação
das referências quando a janela/layout é removida e a construção única do
conteúdo, evitando duplicação por frame. Os `AGENTS.md` da engine e do BGUI
foram atualizados para orientar novas extensões e preservar mudanças locais.

Foram adicionados quatro testes `PanelFacadeTest` para registro no dock,
conteúdo fora do cabeçalho, composição/extensão com widgets nativos, callbacks
(incluindo a fila de ações), redimensionamento e permanência dos widgets após
a destruição do builder. A configuração limpa standalone com OpenGL, GLFW e
FreeType desativados compilou `all_tests`, e `PanelFacadeTests` passou. Nessa
configuração, a suíte completa passou 19 das 20 entradas CTest; falhou
`DockTest.TabIndicatorAndSeparatorUseScaledDimensions`, com altura zero da aba
sem fontes. Esse teste não foi alterado por este trabalho.

Na configuração integrada Linux com FreeType, `all_tests`, `editor_app` e
`runtime_app` compilaram, sem avisos nos logs dessa compilação. Passaram as 20
entradas CTest da BGUI selecionadas por
`ctest --test-dir out/external/cpp-bgui -E '^GL3Tests$' --output-on-failure`,
incluindo os quatro novos casos e `DockTests`. Não foram executados os testes
de contexto OpenGL, a suíte completa da engine, interação manual ou validação
nativa em Windows nesta alteração.

### Custo de painéis densos

As capturas do Profiler identificaram custo recorrente ao formatar a linha do
tempo: a profundidade de cada evento era calculada procurando seu pai em toda a
lista, e até 100 linhas eram atualizadas em cada refresh do painel. O painel
agora resolve profundidades em uma passagem, limita a linha do tempo visível a
40 eventos e reutiliza o texto enquanto o frame selecionado e o filtro não
mudarem. A captura e a exportação mantêm todos os eventos.

A inspeção do navegador de arquivos encontrou a mesma pressão estrutural na
árvore de pastas: diretórios abaixo de nós recolhidos eram enumerados e
instanciados recursivamente. Agora somente os diretórios expandidos criam seus
descendentes; expandir/recolher marca a árvore para atualização, preservando a
expansão e as ações existentes.

O build
`cmake --build out --target all_tests editor_asset_workflow_tests editor_menu_tests editor_app -j2`
passou. Os 40 testes de `DockTest`, os dois testes de hit-testing invisível,
`EditorAssetWorkflowTest.FileBrowserBuildsFolderTreeOnlyForExpandedDirectories`,
`HudEditor.RightClickAddsWidgetToGameCamera` e os quatro testes de `ProfilerPanel`
passaram; `ctest --test-dir out` confirmou 6 testes de editor/profiler. A suíte
completa `editor_asset_workflow_tests` passou 48/51: falharam três expectativas
visuais de thumbnail arredondada, dica de drop e fundo de linha selecionada,
fora da regressão de expansão da árvore.

Não há captura gráfica comparável antes/depois; ganhos em FPS e aparência/
interação visual ainda precisam ser medidos no editor com uma árvore de projeto
representativa. O alvo da issue permanece a medição do mesmo workload no mesmo
hardware, com tempo de UI e frame total antes/depois.

### Migração dos painéis, keyframes e retomada de projetos

Os painéis existentes foram migrados para `panel_content` nas superfícies
especializadas, preservando tipos, callbacks, hierarquia e camadas de overlay.
Game e Malhas usam corpos de `panel_facade`; a Hierarquia conserva seu driver
e sua configuração de rolagem. O novo painel Animação usa a fachada e compartilha
as abas inferiores com Arquivos e Debug. A visualização revelou campos simples
com altura de editor multilinha e linhas que reservavam espaço excessivo. O
helper de propriedades agora limita entradas simples a 26 pixels lógicos;
linhas do painel têm dimensões explícitas e a régua tem cobertura de regressão.

A inspeção confirmou que as animações importadas de modelos não forneciam
trilhas para propriedades dos componentes ECS. Foram adicionados o componente
reutilizável `animation`, amostragem linear/constante, adaptadores de canais e
reprodução no runtime. O editor captura/edita/remove chaves, aplica prévia com
histórico e salva as trilhas pela persistência transacional existente. Os
setters preservam recursos associados, sem desserializar/recarregar assets por
frame. A identidade dos alvos é verificada no histórico, e copiar/colar entidades
preserva suas animações. Canais personalizados podem ser expostos pela base de
componentes; ponteiros e mudanças estruturais de assets não são canais animáveis.

A inicialização sem argumentos agora usa o último projeto disponível aberto
com sucesso. A lista de recentes reutiliza a transação de arquivos existente.
Falhas de carregamento permitem recuperar pelo gerenciador principal. O comando
Project Manager da menubar abre essa mesma interface entre execuções do loop da
janela, com opção de voltar ao editor e mantendo a proteção de alterações não
salvas. Nenhum segundo loop nativo é iniciado dentro de um frame ativo.

A configuração limpa da engine foi executada em
`/tmp/bengine-animation-clean`, com editor e runtime habilitados. Os alvos
`editor_app`, `runtime_app`, `animation_tests`, `all_tests`, `editor_menu_tests`,
`editor_persistence_tests` e `editor_interaction_tests` foram compilados em Linux.
As 147 entradas CTest selecionadas desses alvos passaram, incluindo interpolação,
limites, dados inválidos sem mutação, persistência de cenas, entidades removidas
ou substituídas, undo/redo, cópia/cola, propriedades Lua em execução, IDs estáveis
de HUD, fechamento/reabertura do painel, layout compacto e proteção ao abrir o
gerenciador com alterações pendentes.

A validação visual usou um projeto e uma lista de recentes isolados em
`/tmp/bengine-animation-visual`, preservando os projetos do usuário. O editor
abriu esse projeto sem `--project`; a menubar abriu o gerenciador principal e
Voltar ao editor retomou a cena. Na régua foi selecionado 2,5 s e Aplicar prévia
atualizou `position.x` para 1,5 e `rotation.y` para 180 no Inspector e no viewport.
Salvar preservou essas propriedades e as chaves originais. O MCP existente,
por `get_entity`, confirmou o componente e as trilhas salvas; não foi necessário
adicionar comandos de controle remoto. A captura local está em
`out/validation/animation-panel.png`.

Não foi executada a suíte completa da engine, nem validação nativa em Windows.
A lista de canais e os limites da prévia de Play estão em `docs/ANIMATION.md`.

### Animation Clip externo e gravação automática

O primeiro painel armazenava curvas diretamente no componente da cena e exigia
escolher uma propriedade antes de capturar uma chave. O fluxo foi substituído
por componente Animation, arquivo `.banim` reutilizável e detecção automática de
mudanças enquanto Gravar está ativo, seguindo o trabalho com clipes de animação.

`commons::animation_clip` contém duração, Loop e curvas; `commons::animation`
contém referência, Autoplay e velocidade. A persistência carrega os arquivos
antes de substituir a cena e compartilha os dados entre entidades que usam o
mesmo asset. O runtime conserva relógios independentes por componente e não
faz leitura de arquivo por frame. Exportar inclui os clipes e normaliza suas
referências, mantendo o carregamento pelo provedor de recursos embutidos.
Animações antigas continuam legíveis e são externalizadas no próximo save, sem
sobrescrever arquivos existentes.

O Inspector permite adicionar Animation e atribuir clipes. O painel cria,
duplica, atribui, salva e recarrega esses arquivos. O seletor de canais e o
botão de captura manual foram removidos. No modo Gravar, comparar os valores
vivos detecta os canais alterados, cria suas trilhas e atualiza as chaves no
cursor. Uma nova trilha após zero guarda também o valor inicial. Prévia,
undo/redo, troca de seleção e Play não geram chaves espúrias. Mudanças de
Inspector e captura automática no mesmo frame são agrupadas no histórico.

Assets editados são retidos pelo contexto do editor mesmo quando uma entidade
é excluída ou outro clipe é atribuído. Save Project inclui esses assets. Arquivos
alterados externamente não são sobrescritos silenciosamente; Recarregar é uma
operação reversível. O salvamento é recuperável por arquivo, antes da publicação
da cena, sem uma transação global para todos os assets. O guia atualizado está
em `docs/ANIMATION.md`, e as convenções foram atualizadas no `AGENTS.md`.

A configuração limpa em `/tmp/bengine-clip-clean` terminou com editor e runtime
habilitados. Compilaram `editor_app`, `runtime_app`, `animation_tests`,
`game_export_tests`, `editor_menu_tests`, `editor_persistence_tests` e
`editor_interaction_tests`. As 179 entradas CTest selecionadas desses alvos e
da BGUI passaram, incluindo 26 casos de animação e 20 de exportação. A cobertura
nova inclui arquivos externos, clipes compartilhados, curvas fora da cena,
migração legada, gravação automática, agrupamento de undo, reprodução/seleção,
conflitos de disco, reload reversível, assets após exclusão da entidade e
empacotamento de referências.

A validação visual usou `/tmp/bengine-clip-visual`, com projeto e lista de recentes
isolados. Gravar foi ativado no painel em 2 s; mudar Position X de 0 para 3 no
Inspector criou automaticamente `position.x`, com chaves `[0,0]` e `[2,3]`.
Após Save Project, o arquivo `assets/animations/Move.banim` continha as curvas,
e a cena continha somente `clip`, `autoplay` e `speed` no componente. A captura
local foi salva em `out/validation/animation-assets-recording.png`. Não houve
validação nativa em Windows nem execução da suíte completa da engine nesta
alteração.

### Tema escuro neutro e alinhamento do painel de animação (2026-11-07)

A referência visual mostrava campos e botões com pouco contraste e ações do
clipe encostadas no campo de caminho. O tema do editor agora usa preto e cinza
neutros, com roxo para abas ativas, foco de campos e ações principais. Botões
recebem preenchimento e alinhamento central; campos, caixas de seleção e abas
usam bordas e estados de interação consistentes. A linha do tempo acompanha a
mesma paleta. A gravação mantém vermelho como indicação de estado.

No painel de animação, o caminho ocupa uma linha própria, as ações ficam na
linha seguinte e os controles usam altura de 28 px com separação de 6 px.
Rótulos de propriedades usam uma coluna uniforme, com altura explícita para
não herdar os 100 px padrão ao fixar a largura. Mensagens de estado respeitam
a largura do painel. A composição permanece nos widgets e layouts existentes;
nenhum código do submódulo BGUI foi alterado nesta tarefa.

O teste `AnimationTest.ClipPathAndActionsRemainSeparatedAtEditorPanelWidths`
mede a composição com métricas de texto em larguras de 680 e 900 px, verificando
separação vertical, espaço interno dos botões e ausência de sobreposição entre
as três ações do clipe. Os 27 testes `AnimationTest` passaram via CTest em
`out`. Validação em outras escalas de DPI e plataformas permanece pendente.

A inspeção visual em Linux/OpenGL usou uma cópia de projeto em
`/tmp/bengine-interface-preview`, sem salvar alterações no projeto original.
A captura está em `out/validation/editor-dark-purple.png`. Os seletores de modo
do editor de modelos também usam roxo no lugar do azul fixo anterior.

Validação final: a configuração limpa com
`bash scripts/build.sh /tmp/bengine-interface --test` compilou editor e runtime;
após os últimos ajustes, `cmake --build /tmp/bengine-interface --parallel 2`
concluiu com sucesso. Os 28 testes de animação e tema passaram. A repetição da
suíte completa com `ctest --test-dir /tmp/bengine-interface --output-on-failure
-C Release` executou 514 casos: 511 passaram, um foi ignorado
(`RuntimeProcessTest.FppTemplateStartsAndRestartsThroughEditorProcess`) e dois
falharam: `WindowFileDropTest.EngineTextureUploadsDecodedJpegPixels` e
`ModelImportGpuTest.LoadsEmbeddedGlbTextureAndAnimatesThroughExistingRenderer`.
Ambos esperam textura com largura 3 e recebem 2; as mesmas falhas foram
reproduzidas nos executáveis anteriores em `out`, sem reconstruí-los, e estão
fora desta alteração visual. O build limpo também apresentou o aviso existente
em `runtime_process.cpp:231` sobre o retorno de `write` ignorado. Logs locais:
`/tmp/bengine-interface-final-build.log`,
`/tmp/bengine-interface-final-ui-tests.log`,
`/tmp/bengine-interface-final-ctest.log` e
`/tmp/bengine-interface-gpu-baseline.log`.

## Prévia, edição de chaves, rolagem horizontal e API de animação

A régua de animação apenas buscava instantes; agora cada trilha permite arrastar
chaves, mantendo valores, ordenação, proteção contra tempos duplicados e uma
única operação de histórico no soltar. A prévia contínua possui reproduzir,
pausar e parar e agrupa o histórico por sessão sem gravar novas chaves.

No BGUI, `linear::on_update`, `arrange` e o thumb apenas tratavam rolagem vertical.
A extensão mantém o contrato vertical e acrescenta offsets, clipping, entrada
e thumb horizontais, inclusive para layouts horizontais. Shift + roda e eventos
horizontais do touchpad respeitam a prioridade de layouts internos e repassam a
entrada ao pai no limite. A detecção de thumb no fluxo de input existente trata
ambos os eixos. Não foi adicionado outro loop de eventos.

Evidência inicial: os 24 testes `LinearTest.*` e `InteractionTest.*` passaram em
`out/external/cpp-bgui/tests/all_tests`; incluem rolagem horizontal por roda,
touchpad e thumb, redimensionamento e propagação em layouts aninhados.
A validação completa e seus limites estão registrados no fechamento desta seção.

A API Lua acrescenta Animation com comandos validados e aplicados em ordem pelo
`animation_system`. CrossFade interpola canais numéricos e troca canais discretos
na metade, com referência de pose para canais ausentes e transições interrompidas.
Clipes são resolvidos nos comandos, sem recarga por frame; dados transitórios não
entram na serialização. A referência no menu ganhou filtros por categoria/tipo,
com descrições em inglês e português e autocompletar dos controles de animação.

## API Reference: Markdown e remoção reentrante do modal

A referência agora gera títulos Markdown para categorias/tópicos/tipos e blocos
Lua para assinaturas. O renderizador existente do visualizador de documentos foi
extraído para `apps/editor/panels/markdown.hpp` e é compartilhado pelos dois
fluxos, preservando busca, filtros e ownership dos widgets pela árvore BGUI.

Causa confirmada no BGUI: `layout::remove` destruía um elemento dentro de
`vector::erase`. Destrutores de `combo_box` removem seus popups do mesmo vetor de
overlays, alterando tamanho e posições durante o erase externo. O teste
`ComboBoxTest.RemovesModalWithOnePopupAndPreservesFollowingOverlay` falhou antes
da correção: o overlay seguinte foi substituído por um ponteiro nulo. O cenário
com dois filtros isolados passou, portanto o erro específico do alocador reportado
na interface não foi reproduzido literalmente; a corrupção da árvore foi.
A remoção agora move a posse para uma variável local, conclui o erase e só então
destrói o elemento, mantendo a API pública e a remoção dos popups pelos filtros.

Validação parcial: configuração standalone limpa com OpenGL/GLFW/FreeType
desativados e AddressSanitizer/UBSan habilitados; os seis testes `ComboBoxTest.*`
passaram, incluindo os dois novos cenários, sem diagnósticos dos sanitizadores.
Na suíte standalone completa, 18/20 grupos passaram; falharam
`InputAreaTest.TextDrawCallsAreClippedToInputBoxRect` (sem draws de texto) e
`DockTest.TabIndicatorAndSeparatorUseScaledDimensions` (altura de aba zero).
Essa configuração não oferece renderização de fontes; os resultados não validam
aparência nem interação gráfica real. Logs locais: `/tmp/bengine-modal-repro.log`,
`/tmp/bengine-modal-fixed-focused.log`, `/tmp/bengine-modal-fixed-tests.log`.

Validação final: `bash scripts/build.sh /tmp/bengine-animation-clean --test`
compilou editor, runtime e testes em Release. A rodada final executou 539 entradas
CTest: 525 passaram, 13 falharam e uma foi ignorada. `ComboBoxTests` e os quatro
testes de busca/formatação/fechamento da API passaram. As 13 falhas restantes
foram reproduzidas nos executáveis anteriores em `out`, sem reconstruí-los:
InputAreaTests; seleção/hierarquia; duas interações de arquivos; dois testes de
layout/seleção de modelos; gerenciamento de cenas; quatro testes do diálogo de
importação; e dois testes GPU com largura de textura 2 em vez de 3. Não foram
alterados neste trabalho. Comparação e resultado final:
`/tmp/bengine-api-baseline-tests.log`, `/tmp/bengine-api-final-integrated.log`.
O build inicial registrou o aviso existente de retorno de `write` ignorado em
`runtime_process.cpp:231`.

Os dez testes completos de localização/API também passaram em executável ligado
à biblioteca BGUI standalone com ASan/UBSan, sem diagnósticos
(`/tmp/bengine-api-all-asan-tests.log`). O teste antigo de busca foi atualizado
para consultar novamente os parágrafos após refresh, pois a renderização Markdown
substitui esses filhos. Aparência e interação manual no editor não foram
verificadas nesta sessão; o teste automatizado exercitou o botão de fechamento
após abrir e selecionar ambos os filtros.

## Lua: cenas e navegação XZ — 2026-11-07

- `SceneManager` enfileira trocas entre frames, reutilizando o carregador
  transacional sem gravar o manifesto. Snapshots do Play preservam o projeto
  de origem. Testes cobrem cenas inválidas, recursos embutidos e persistência
  das opções do componente `Pathfinder`.
- `Pathfinder` calcula A* XZ limitado, com colisores expandidos pelo raio do
  agente e rota laranja no overlay de colisores/F3. A navegação não controla o
  movimento e não suporta rampas ou navmesh. Ver `lua-api/scenes-and-navigation.md`.
- Configuração limpa em diretório separado concluída; aviso de desenvolvimento
  CMake CMP0135 na obtenção do GoogleTest. Build integrado de editor/runtime
  concluído com `scripts/build.sh out --test`.
- CTest direcionado a `LuaApi`, `ScriptLifecycle`, `LuaCompletion`, `Pathfinder`
  e `SceneManagement`: 50/50 passaram. O teste gráfico
  `RuntimeProcessTest.LuaSwitchesScenesFromSetupAndPlansEnemyRoute`, executado com
  `BENGINE_RUNTIME_SMOKE=1`, passou usando snapshot em pasta diferente da origem.
- Suíte completa: 545 testes, 530 passaram, 2 ignorados e 13 falharam. Permanecem
  falhas em `InputAreaTests`, agrupamento da hierarquia, drop hints, menus de
  arquivos/modelos/cenas, upload JPEG e diálogos/importação de modelos. Não foi
  medida uma linha de base anterior às alterações locais já existentes; estes
  resultados não certificam a suíte inteira. Nenhum segfault na execução final.
- A geometria da rota e a entrega da tecla F3 foram testadas; a aparência final
  da trilha não foi inspecionada manualmente.


### Validação final da prévia, rolagem e blending

`scripts/build.sh out --test` compilou editor e runtime. A execução completa
registrada em `/tmp/bengine-expanded-verified.log` teve 553 testes: 538 passaram,
2 foram ignorados e 13 falharam. Os 35 testes de animação passaram, incluindo
arraste com um único commit, preservação/ordenação de chaves, prévia sem gravação,
comandos Lua, pausa/retomada de blending, canais discretos/ausentes, transições
interrompidas e remoção/substituição de componentes. Os filtros e a referência
renderizada também passaram nos testes direcionados.

O teste de recorte de inputbox foi corrigido para dar geometria ao texto que
pretende verificar: antes, sem geometria de texto, podia passar contando uma
barra ainda não configurada. As barras começam desativadas e só aparecem quando
há overflow real; o teste agora verifica o recorte de glifos efetivos.

Para distinguir regressões da rolagem, foram compiladas cópias dos arquivos
`linear.cpp` e `bgui.cpp` anteriores a esta alteração e religados os executáveis
de teste, sem substituir a árvore de trabalho. Os 12 casos de hierarquia,
arquivos, modelos/cenas, diálogos de importação e upload JPEG que falharam na
suíte também falharam com essa implementação anterior. Logs por caso estão em
`/tmp/bengine-ui-baseline/` e o resumo em
`/tmp/bengine-failed-baseline-results.log`. Essa comparação isola as mudanças de
rolagem/entrada, não constitui uma linha de base de todas as alterações locais
existentes no repositório.

O 13º caso, `SceneWorkflowTest.NativeGraphAndBlockLayoutRendersInsideDock`,
falhou na execução completa com "The library is already initialized"; na
comparação com a implementação anterior houve segfault. Esse cenário de ciclo
de vida da interface não foi corrigido neste trabalho. Os testes de execução
de runtime ignorados dependem do modo smoke gráfico. Não houve inspeção manual
da aparência nem validação de dispositivos touchpad físicos; a entrada dos
dois eixos, Shift e arraste de thumb foi exercitada em testes headless.

Verificação direcionada final: 92/92 casos CTest passaram com o filtro
`AnimationTest|Localization|LuaApi|LuaCompletion|LinearTests|InteractionTests|PanelFacadeTests|InputAreaTests`.
Log: `/tmp/bengine-final-focused-ctest.log`. `git diff --check` passou na engine
e no submódulo BGUI. O aviso existente em `runtime_process.cpp:231` sobre o
retorno de `write` foi observado na primeira reconstrução; nenhuma alteração
nesse arquivo foi feita neste trabalho.

## Gestão de cenas: grafo e Lua visual — 2026-11-07

- Três painéis nativos BGUI no dock de Gestão de cenas: conexões cartesianas,
  scripts do projeto e Lua em blocos. A edição visual reutiliza os buffers e a
  sessão de documentos de Arquivos, com validação de sintaxe sem executar Lua,
  verificação de conflitos no disco e recarga mediante confirmação.
- A leitura/escrita preserva os bytes originais sem edições. Sintaxe que não é
  decomposta com segurança permanece como Lua preservado; expressões dos campos
  continuam usando Lua. Chamadas dinâmicas não são resolvidas pelo grafo.
- Configuração limpa concluída em diretório separado, com dependências já
  disponíveis; apenas o aviso de desenvolvimento CMake CMP0135 do GoogleTest.
  `scripts/build.sh out --test` compilou editor/runtime e executou 553 testes:
  539 passaram, 2 foram ignorados e 12 falharam. As falhas são um subconjunto
  das 13 registradas na validação anterior; nenhuma nova falha foi identificada.
- Oito testes novos de `VisualLua`, `SceneGraphTest` e `SceneWorkflowTest`
  passaram no CTest. A verificação final também cobriu arraste/persistência das
  coordenadas e restauração após fechar/reabrir o grafo.
- O teste OpenGL renderizou os painéis, verificou a seta por leitura de pixel,
  conferiu dimensões dos campos e não encontrou erro OpenGL. A captura da
  interface foi inspecionada visualmente: grade, eixos, nós, seta e blocos
  aninhados visíveis. Não foram alterados arquivos do submódulo BGUI.

### Correção da descoberta de scripts no ciclo nativo — 2026-11-07

Os painéis do fluxo visual dependiam de `panel_manager::update()`, que os testes
chamavam diretamente, mas não era acionado pela aplicação em execução. Assim a
lista de scripts não era preenchida. Cada painel agora instala um elemento
nativo de atualização no próprio conteúdo, seguindo o padrão dos painéis já
existentes, sem interceptar entrada ou desenhar conteúdo adicional.

Os testes de interface passaram a usar apenas `bgui::on_update()`. O caso de
regressão foi reproduzido com a biblioteca anterior: a lista não continha o
script esperado. Com a correção, os oito testes direcionados passaram, incluindo
abertura de scripts, edição/salvamento, reabertura de janelas e renderização
OpenGL. `scripts/build.sh out --test` recompilou o editor e executou os 553 testes:
539 passaram, 2 foram ignorados e as mesmas 12 falhas anteriores permaneceram;
nenhuma falha nova foi identificada.

## Interface compacta e paleta neutra — 2026-11-09

- Abas do dock com padding vertical de 1 px e cabeçalhos de janela com 2 px.
  Propriedades do inspetor usam campos de 22 px, texto em escala 0,27 e menor
  espaçamento entre linhas; seletores, seções e controles auxiliares também
  foram compactados. Os valores são escalados pelo mecanismo existente de DPI.
- Tema e destaques locais do editor, modelos, cenas, animação, Lua visual e
  referência de API substituem os acentos roxos por cinzas. As cores dos dados
  inspecionados continuam sendo os valores dos próprios componentes.
- BGUI: ícones passam a medir a área visível dos glifos, sem reservar o avanço
  e a altura de linha da fonte como se fossem texto. O desenho respeita o
  alinhamento vertical e não recebe o truncamento de rótulos de botões. O
  teste headless com uma fonte sintética reproduziu deslocamentos horizontais
  de 4,4 e 6,6 px nas escalas 1 e 1,5 antes da correção. A barra lateral define
  explicitamente alinhamento central nos dois eixos.
- BGUI: `visual.border.size` e `visual.border.radius` eram consumidos como
  estados de cor pelo prefixo `visual.border.*`. A verificação de neutralidade
  reproduziu um canal vermelho indevido no tema carregado. As dimensões agora
  são lidas antes dos estados de cor, preservando a cor declarada da borda.
  Há regressão específica para tamanho, raio e cor no mesmo bloco de tema.
- Configuração limpa concluída em `/tmp/bengine-compact-ui-build`, com OpenGL,
  GLFW, FreeType e testes habilitados. Os seis grupos CTest `IconTests`,
  `StyleTests`, `DockTests`, `PanelFacadeTests`, `treeTests` e `InputAreaTests`,
  além dos dois casos `EditorThemeTest`, passaram.
  Log: `/tmp/bengine-compact-isolated-focused.log`.
- Os 11 casos `EditorInteractionTest.Inspector*` passaram, incluindo altura
  e espaçamento das linhas, edição e histórico. Os dois casos direcionados
  da barra lateral e aparência nativa também passaram. O teste OpenGL mede
  os quatro glifos com a fonte real, a altura das abas e o texto dos campos
  em escalas globais 1 e 1,5, sem erro OpenGL. Capturas inspecionadas em
  `/tmp/bengine-compact-ui-preview/compact-100.png` e `compact-150.png`.
  Logs: `/tmp/bengine-compact-inspector-tests.log` e
  `/tmp/bengine-compact-native-tests.log`. Essa conferência foi realizada em
  Linux/OpenGL com escala simulada; outros sistemas e monitores físicos
  com DPI diferente não foram verificados.
- `scripts/build.sh /tmp/bengine-compact-ui-build --test` concluiu a compilação
  do editor e runtime. CTest executou 578 entradas: 572 passaram, quatro
  falharam e duas foram ignoradas por dependerem do modo smoke do runtime.
  Log completo: `/tmp/bengine-compact-final-integrated.log`.
  Permanecem falhas em `ModelEditorSelection.UiFramesFollowLiveGeometryAndClearRemovedComponents`
  (navegação orbital), `EditorSceneManagement.CreatesOpensAndDeletesScenesThroughTheWorkspace`
  (busca de ações por tooltip), `WindowFileDropTest.EngineTextureUploadsDecodedJpegPixels`
  e `ModelImportGpuTest.LoadsEmbeddedGlbTextureAndAnimatesThroughExistingRenderer`
  (largura esperada de 3 px, obtida de 2 px com a redução de textura a 70%).
  Não foi estabelecida uma comparação anterior/posterior isolada dessas
  quatro falhas; a suíte geral não está integralmente aprovada.
- A compilação apresentou o aviso já documentado em `runtime_process.cpp:231`
  sobre o retorno de `write`, além do aviso CMake CMP0135 do GoogleTest.
  `git diff --check` passou na engine e no submódulo BGUI. A validação usou
  pasta separada porque outras tarefas também estavam alterando e compilando
  a mesma árvore de trabalho; suas alterações locais foram preservadas.

### Modeling viewport icons and BGUI hover hints (2026-11-09)

- Finding: modeling selection/shading buttons occupied fixed rows outside the
  framebuffer, while geometry/navigation actions used text buttons in the mesh
  sidebar. BGUI had no reusable delayed hover information API.
- Change: modeling tools now use native icon buttons in two viewport overlays,
  anchored to the preview geometry and wrapping at the available width. Extrusion
  distance, mesh/material controls and help remain in the sidebar. Existing edit,
  save, history and navigation callbacks and keyboard shortcuts are preserved.
- BGUI: additive `element::set_tooltip` API with a configurable monotonic delay
  (650 ms by default), a noninteractive native text balloon drawn after widgets,
  UTF-8 wrapping, context bounds, and cancellation through the existing input and
  subtree lifetime paths. See `external/cpp-bgui/docs/TOOLTIPS.md`.
- Regression coverage: delayed/immediate display, leaving/pressing/disabling or
  removing a target, context-edge placement and root replacement; modeling icon
  hit testing, selection callback, overlay bounds, resizing and UI scaling; new
  named icon glyphs. English and Portuguese hints include relevant shortcuts.
- Validation: clean standalone headless BGUI configuration/build succeeded; all
  20 CTest groups passed, including ElementTests and IconTests. Integrated
  build/CTest remains in progress. Interactive GPU appearance has not been
  manually checked.

### FPP geral e leitura hierárquica de Lua

- O catálogo agora contém somente o controlador geral FPP. Projetos FPP novos
  associam `scripts/fpp_controller.lua` ao jogador e persistem referências ao
  jogador e à câmera; arquivos de projetos existentes permanecem intactos.
- O particionamento léxico reconhece guardas compactas e cabeçalhos condicionais
  multilinha, preservando os bytes originais. Comentários e strings não abrem
  blocos. A sintaxe ainda não representável continua como Lua preservado.
- Blocos usam cores por categoria, cavidades para corpos, encaixes e fechamento
  visual. A prévia de arraste mantém oscilação amortecida e indicação de suspensão.
- Cobertura adicionada para estrutura completa do FPP, campos editáveis,
  preservação de CRLF/comentários, remoção e movimentação de corpos compactos,
  abertura do FPP pela UI e referências persistidas no projeto gerado.

### Rig nativo, timeline contínua e dicas detalhadas (2026-11-09)

- Constatação: o céu padrão usava horizonte/zenith azulados; o painel Animação
  tinha controles maiores, não garantia uma superfície escura e reconstruía os
  controles ao navegar. As dicas de modelagem tinham apenas título; o balão não
  habilitava explicitamente o desenho do fundo.
- Câmeras novas passam a usar horizonte e zenith cinza neutro (0,16). Valores
  explícitos de cenas existentes são preservados. Referência Lua, conclusão,
  comando visual, exemplos e templates Empty/FPP acompanham o novo padrão.
- Animação: controles de 22 px, texto reduzido e fundo escuro explícito. Busca,
  reprodução e gravação atualizam widgets retidos; apenas alterações estruturais
  reconstruem as trilhas. A régua permite arrastar o cursor com uma única
  operação de histórico, rolagem horizontal e zoom sem substituir o canvas.
  A prévia não grava novas chaves automaticamente.
- BGUI: extensão aditiva de `set_tooltip` com título e descrição, fontes 0,27/0,24,
  fundo escuro opaco, borda e posicionamento limitado ao contexto. A API anterior
  permanece compatível. Botões de modelagem explicam a ação abaixo do título;
  a dica de câmera também aparece nas sugestões Lua. Teste headless verifica
  os metadados e a geometria do fundo. A propriedade `visual.visible` ausente
  foi a causa do fundo não desenhado.
- Rig: definição e validação em `loaders/model_rig`, persistência nativa em
  `editable_model`, deformação no avaliador CPU `model_pose` existente e canais
  opcionais do Renderer. O painel Malhas cria ossos, ajusta pais/repouso, calcula
  pesos e permite corrigir pesos da seleção. Poses por osso são gravadas pelo
  fluxo automático existente em `.banim`; curvas não entram nos registros de
  cena. A cena guarda somente a pose estática opcional `rig_pose`.
- Identificadores nativos permanecem estáveis ao renomear ossos. Validação rejeita
  ciclos, pais ausentes, pesos inválidos e matrizes de repouso não invertíveis.
  Carregamento de pose inválida preserva o modelo anterior. Clones compartilham
  dados importados imutáveis e mantêm poses independentes. Desfazer a exclusão de
  um osso recupera sua pose; colar pesos de outro rig não deixa referências
  inválidas no modelo. Salvar detecta alterações externas e mantém a edição local.
- Compatibilidade: `.bmodel` sem rig continua versão 1; com rig usa versão 2,
  rejeitada pelas engines antigas. Modelos Assimp expõem poses de nós existentes;
  editar sua hierarquia/pesos é exclusivo do formato nativo. Converter geometria
  importada não converte os clips/rigs originais. Identificadores importados
  dependem da hierarquia; reimportações estruturais exigem revisar as trilhas.
  Reiniciar um clip importado encerra a pose manual na cópia de prévia.

### BGUI invalidation, preview geometry and dock lifetime (2026-11-09)

- Scope: BGUI 1.0 embedded in Bubble Engine 0.1.4. Existing engine and
  submodule working-tree changes were preserved. No public signatures changed.
- Reproduction: the new generic tab removal test crashed with SIGSEGV before
  the fix. `layout::remove` destroyed a window, while `dock::sync_windows`
  dereferenced its retained tab-group pointer. Synchronization now prunes dead
  members and their controls before reading window state, repairs anchor/active
  selection, removes empty groups, and clears stale drop targets. Explicit
  `remove_window` remains supported.
- Preview invalidation: three new tests failed before the fixes. External
  framebuffer assignment previously invalidated style and ancestor layout on
  every call. Identical external frames now do nothing; texture replacement
  invalidates drawing, with layout invalidated only when dimensions change.
  Repeated size/mode setters are also idempotent. Flip changes still invalidate
  cached UVs. Internal texture assignment continues to refresh drawing even
  when the ID and dimensions match, preserving mutable pixel-buffer updates.
- Style propagation: a parent's layout-only change no longer marks descendant
  styles dirty. Visual inheritance and existing global theme/scale invalidation
  remain intact. This avoids needless descendant style work during size changes.
- Deterministic performance regression coverage: 1,000 visible widget rows,
  ten unchanged draws with no additional row geometry construction, then a
  single changed row with only that row rebuilt. These are operation counts,
  not wall-clock/FPS guarantees or a benchmark of 1,000 ECS entities. Additional
  tests cover repeated external frames, framebuffer replacement, UV flipping,
  natural/explicit dimensions, and repeated dock resize at scales 1 and 1.5
  with committed preview geometry matching draw commands in the same frame.
- Changed implementation: BGUI `elem/image.hpp`, `elem/image.cpp`,
  `elem/element.cpp`, `lay/dock.cpp`; regression coverage in `image_tests.cpp`,
  `element_tests.cpp`, `dock_tests.cpp`. This section records only this task's
  additions; other local modifications have separate stabilization entries.
- Standalone validation: clean configuration in
  `/tmp/bgui-stability-20261109`, headless null backend, C++20, FreeType enabled;
  build succeeded and all 20 CTest groups passed (2.85 s). Logs:
  `/tmp/bgui-stability-last-build.log`,
  `/tmp/bgui-stability-final-ctest.log`. The initial FreeType-disabled run
  passed 19/20 groups; the existing scaled tab separator test reported zero
  text height. Repeating with FreeType enabled passed all 24 docking tests.
  Before-fix evidence: `/tmp/bgui-stability-before.log` and
  `/tmp/bgui-stability-dock-before.log`.
- Integrated focused validation: all 15 CTest cases matching
  `DeferredViewportResize|EditorViewport\.|Gizmo|CameraRelease` passed using
  the Linux/OpenGL display available to the test process (1.36 s). This includes
  deferred framebuffer resize, empty layout, camera release/recreation, gizmo
  capture outside the viewport, world rotation, screen size and direction
  overlays. Log: `/tmp/bgui-stability-viewport.log`. No manual visual inspection,
  physical DPI/multi-monitor checks or other operating systems were exercised.
- Deferred dock selection audit (2026-11-10): ordinary tests did not expose a
  second lifetime defect, but Valgrind reported 38 invalid memory accesses in
  36 contexts when a queued tab selection ran after generic window removal
  or root replacement. Dock tabs now cancel their queued selection when the
  tab dies; surviving callbacks synchronize window membership before selecting.
  The lifetime token is allocated once per dock tab, with no per-frame token
  allocation. Three removal/root replacement cases then passed under Valgrind
  with zero errors and zero live heap blocks at exit. Logs:
  `/tmp/bgui-stability-queued-valgrind-before.log`,
  `/tmp/bgui-stability-lifetime-valgrind.log`,
  `/tmp/bgui-stability-lifetime-valgrind-tests.log`.
- Final standalone rebuild after the deferred-selection fix succeeded. All 20
  CTest groups passed again, including 26 docking tests (4.36 s total).
  Logs: `/tmp/bgui-stability-lifetime-build.log` and
  `/tmp/bgui-stability-lifetime-ctest.log`.

### Pre-publication validation (2026-11-13)

- `bash scripts/build.sh out --test` configured and built the editor, runtime
  and test targets successfully. CTest executed 604 entries: 545 passed,
  13 failed and 46 were skipped. The full suite is not passing.
- Failures cover FPP project/script creation and visual representation, script
  attachment through the UI, modeling selection/extrusion, scene management,
  the neutral-camera Lua test and the block-editor script context menu.
  This check covers the existing working-tree changes; it does not
  establish whether those failures were present before them.
- Graphics-dependent tests were skipped because no display was available;
  runtime smoke tests also require their optional execution mode. No manual
  graphics or other-platform verification was performed in this session.
- `git diff --check` passed in both cpp-bengine and cpp-bgui. Complete build
  and CTest output: `/tmp/bengine-precommit-validation.log`.

## Editor workflow and text-input changes (2026-11-13)

Input inspection found missing GLFW Page Up/Down/keypad mappings and inputbox selection reset without a drag-selection lifecycle. Added keypad navigation aliases only for focused text fields, page movement/Shift selection, mouse drag selection, and vertical cursor reveal for scrolling multiline input. Native numpad events remain available to viewport navigation. Backend changes live in the nested `cpp-bgui/backend` submodule.

Added regression coverage in `TextEditor.PageNavigationExtendsSelectionAndRespectsDocumentLimits` and `TextEditor.MouseDragSelectsTextForReplacement`. Prefab persistence and shader round-trip/failure behavior have separate regression tests. Validation results are recorded after the integrated build. Physical keyboard Num Lock combinations, IME behavior and interactive docking/weight-paint usability require desktop verification.

## Creative MCP authoring and runtime capture — 2026-11-13

- Extended the existing stdio server with project creation/selection, asset discovery,
  native mesh creation, validated scene composition, Lua syntax checking, `.banim`
  authoring and guarded startup-scene edits. Existing inspection tools remain available.
- Reused project templates, native validators and recoverable transactions. Writes
  require an exact preimage for existing files and reject traversal/symlinks. Active
  tests block edits. The shared runtime launcher has an opt-in project-preserving
  path; its previous editor snapshot ownership behavior is unchanged.
- Added bounded runtime tests, camera PNG capture, persistent specifications/reports,
  stderr/stdout isolation and MCP image content. Runtime initialization errors now
  return a logged error instead of escaping `main`. Capture is camera-only, excludes
  HUD, uses real simulation time and requires agent review of visual expectations.
- Clean configuration/build used `/tmp/bengine-mcp-build`, with cached GoogleTest
  and miniaudio sources because network DNS prevented the integrated script's first
  dependency fetch. Built `bengine_mcp`, `runtime_app`, `runtime_process_tests`.
- Validation: 12 stdio MCP regressions passed; six runtime process lifecycle tests
  passed. The protocol test uses a fixture PNG to verify image transport, not rendering.
  Two existing graphics tests and the opt-in MCP capture test were skipped in CTest.
  An explicit real-runtime capture attempt could not open display `:0`. Verified the
  resulting MCP status contains exit code 1 and `Failed to initialize GLFW`, with no
  image. Actual rendered PNG appearance/resolution and Windows execution remain
  unverified in this environment. No claim of a fully executed graphical suite.
- Run the real capture workflow with `BENGINE_MCP_GRAPHICS_TEST=1 ctest --test-dir
  <build-dir> --output-on-failure -R '^mcp_runtime_capture$'` in a working OpenGL session.

### Portable release packaging (2026-11-13)

- Added a self-contained portable entry point with a ZIP payload, persistent user
  state, bundled Linux file picker and native precompiled folder-export template.
- Release packaging rejects development builds and includes Windows MSVC runtime
  DLLs. CI verifies payload hashes/Tcl/template loading without PATH tools and
  checks Linux editor first-frame readiness from the extracted portable ZIP.
- Local Python release tests: 15 passed; native file dialog tests: 6 passed;
  focused release/export/build/dialog CTest run: 32 passed. The affected editor target compiled.
  Full portable generation could not run locally: PyInstaller was absent and pip
  could not resolve the package server in the restricted environment. Windows and
  the frozen executable still require the release CI and desktop validation.

## Dock controls and large text rendering (2026-11-13)

- Confirmed that dock overflow controls were passive text and tab selection always forced the panel open. The overflow is now a button with the existing BGUI context menu (expand/collapse, next tab, float panel). Clicking the active tab toggles its content; selecting another tab or focusing a window expands it. Collapsed outer areas return space to the center without changing saved ratios. Collapse state is transient; workspace serialization remains unchanged.
- Separated line numbers from scope guides with `text::set_line_numbers_enabled` and the inputbox forwarding method. File editors enable numbers and leave scope guides disabled.
- Text caches UTF-8 decoding and layout metrics, indexes rendering in 64-line chunks, and starts drawing at the chunk intersecting the clip rectangle. Unwrapped text without scope guides stops drawing below the viewport. The original byte buffer, global selection/caret offsets, syntax colors, and save path remain intact. Wrapped text and scope-guide rendering retain the full traversal.
- This is rendering chunking, not disk paging: the document, highlight state and undo snapshots remain in memory; edits still rebuild decoding/highlighting. Extremely long individual lines and full-document editing costs are not eliminated.
- Regression coverage exercises tab toggling, opening the overflow menu, compacting/restoring a bottom dock, and clipped chunk rendering against the full traversal with line numbers. Validation results are recorded below after execution.

### Dock presentation and hierarchy virtualization (2026-11-14)

- Side docks collapse to a narrow rail of square tabs with centered dots;
  top and bottom docks give their freed height to the center or opposite dock.
  The three-dot menu uses explicit circle widgets and clamps to the viewport.
- Hierarchy scenes with at least 128 entities reuse visible tree rows and
  spacers for scrolling. Expansion, filtering, selection and drag targets bind
  to the current entity; a periodic snapshot also catches changes without an
  editor event. Existing text chunking and independent line numbers remain in
  the maintained BGUI submodule.
- Added headless dock regressions for both lateral areas, both vertical areas,
  center and opposite neighbors, scales 1 and 1.5, and menu placement. Added
  an editor test for a 1,000-entity hierarchy with scroll and filter rebinding.
  Standalone BGUI configured with OpenGL, GLFW and FreeType disabled, built
  successfully and passed all 20 CTest groups. Visual display and GPU behavior
  were not manually verified.

- Follow-up: the three-dot popup was enabled but its parent control sorted
  behind pinned windows, so the window painted over it and received clicks.
  The overflow control now sorts above windows. A regression sends real mouse
  press/release events to the popup option and checks that it collapses the
  panel. Collapsed side rails use the normal tab header height for their square
  width and each tab height, including groups with multiple tabs. Sole outer
  docks also shrink their allocated width or height when collapsed. The BGUI
  headless build and all 20 CTest groups passed after these changes. The
  integrated editor_interaction_tests target compiled and its 1,000-entity
  hierarchy case passed; the full interaction binary passed 55 of 56 tests.
  KeypadViewsAndProjectionDoNotRepeatWhileHeld failed on camera rotation and
  orthographic toggling, separate from dock rendering. Desktop rendering remains
  to be checked interactively.

## Fog, edição de texto e docking — 2026-11-16

- Confirmado no BGUI original por três regressões executáveis: flutuar uma tab
  desfazia o grupo inteiro; os controles de três pontos ficavam acima das
  janelas flutuantes; uma divisão vertical dentro do dock superior mantinha o
  espaço de conteúdo ao recolher. Os três testes falharam contra `dock.cpp` do
  HEAD original, ligado aos mesmos testes novos sem alterar a árvore de fontes.
- A sincronização agora retira apenas as tabs flutuantes, promove a âncora do
  grupo restante e preserva sua posição, peso e conexões de divisão. Controles
  de overflow ficam na camada das tabs, abaixo de qualquer janela flutuante.
- Divisões verticais reservam apenas os cabeçalhos recolhidos e devolvem o
  restante aos vizinhos. Todos os grupos em uma região externa podem ser
  recolhidos juntos; a região conserva a faixa de tabs compactas.
- Janelas mantêm uma geometria flutuante independente; a primeira retirada usa
  480 × 360 unidades de interface. Não há mudança do formato do workspace.
- O editor de documentos usa a barra horizontal do `linear` para linhas sem
  wrap, acompanha o cursor nos dois sentidos e oferece wrap no menu Exibir,
  aplicado aos documentos já abertos e aos próximos na sessão. Métricas,
  renderização e navegação usam a mesma largura de quebra do campo.
- Tabs laterais recebem cantos de raio 6 e indicador ativo recuado; tabs
  centrais mantêm seu estilo. Comparação renderizada por OpenGL com os widgets
  BGUI em `out/stabilization-ui/evidence/dock-tabs-comparison.png`.
- Fog mantém os uniforms e dados de câmera existentes, suaviza a entrada,
  converge para a cor configurada no limite máximo e mistura essa cor em
  espaço linear antes da correção gamma. Densidade zero mantém a iluminação.
- Validação inicial: teste de pixels
  `EditorRenderTest.FogConvergesToDisplayColorAndZeroDensityPreservesLighting`
  compilado isoladamente e executado com contexto OpenGL real: passou, sem
  skip. A compilação integrada `bash scripts/build.sh out/stabilization-ui
  --test` foi interrompida por erros preexistentes nas alterações locais de
  `commons/src/systems/animation_system.cpp` (namespace não fechado e chamadas
  ambíguas de `sample_animation`/`animation_target`). Essas alterações foram
  preservadas. Resultados finais dos alvos independentes registrados abaixo.
- Validação final: `cmake --build out/stabilization-ui --parallel 2 --target
  all_tests text_editor_tests gl3_tests` passou. `ctest --test-dir
  out/stabilization-ui -R 'Tests$|TextEditor\.' --output-on-failure` passou:
  27/27 entradas CTest, incluindo os 39 casos de docking. O teste de retirada da
  âncora também verifica que o divisor continua redimensionando após a promoção.
- `editor_ui.cpp` e `editor_document_tests.cpp` compilaram como objetos pelos
  respectivos `build.make` da configuração Release. Os três testes de
  `EditorDocuments` passaram, incluindo propagação do wrap e preservação do
  buffer. Para executar documentos e o teste de fog apesar do bloqueio da
  compilação completa, foram usadas bibliotecas do engine já disponíveis em
  `out`; os testes de documentos foram ligados ao BGUI novo desta validação.
  Isso não substitui uma compilação limpa completa do engine.
- A comparação visual foi inspecionada após renderização real dos widgets,
  alternando apenas o raio dos cantos para comparação controlada. Não houve
  validação manual de arrastar/dockar na aplicação completa nem em Windows.
  `git diff --check` passou no engine e no submódulo.

## Leitor Markdown: imagens, tabelas, código e links (2026-11-16)

- O leitor anterior criava somente textos, removia a marcação de código e
  convertia links em rótulos sem ação. O leitor compartilhado pelo painel de
  arquivos e pela referência da API agora interpreta imagens locais com cantos
  arredondados e proporção preservada, tabelas, citações, código literal e links
  diretos ou por referência. Caminhos são relativos ao documento aberto.
- A quebra de texto comum da BGUI usava 500 pixels lógicos. O teste
  `Markdown.TextWrappingFollowsPanelWidth` verifica a adaptação entre 80 e 320
  pixels. A BGUI ganhou `text::set_wrap_width(std::optional<float>)`, com valor
  em pixels lógicos e `nullopt` para a política anterior. Métricas, desenho e
  hit testing usam a mesma largura; os demais consumidores mantêm o padrão.
- A abertura externa reutiliza o mecanismo de desktop do verificador de
  versões, sem shell, para HTTP/HTTPS/mailto. A navegação é adiada e copia as
  ações necessárias antes de remover a árvore do documento; há teste de
  destruição do widget antes da execução da ação.
- Validação: configuração limpa em `out/markdown-config-check`; compilação de
  `markdown_tests`, `all_tests` da BGUI e dos objetos `editor_ui.cpp` e
  `release_check.cpp` do editor. Os 12 casos `Markdown.*` passaram, incluindo
  decodificação de PNG local com espaços no caminho, referências, cercas de
  código, UTF-8, redimensionamento e remoção dos widgets. Os 21 grupos CTest da
  BGUI passaram. `git diff --check` passou no engine e no submódulo.
- Limite da validação integrada: `bash scripts/build.sh out --test` foi
  executado, mas a compilação parou em alterações preexistentes de
  `commons/src/systems/animation_system.cpp`, com chamada ambígua a
  `animation_target` e fechamento de namespace ausente. A suíte completa do
  engine não foi executada. Não houve verificação visual manual do leitor nem
  compilação Windows. Imagens remotas e saltos para âncoras na mesma página
  permanecem fora do leitor; links com fragmento para outro arquivo abrem seu
  início. Exemplos e limites estão em `docs/MARKDOWN_READER.md`.

## HUD: hierarquia, aparência e recursos do projeto (2026-11-16)

- Evidência: `hud::add` limitava pais a linhas/colunas, e `hud_view` posicionava
  todos os widgets livres a partir do viewport. A BGUI já oferece ownership,
  layout, fontes e imagens; a integração agora compõe widgets BGUI em nós de
  HUD, permitindo filhos em textos, botões e imagens sem outro roteador de input.
- Novos widgets usam layout livre (`absolute=true`, `relative=true`) com tamanho
  inicial 160 × 40; `absolute=false` mantém composição em fluxo. Cenas sem
  `relative` mantêm a referência
  anterior. `SetScreenPosition` continua em pixels do viewport. A árvore ordenada
  rejeita pais futuros/ciclos, e o parser valida os novos campos antes do commit.
- Cores, bordas, opacidade herdada, fontes TTF/OTF, imagens e fragmentos GLSL são
  persistidos; o inspetor, Lua, conclusão, referência e catálogo visual os expõem.
  `Find(id)`/`Get(id)` evitam índices nos scripts. Empty/FPP foram inspecionados:
  seus templates não criam HUD e não precisam de migração.
- BGUI: a fila FreeType resolve arquivos do projeto e registra erros de fontes
  sem interromper o loop ou shutdown. O backend OpenGL compila fragmentos de
  arquivo com o contrato BGUI, usa fallback em erro e libera programas no shutdown
  do contexto. A tonalidade de imagens HUD usa um shader separado para preservar
  imagens existentes da BGUI. O fundo arredondado agora independe de borda
  opaca: o flag `bordered` antes era sobrescrito pela transparência da borda;
  há regressão OpenGL para cantos arredondados sem borda. Vulkan não implementa
  esse contrato de fragmentos.
- Cobertura adicionada: lookup Lua, persistência/validação atômica, hierarquia
  com qualquer pai, posição herdada, visibilidade/opacidade, catálogo visual,
  conclusão, carregamento FreeType, tonalidade e fragmentos OpenGL com fallback.
- Validação integrada em andamento; os resultados e limites serão registrados
  após a compilação e execução dos testes.

### Shared Lua values and GLSL uniform parameters (2026-11-16)

- Independent Lua states share scene-owned value snapshots through
  `Globals.Set/Get/Has/Remove/Clear`. New script-system runs clear the store;
  removed writers do not invalidate values. Functions, userdata, non-finite
  numbers, cycles and excessive nesting/size are rejected atomically. Recursive
  conversion explicitly reserves Lua stack capacity before traversing tables.
- Material and camera scripts expose typed uniforms using the existing material
  representation. Shader reflection reports linked, addressable uniforms;
  Inspector fields reuse native widgets and existing edit/history bindings.
  Camera parameters persist in the optional `post_processing.uniforms` member;
  old scenes and the existing `.bmat` representation remain supported.
- Custom draws restore GLSL initial values before applying camera/material
  overrides, including array elements, so removed parameters and shared programs
  do not leak previous values. Post-processing uploads parameters independently
  of PBR defaults. Shader default caches follow program reload/unload lifetimes.
- Updated the Lua guide, examples, completion, visual command catalog/argument
  fields and generated script templates. Sampler allocation, UBO/SSBO and GLSL
  types beyond the existing float/int/bool, vec2/3/4 and mat4 value representation
  remain outside this API; the guide documents these limits explicitly.
- Focused runtime verification: all three new Lua API regressions passed. A
  Valgrind run of the two Globals regressions reported zero errors and zero
  definitely/indirectly/possibly lost bytes. A separate command/argument check
  passed for all twelve new visual commands.


## 2026-11-17 — generic audio transport, GLSL authoring and greenhouse scene

Added reusable SoundPlayer Play/Pause/Resume/Stop and read-only isPlaying bindings,
completion, visual commands, documentation and template hints. Transient transport
is not serialized or copied; removed/replaced owners reject controls. The existing
spatial backend owns voices. Added optional reusable LDR bloom/color-grade and
emissive shaders using existing material/camera uniform controls. MCP write_asset
now accepts confined, conflict-checked .vert/.frag source; GPU compilation remains
in the editor/runtime. Existing tools and HTTP transport were preserved.

Validation on the pre-existing dirty working tree:

- Clean CMake configuration in out/cryo-config-check succeeded. It emitted the
  existing FetchContent CMP0135 developer warning; no C++ compiler warnings were
  recorded in the final build.
- BENGINE_BUILD_JOBS=1 scripts/build.sh out --test built all targets successfully.
  CTest returned failure: 663 cases, 13 failed and 3 skipped (647 passed).
  All 13 failed names were already present in the initial 658-case baseline;
  no new failed names remain. Existing project work was not reset or staged.
- The five added cases passed: SoundSystem.TransportControlsVoiceAndRejectsRemovedOwner,
  LuaApi.SoundTransportRejectsDetachedComponentsAndDoesNotSerializeRuntimeState,
  LuaCompletion.OffersSoundTransportAndPlaybackStatus,
  VisualLua.AudioTransportCommandsKeepEditableReceiver, and
  EditorRenderTest.ReusableBloomGradePreservesNeutralColorAndExposesControls.
  Updated completion membership and catalog recognition tests also passed.
- mcp_http and mcp_server passed, including GLSL writes, conflict/path/NUL checks.
  The project shader also round-tripped through the actual MCP unchanged.
- Actual runtime captures were rendered and visually reviewed at 1280x720.
  Scene checks verified all 14 original IDs retained, flower record unchanged,
  95 final entities, and supplied audio hashes. Gameplay startup logs and the
  real audio backend transport test succeeded; manual audio mixing and complete
  interactive traversal were not certified.

The pre-existing failing cases are:
- EditorInteractionTest.KeypadViewsAndProjectionDoNotRepeatWhileHeld
- EditableModelTest.StockCubeCutsFourFacesAcrossTextureSeamsInEitherDirection
- EditorMenuTest.SidebarCentersButtonsAndIconsAtDifferentScales
- EditorSceneManagement.CreatesOpensAndDeletesScenesThroughTheWorkspace
- EditorAppearanceNative.RendersCompactInspectorTabsAndCenteredModeGlyphs
- LuaCompletion.OffersCameraAndHierarchyMethods
- WindowFileDropTest.EngineTextureUploadsDecodedJpegPixels
- ModelImportGpuTest.LoadsEmbeddedGlbTextureAndAnimatesThroughExistingRenderer
- AnimationTest.HudChannelsFollowStableIdsWhenElementsAreReordered
- LocalizationTest.MarkdownRendererDisplaysDiscoveredDocument
- VisualLua.CatalogInsertionRejectsInvalidDestinationsWithoutChangingDocument
- SceneWorkflowTest.RightClickInBlocksCreatesAppliesAndRemovesScripts
- platform_build_scripts

Scene-specific assets remain in the user's game project, outside reusable engine
code. See docs/GREENHOUSE_SCENE.md for implemented approximations, capture method,
remaining effects and remote connection limits. Full baseline/final logs and the
failure comparison are retained in that project's
captures/before-cryo-20261117/validation directory. No BGUI sources were changed.

## Profiler dock replacement (2026-11-20)

Replaced Editor Diagnostics with the Profiler dock and removed the standalone
runtime's old FPS/render overlay. Existing saved dock identity is preserved by
`canonical_layout_titles`. Added the bounded `Bubble` collector, CPU RAII scopes,
thread/parent IDs, self/total timing, frametime history/statistics, asynchronous
OpenGL timestamp pairs, mesh submission counters, live Linux RSS/ECS counts,
manual filtering/inspection/baseline comparison, fixed latency alerts and JSON /
CPU Chrome Trace export. `BENGINE_PROFILING=OFF` removes instrumented operations.
Runtime normal-exit captures use `--profile-json` / `--profile-trace`.

Scope, counter definitions, controls and remaining requested features are explicit
in [PROFILER.md](PROFILER.md). There are no fabricated VRAM, allocation/leak,
shader-transition, contact or mixer measurements. CPU timings measure elapsed
wall time; mesh draws exclude fullscreen/UI paths. No BGUI submodule files were
modified for this change. Existing local changes were retained.

Standalone collector checks passed under ASan/UBSan, including nested scopes,
multiple threads, history bounds, overflow, pause and frame-crossing scopes.
A hidden OpenGL 3.3 context successfully ran
`ProfilerGPU.AsyncNestedTimersPublishOriginFrameAndPreserveBindings`.
The collector microbenchmark was executed; it is not evidence of real-scene overhead.
Integrated build/test evidence is recorded below after validation.

## Spatial stereo panning and Inspector curve (0.1.5)

The audio listener previously reconstructed its direction from decomposed world
Euler angles. This loses the camera's local yaw convention and changes direction
across Euler representation boundaries. The listener now composes ancestor
rotations directly, normalizes its lateral axis, ignores scale in its orientation,
and uses the existing camera convention (+X forward, +Z right at local zero).
Roll rotates the listener's lateral axis around its forward direction. Coincident
sources use central pan. Hierarchy traversal is bounded by the live registry size.

Spatial clips decode to mono and feed one stereo gain node. Miniaudio spatialization
and automatic output attachment are disabled for these voices. The gain node uses
sample-based exponential smoothing with a 20 ms time constant, independent of the
render/update frame rate. Audio processing does not allocate memory or acquire locks; settled
gains snap within 1e-7 to avoid denormal tails. Pitch, transport and ownership cleanup
remain with the existing miniaudio voice lifecycle.

Sound Player stores an ordered `pan_curve` of `[pan, left, right]` points and the
`mirror_pan` editing preference. The default curve maintains L² + R² = 1 through
linear interpolation in power. Custom curves may change total power. The existing
linear distance attenuation remains `max(0, 1 - distance / radius)` and multiplies
both channels independently of the panning curve. Old scenes use the default curve;
partial component updates preserve the current curve. Malformed points, ordering,
endpoints, gains and excessive point counts are rejected. Component copying and
project/runtime serialization preserve the configuration.

The Inspector uses a native BGUI element inside the existing component section:
blue L and orange R curves, draggable points, numeric L/R preview with a pan cursor,
mirrored edits and reset. Each drag records one history action; callbacks and history
validate component identity before applying edits. Preview does not create history
entries. No BGUI submodule files or Lua bindings/visual commands were changed; the
Markdown API reference documents the corrected audio behavior and Inspector controls.

Validation evidence (Linux, GCC 13):

- A fresh CMake configuration succeeded with editor, runtime and tests enabled.
- The isolated Release build completed `commons`, `project_persistence`,
  `editor_services`, `runtime_app` and the native export template. The final
  `editor_app` compilation was interrupted before linking; its completed build
  is not claimed. No compiler errors were reported in that attempt.
- CTest in the isolated build passed all 8 SoundSystem/SpatialAudio tests and
  `ProjectPersistenceTest.RoundTripsSoundComponents` (9/9 selected tests).
- The full `scripts/build.sh ... --test` run did not complete: the shared `out`
  attempt reported a missing `commons/libcommons.a` build prerequisite while the
  build directory was changing; the fresh isolated run was interrupted during
  compilation. Consequently the complete CTest suite has not been validated.
- A focused build of the updated audio implementation passed all 8 SoundSystem and
  SpatialAudio tests, including offline rendering through the production gain node.
- A focused build passed all 3 new Inspector tests, including actual point dragging,
  mirroring, reset, preview and rejection of history edits on replaced components.
- `ProjectPersistenceTest.RoundTripsSoundComponents` passed with a custom curve and
  mirror preference through project save/load and runtime snapshot save/load.
- The focused O2 benchmark processed 3,072,000 stereo frames in about 50 ms
  (16.2 ns/frame in this run). This measures gain smoothing/multiplication only,
  not decoding, mixing, device latency or the full engine frame.

Changed files for this work:

- `commons/include/audio/listener_pose.hpp`
- `commons/include/audio/stereo_pan.hpp`
- `commons/include/audio/stereo_node.hpp`
- `commons/include/components/sound_player.hpp`
- `commons/src/components/sound_player.cpp`
- `commons/src/systems/sound_system.cpp`
- `apps/editor/panels/stereo_pan_editor.hpp`
- `apps/editor/panels/components_view.hpp` (audio section only)
- `tests/sound_system_tests.cpp`
- `tests/editor_interaction_tests.cpp`
- `tests/editor_persistence_tests.cpp`
- `tests/CMakeLists.txt` (audio backend link for offline tests only)
- `docs/LUA_API.md`
- `docs/lua-api/components.md`
- `docs/lua-api/examples/spatial_audio.lua`
- `docs/STABILIZATION.md` (this section)

Manual listening on speakers/headphones and manual native-window interaction have
not been performed. Stereo clips are intentionally downmixed for spatial placement;
the corrected default panning balance may sound different in existing scenes.

## Scene editor and FPP template build

The scene viewport's entity menu introduced a dependency on GLAD through the
primitive renderer. GLFW loaded the system OpenGL headers first and the editor
failed to compile. The scene viewport now selects GLAD before the UI headers.

The project relocation test caught a separate first-save issue. The project
asset root was still empty when the FPP template serialized its materials. The
first save now resolves models, material files and texture maps against the
destination project directory. The template keeps the original Ground entity name.

On Linux, the editor, runtime and MCP server built successfully. The editor
opened a newly generated FPP project after moving its directory and ran for 30
frames with software OpenGL. All 43 selected CTest entries passed, covering
the dock, scene workflow, Git integration and persistence. The script dialog
test explicitly selects the FPP preset before checking its generated contents.
The full suite build was stopped after the editor menu test compilation
exhausted available RAM and swap.

### Inspector combo boxes

A headless regression with 70 font entries reproduced a popup extending to y=1281 in a 240-pixel viewport. BGUI now chooses the side with space, caps the list height and allows scrolling. The seven ComboBoxTest cases passed on Linux, including popup teardown and selection callbacks.

## Destaque de delimitadores (2026-11-29)

O componente de texto da BGUI aplicava cores a colchetes, chaves e parênteses
mesmo sem o modo de código. O editor passou a habilitar esse destaque para
extensões de código e formatos estruturados reconhecidos e para blocos de
código Markdown. As regras de formatação de links e código inline do Markdown
continuam independentes da coloração de delimitadores.

A regressão `InputAreaTest.DelimiterColorsRequireAnExplicitCodeMode` verifica
os comandos de desenho antes e depois de habilitar o destaque e após
desabilitá-lo. A validação da BGUI usa o backend headless e não cobre a
aparência do editor nativo com GPU.

No build headless com GCC 13, a regressão passou. Dos 20 testes de
`InputAreaTest`, 19 passaram e `LoadsOrderedRegexHighlightRulesFromJsonAsset`
falhou ao ler um lookbehind já presente nas regras Lua.

## Sombras de janelas e layouts (2026-12-05)

A BGUI agora oferece `style.visual.shadow` com deslocamento, desfoque,
expansão e cor. Janelas flutuantes recebem sombra padrão na ordem de pintura da
janela, para que uma sombra ao fundo não cubra janelas à frente.
`box_shadow::above_siblings` permite que layouts elevados pintem a sombra por
cima dos irmãos seguintes. Entities e Inspector usam essa opção em suas barras
superiores para separar a pesquisa e as ações da lista e dos componentes.
`bgui_core` e `editor_app` compilaram. Não executei testes automatizados nem
fiz validação visual do editor nesta alteração.

Após a revisão da sobreposição, janelas agora pintam a sombra antes do próprio
conteúdo, preservando a ordem de foco entre janelas flutuantes. O modo
`above_siblings` fica reservado a layouts que precisam projetar sombra sobre
irmãos posteriores, como as barras desses dois painéis. Os dois alvos foram
recompilados com a correção.

## Conteúdo de painéis flutuantes durante o arraste (2026-12-05)

Ao mover uma janela, a janela e seus ancestrais invalidavam o cache de desenho,
mas os filhos mantinham vértices com as posições anteriores. A árvore de
desenho reutilizava esses vértices; o problema era mais visível em painéis com
muitos elementos. Mudanças de posição agora invalidam também os caches da
subárvore. `bgui_core` compilou; não executei testes automatizados nem fiz
validação visual do arraste.

## Geometria de janelas flutuantes minimizadas (2026-12-05)

Ao salvar o layout com uma janela flutuante minimizada, a configuração usava
seu retângulo visível, que contém apenas o cabeçalho. Ao reabrir ou recarregar o
workspace, esse tamanho era aplicado como se fosse a geometria normal e a
janela permanecia recolhida. `dock::get_configuration()` agora salva o
retângulo de restauração de janelas minimizadas ou maximizadas, e aplicar uma
configuração restaura o estado visual da janela antes de aplicar a geometria.
O alvo `bgui_core` foi compilado; os testes automatizados não foram executados
nesta alteração.

## Moldura própria do editor (2026-12-06)

O editor agora solicita ao backend GLFW uma janela sem decoração nativa e
desenha uma barra superior BGUI com menus agrupados junto aos controles da
janela, arraste, minimizar, maximizar/restaurar e fechar. Os controles Play e
Pause ficam na faixa superior do painel Scene. A opção de decoração mantém o
padrão nativo em outras janelas do engine. A tela de projetos usa a mesma
barra. O tema escuro recebeu camadas e
acentos mais próximos do Zed, preservando cantos retos. A interface e o código
usam 3270 Nerd Font para manter contornos consistentes e cobertura parcial dos
glifos em escalas menores. O atlas padrão passou de 40 px para 64 px, é
dimensionado pela largura rasterizada real e gera mipmaps lineares. A
regressão de renderização verifica cobertura antialiasada, mipmap e upload da
textura de fonte.

O movimento da janela usa o delta do cursor em coordenadas de tela, não em
coordenadas locais que mudam quando a própria janela acompanha o cursor. O
teste `WindowChromeTest.ScreenDragDeltaContinuesBeyondWindowBounds` verifica
que deltas sucessivos continuam válidos além das coordenadas locais da janela.

Na validação inicial da moldura, o alvo `editor_app` compilou. As telas do
editor e do gerenciador de projetos foram abertas e capturadas em
`revisao/editor-zed.png` e
`revisao/gerenciador-zed.png`, confirmando a hierarquia de cores, a nitidez do
texto e os três controles da barra. Os controles de janela não foram exercitados
por clique e os testes automatizados não foram executados naquela etapa.

A regressão de cálculo de arraste foi compilada por
`cmake --build out --target window_file_drop_tests -j2` e passou em
`ctest --test-dir out -R 'WindowChromeTest' --output-on-failure`. A integração
de reposicionamento nativo ainda não foi confirmada: no teste exploratório com
janela oculta, `glfwSetWindowPos` não alterou a posição reportada.

# Estabilização de textos da interface

- Encontrado: a largura processada mínima de 15 px era usada como limite de
  wrapping mesmo quando o texto não tinha largura explícita. Isso quebrava
  algumas strings quase caractere por caractere. O wrapping agora usa a largura
  interna disponível do pai nesses casos e preserva a largura do widget quando
  ela foi definida explicitamente.
- HUD: elementos `text` passam a envolver explicitamente em caixas fixas e
  respeitam `e.width`; botões continuam usando o truncamento existente.
- Evidência BGUI: `AuditTest.DefaultTextWrapUsesAvailableParentWidth` reproduz
  o limite mínimo em vez da largura do painel. `AuditTest.TextWrapUsesWidgetBoundsAtGlobalScale`
  cobre escalas 1.25x, 1.5x e 2.0x e largura explicitamente configurada. O alvo
  `all_tests` foi compilado e os testes focados passaram.
- Limite restante: não foi executada inspeção visual nativa do editor/jogo nesta
  alteração; a validação integral do engine continua sujeita às falhas existentes
  da árvore de trabalho e à ausência de `editor_features.hpp` no alvo
  `scene_asset_loader_tests`.

## Invalidação visual e reflow por hover

- Reprodução: `set_style_state()` marcava toda a cadeia de layouts como suja;
  ao calcular o estilo visual do botão, seus filhos também eram invalidados. Um
  hover, portanto, reexecutava o arrange dos irmãos sem mudança geométrica. O
  teste `LinearTest.HoveringButtonDoesNotRearrangeParentLayout` cobre o caminho
  de hit-testing por mouse.
- Correção: mudanças apenas de estado visual agora invalidam estilo/renderização,
  não o layout. Diferenças reais no estilo de layout e invalidações genéricas de
  tema/classe continuam propagando reflow.
- Validação: compilação/relink isolados do teste via regras CMake geradas e
  `./out/external/cpp-bgui/tests/all_tests --gtest_filter='LinearTest.HoveringButtonDoesNotRearrangeParentLayout:LinearTest.*:AuditTest.*'`
  passaram (40 testes). A execução completa do binário passou 187/193; falharam
  `MenuBarTest.LongTextOnlyEmitsGlyphsIntersectingTheActiveClip`,
  `InputAreaTest.TextDrawCallsAreClippedToInputBoxRect`,
  `InputAreaTest.LoadsOrderedRegexHighlightRulesFromJsonAsset`,
  `InputAreaTest.InvalidRegexRuleIsSkipped`,
  `GridTest.WrapsAndReflowsInsideScrollableParent` e
  `IconTest.CentersVisibleGlyphInsideButtonAtDifferentScales`. O teste de
  clipping de texto e o de Grid passaram numa repetição isolada.
- Limite de build: a reconstrução CMake e `cmake --build out --target editor_app -j2`
  pararam em `syntax_highlight.cpp:225`, que já estava modificado no worktree,
  por conversão inválida para `std::optional`; esse arquivo não foi alterado
  nesta correção.
- Limite: não foi feita inspeção manual de todos os modais no editor nem medição
  de FPS antes/depois; widgets com alteração de geometria direta ainda devem
  chamar `mark_layout_dirty()` ou `mark_style_dirty()` conforme o caso.

## Expansão suave das janelas do BGUI

`window::animate_open()` agora anima o retângulo renderizado desde uma fração
central até a geometria calculada pelo layout. `dock::add_window()` ativa essa
abertura de 180 ms com easing ease-out e escala inicial de 90%, sem
interferir na geometria final usada pelo layout. A regressão
`DockTest.NewlyCreatedWindowsExpandSmoothlyToTheirArrangedSize` verifica o
crescimento intermediário e confirma que os limites lógicos permanecem estáveis.

Validação headless: `cmake --build /tmp/cpp-bgui-window-animation --target
all_tests -j2` compilou; `ctest --test-dir /tmp/cpp-bgui-window-animation -R
'^(DockTests|StyleTests|ElementTests|LinearTests)$' --output-on-failure` passou
(4/4). Não foi feita inspeção visual interativa do editor/OpenGL.

## Recolhimento de tabs por clique

`dock::set_collapsed()` não deve reabrir automaticamente o último grupo
expandido de uma região. Essa proteção impedia que cliques nas tabs
recolhessem todos os grupos, apesar de o layout já reservar a faixa compacta e
devolver o espaço ao conteúdo vizinho. O teste
`DockTest.VerticalSplitInTopDockCanCollapseAllGroupsToItsTabRail` agora verifica
cliques reais nas duas tabs, o estado recolhido e o crescimento do painel
central.

Validação headless: `cmake --build /tmp/cpp-bgui-window-animation --target
all_tests -j2` compilou; `ctest --test-dir /tmp/cpp-bgui-window-animation -R
'^(DockTests|StyleTests|ElementTests|LinearTests)$' --output-on-failure` passou
(4/4). Não foi feita inspeção visual interativa do editor/OpenGL.
