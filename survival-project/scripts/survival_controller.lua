--@property {"name":"player","type":"entity","default":null}
--@property {"name":"camera","type":"entity","default":null}
--@property {"name":"move_speed","type":"number","default":6}
--@property {"name":"mouse_sensitivity","type":"number","default":0.12}

local enabled = false

local function targets()
    if not properties.player or not properties.camera then return end
    local player = GameObject.Find(properties.player)
    local camera = GameObject.Find(properties.camera)
    if not player or not camera then return end
    return player, camera
end

function onCreate()
    local player, camera = targets()
    if not player or not camera or not camera:IsDescendantOf(player) then
        Debug.Log("Survival: assign a valid player and camera.")
        return
    end
    Input.SetMouseCaptured(true)
    enabled = true
end

function onUpdate()
    if not enabled then return end
    local player, camera = targets()
    if not player or not camera then return end
    local mouse_x, mouse_y = Input.GetMouseDelta()
    local camera_pose = camera.transform
    if camera_pose then
        local angles = camera_pose.localEulerAngles
        angles.x = math.max(-89, math.min(89, angles.x - mouse_y * properties.mouse_sensitivity))
        angles.y = (angles.y + mouse_x * properties.mouse_sensitivity) % 360
        camera_pose.localEulerAngles = angles
    end
    local view = camera:GetComponent("Camera")
    local body = player:GetComponent("Rigidbody")
    if not view or not body then return end
    local forward = view.forward
    forward.y = 0
    forward = forward:normalized()
    local right = forward:cross(Vector3(0, 1, 0))
    local direction = forward * Input.GetAxis("Vertical") + right * Input.GetAxis("Horizontal")
    if direction:length() > 1 then direction = direction:normalized() end
    local movement = direction * properties.move_speed
    movement.y = body.velocity.y
    body.velocity = movement
end
