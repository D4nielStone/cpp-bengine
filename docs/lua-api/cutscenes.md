# Cutscene playback

Cutscenes are `.bcutscene` assets inside the open project's directory. Start and
control one from a script with the global `Cutscene` API:

```lua
function onCreate()
    if not Cutscene.Play("assets/cutscenes/intro.bcutscene") then
        Debug.Log(Cutscene.GetLastError())
    end
end

function onUpdate()
    if Input.GetKey("P") then Cutscene.Pause() end
    if Input.GetKey("R") then Cutscene.Resume() end
end
```

`Play(path)` returns whether the asset was loaded and playback started. Starting
another cutscene replaces the current playback. `Pause()`, `Resume()` and
`Stop()` return whether the operation was applied. `IsPlaying()` reports active
playback; `GetLastError()` describes the most recent load failure.

`Cutscene` is a global scene-level manager, not a component on the entity whose
script calls it. Any script can start or control the current cutscene. A single
cutscene can animate tracks belonging to multiple entities.

In the editor, **Gravar** watches animatable component properties across all
unlocked entities and creates tracks/keyframes as values change. Stop recording
to group the captured changes into one undo action, then save the `.bcutscene`.

Property tracks update their entity components during playback, and audio tracks
play their project-relative clips with the configured volume and fade-in/fade-out.
Audio added from a selected entity follows that entity's position.
Object lanes limit when that entity's property tracks are sampled. Enable
**Restaurar estado ao terminar** in the editor to capture the tracked property
values at playback start and restore them when playback stops or completes.
Removed entities and replaced components are not restored.
