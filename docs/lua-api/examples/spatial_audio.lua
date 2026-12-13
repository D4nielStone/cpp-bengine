-- Attach to an entity with SoundPlayer and Transform; clip is project-relative.
-- Stereo pan is edited in the Inspector; radius controls only distance attenuation.
local elapsed = 0
local started = false
function onCreate()
    elapsed = 0
    started = false
end
function onUpdate()
    elapsed = elapsed + Time.deltaTime
    if not started and elapsed >= 1 then
        local audio = gameObject:GetComponent("SoundPlayer")
        if audio then
            audio.looping = false
            started = audio:Play()
        end
    end
end
