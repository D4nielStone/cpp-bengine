--@property {"name":"seed","type":"number","default":138}
--@property {"name":"amplitude","type":"number","default":3}

local function gradient(ix, iz, dx, dz, seed)
    local hash = math.sin(ix * 127.1 + iz * 311.7 + seed) * 43758.5453
    local angle = (hash - math.floor(hash)) * 2 * math.pi
    return math.cos(angle) * dx + math.sin(angle) * dz
end

local function fade(t)
    return t * t * t * (t * (t * 6 - 15) + 10)
end

local function perlin(x, z, seed)
    local ix, iz = math.floor(x), math.floor(z)
    local dx, dz = x - ix, z - iz
    local a = gradient(ix, iz, dx, dz, seed)
    local b = gradient(ix + 1, iz, dx - 1, dz, seed)
    local c = gradient(ix, iz + 1, dx, dz - 1, seed)
    local d = gradient(ix + 1, iz + 1, dx - 1, dz - 1, seed)
    local u, v = fade(dx), fade(dz)
    local near, far = a + u * (b - a), c + u * (d - c)
    return near + v * (far - near)
end

function onCreate()
    local renderer = gameObject:GetComponent("Renderer")
    if not renderer then return end
    local tiles = {}
    for z = -16, 15 do
        for x = -16, 15 do
            local height = math.max(0.25, 4 + properties.amplitude * perlin(x / 8, z / 8, properties.seed))
            tiles[#tiles + 1] = {
                position = Vector3(x + 0.5, height / 2, z + 0.5),
                scale = Vector3(1, height, 1)
            }
        end
    end
    renderer.localInstances = true
    renderer:SetInstances(1, tiles)
end
