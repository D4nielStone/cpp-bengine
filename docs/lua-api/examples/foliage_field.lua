-- Attach to a root-centered complete plant model entity with Renderer + Transform.
function onCreate()
    local renderer = gameObject:GetComponent("Renderer")
    assert(renderer ~= nil, "Foliage requires an existing model")
    renderer:ConfigureFoliage([[{
      "width":24,"depth":36,"chunk_size":6,"density":20,"seed":138,
      "species":[0],"min_scale":0.7,"max_scale":1.3,
      "near_distance":8,"middle_distance":20,"far_distance":45,"transition":3,
      "shadow_distance":20,"wind":0.25,"player":0,"radius":0.75,"recovery":1.5
    }]])
end
