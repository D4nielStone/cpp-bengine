--@property {"name":"my_property","type":"number","default":0}
-- Time.Wait(segundos) pausa setup ou update e retoma na linha seguinte.
-- Compartilhe valores com Globals.Set("pontos", 0) e Globals.Get("pontos").
-- camera:SetUniform("intensity", "float", 1) configura filtros GLSL.
-- camera.postProcessPasses = {"shaders/ps1.frag"} adiciona passes após o filtro base.
-- Renderer:ConfigureFoliage([[{"density":16,"seed":1,"species":[0]}]]) cria campo GPU (malhas base zero).
-- Renderer:ClearFoliage() restaura renderização comum. Veja docs/lua-api/foliage.md.
-- Renderer:SetInstances(1, {{position = Vector3(0, 0, 0)}}) cria instâncias na primeira malha.
function setup() Cutscene.Play("assets/cutscenes/intro.bcutscene") end

function update() end
