#include <gtest/gtest.h>
#include <tuple>
#include "lua_inputbox.hpp"
using editor::ui::complete_lua;

TEST(LuaCompletion, FiltersMembersAndInfersTransformAliases) {
    auto result = complete_lua("transform:", 10);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->members, (std::vector<std::string>{"Rotate", "Translate"}));
    const std::string source = "local tr = gameObject:GetComponent(\"Transform\")\ntr:Tr";
    result = complete_lua(source, source.size());
    ASSERT_TRUE(result);
    EXPECT_EQ(result->members, (std::vector<std::string>{"Translate"}));
    EXPECT_EQ(source.substr(result->begin, result->end - result->begin), "Tr");
    result = complete_lua("bubble.input.", 13);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->members.size(), 3u);
    result = complete_lua("Input.GetAx", 11);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->members.front(), "GetAxis");
    result = complete_lua("Input.GetKy", 9);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->begin, 6u);
    EXPECT_EQ(result->end, 11u); // Replace the whole token, including the suffix after the caret.
}

TEST(LuaCompletion, SuggestsVectorHelpersForTheTypeAndLocalValues) {
    const std::string type_call = "Vector3.di";
    auto result = complete_lua(type_call, type_call.size());
    ASSERT_TRUE(result);
    EXPECT_EQ(result->members, (std::vector<std::string>{"distance"}));
    const std::string value_call = "local target = Vector3(1, 2, 3)\ntarget:le";
    result = complete_lua(value_call, value_call.size());
    ASSERT_TRUE(result);
    EXPECT_EQ(result->members, (std::vector<std::string>{"length", "lerp"}));
}

TEST(LuaCompletion, IgnoresUnknownObjectsCommentsAndStrings) {
    for (const std::string source : {"unknown.", "-- Input.", "print('Input.", "[[transform:", "--[[\nInput.", "Time:"})
        EXPECT_FALSE(complete_lua(source, source.size())) << source;
    const std::string reassigned = "local tr = transform\ntr = 42\ntr:";
    EXPECT_FALSE(complete_lua(reassigned, reassigned.size()));
}

TEST(LuaCompletion, KeyboardAcceptEscapeAndUndo) {
    bgui::scoped_interface ui_scope;
    auto& io = bgui::get_context();
    io.m_input_map.clear();
    io.m_char_buffer.clear();
    editor::ui::lua_inputbox input("Input.Get");
    input.set_focused(true);
    input.on_update();
    io.m_input_map[bgui::input_key::down] = bgui::input_action::press;
    input.on_update();
    io.m_input_map[bgui::input_key::down] = bgui::input_action::none;
    io.m_input_map[bgui::input_key::tab] = bgui::input_action::press;
    input.on_update();
    EXPECT_EQ(input.get_buffer(), "Input.GetKey");
    input.on_update(); // Holding the accept key must not insert a literal tab.
    EXPECT_EQ(input.get_buffer(), "Input.GetKey");
    io.m_input_map[bgui::input_key::tab] = bgui::input_action::none;
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::z] = bgui::input_action::press;
    input.on_update();
    EXPECT_EQ(input.get_buffer(), "Input.Get");
    io.m_input_map.clear();
    io.m_input_map[bgui::input_key::escape] = bgui::input_action::press;
    input.on_update();
    io.m_input_map[bgui::input_key::escape] = bgui::input_action::none;
    io.m_input_map[bgui::input_key::tab] = bgui::input_action::press;
    input.on_update();
    EXPECT_EQ(input.get_buffer(), "Input.Get\t");
    io.m_input_map.clear();
}

TEST(LuaCompletion, MouseAcceptanceRestoresTypingFocus) {
    bgui::scoped_interface ui_scope;
    auto& io = bgui::get_context();
    io.m_input_map.clear();
    io.m_char_buffer.clear();
    auto& input = bgui::get_layout().add<editor::ui::lua_inputbox>("Debug.");
    bgui::focus_keyboard(input);
    input.on_update();
    auto& overlay = input.get_elements()[bgui::layer::overlay];
    ASSERT_EQ(overlay.size(), 1u);
    auto* popup = overlay.front()->as_layout();
    ASSERT_NE(popup, nullptr);
    auto& options = popup->get_elements()[bgui::layer::base];
    ASSERT_EQ(options.size(), 1u);
    auto* button = dynamic_cast<bgui::button*>(options.front().get());
    ASSERT_NE(button, nullptr);
    bgui::clear_keyboard_focus();
    button->on_released();
    bgui::on_update();
    EXPECT_EQ(input.get_buffer(), "Debug.Log");
    EXPECT_EQ(bgui::get_keyboard_focus(), &input);
    io.m_char_buffer = "(";
    bgui::on_update();
    EXPECT_EQ(input.get_buffer(), "Debug.Log(");
}

TEST(LuaCompletion, InfersWritableComponentProperties) {
    for (const auto& [type, property] : std::vector<std::pair<std::string, std::string>>{
        {"Rigidbody", "mass"}, {"Camera", "fieldOfView"},
        {"DirectionalLight", "direction"}, {"PointLight", "intensity"},
        {"SpotLight", "outerCutoff"}, {"SoundListener", "enabled"},
        {"SoundPlayer", "radius"}}) {
        const auto source = "local component = gameObject:GetComponent(\"" + type + "\")\ncomponent." + property;
        const auto result = complete_lua(source, source.size());
        ASSERT_TRUE(result) << source;
        EXPECT_EQ(result->members, (std::vector<std::string>{property}));
    }
}

TEST(LuaCompletion, OffersCameraAndHierarchyMethods) {
    const std::string camera_source = "local cam = gameObject:GetComponent(\"Camera\")\ncam:";
    const auto camera = complete_lua(camera_source, camera_source.size());
    ASSERT_TRUE(camera);
    EXPECT_EQ(camera->members, (std::vector<std::string>{"RemoveUniform", "SetUniform", "screenToWorld", "traceRay", "worldToScreen"}));
    const std::string object_source = "gameObject:SetP";
    const auto object = complete_lua(object_source, object_source.size());
    ASSERT_TRUE(object);
    EXPECT_EQ(object->members, (std::vector<std::string>{"SetParent"}));
}

TEST(LuaCompletion, OffersSoundPlayerAndListenerProperties) {
    const std::string player_source =
        "local sound = gameObject:GetComponent(\"SoundPlayer\")\nsound.";
    const auto player = complete_lua(player_source, player_source.size());
    ASSERT_TRUE(player);
    EXPECT_EQ(player->members, (std::vector<std::string>{
        "Pause", "Play", "Resume", "Stop", "clip", "isPlaying", "looping", "pitch", "playOnAwake", "radius", "volume"
    }));

    const std::string listener_source =
        "local listener = gameObject:GetComponent(\"SoundListener\")\nlistener.";
    const auto listener = complete_lua(listener_source, listener_source.size());
    ASSERT_TRUE(listener);
    EXPECT_EQ(listener->members, (std::vector<std::string>{"enabled"}));
}

TEST(LuaCompletion, SpotLightOffersAllPropertiesAndMethods) {
    const std::string source =
        "local spot = gameObject:GetComponent(\"SpotLight\")\nspot.";
    const auto properties = complete_lua(source, source.size());
    ASSERT_TRUE(properties);
    EXPECT_EQ(properties->members, (std::vector<std::string>{
        "color", "constant", "direction", "innerCutoff", "intensity",
        "linear", "outerCutoff", "position", "quadratic", "shadowBias",
        "shadowDistance", "shadowStrength", "shadows", "worldDirection",
        "worldPosition"
    }));

    const std::string method_source =
        "local spot = gameObject:GetComponent(\"SpotLight\")\nspot:Get";
    const auto methods = complete_lua(method_source, method_source.size());
    ASSERT_TRUE(methods);
    EXPECT_EQ(methods->members, (std::vector<std::string>{"GetWorldDirection"}));
    const std::string setter_source =
        "local spot = gameObject:GetComponent(\"SpotLight\")\nspot:Set";
    const auto setters = complete_lua(setter_source, setter_source.size());
    ASSERT_TRUE(setters);
    EXPECT_EQ(setters->members, (std::vector<std::string>{
        "SetInnerCutoff", "SetOuterCutoff"
    }));
}

TEST(LuaCompletion, OffersShadowControls) {
    for (const auto& [component, prefix, expected] : {
            std::tuple{"Renderer", "cast", "castShadows"},
            {"Renderer", "receive", "receiveShadows"},
            {"DirectionalLight", "shadowD", "shadowDistance"},
            {"DirectionalLight", "shadowB", "shadowBias"},
            {"DirectionalLight", "shadowS", "shadowStrength"}}) {
        const auto source = std::string("local c = gameObject:GetComponent(\"") + component + "\")\nc." + prefix;
        auto result = complete_lua(source, source.size());
        ASSERT_TRUE(result);
        EXPECT_NE(std::find(result->members.begin(), result->members.end(), expected), result->members.end());
    }
}

TEST(LuaCompletion, GlobalSymbolsAndNewComponentMembers) {
    for (const auto& [source, expected] : std::vector<std::pair<std::string, std::string>>{
            {"Vec", "Vector3"}, {"Des", "Destroy"},
            {"local c = gameObject:GetComponent('Camera')\nc.fogD", "fogDensity"},
            {"local h = gameObject:AddHUD()\nh:A", "Add"},
            {"local h = gameObject:GetComponent('HUD')\nh.c", "count"},
            {"local h = gameObject:AddHUD()\nlocal b = h:Add('button', 'OK')\nb:Con", "ConsumeClick"},
            {"local c = Color(1,1,1,1)\nc.r", "r"}}) {
        const auto result = complete_lua(source, source.size());
        ASSERT_TRUE(result) << source;
        EXPECT_EQ(result->members, (std::vector<std::string>{expected}));
    }
}

TEST(LuaCompletion, CameraColorHintExplainsNeutralDefault) {
    const std::string source = "local camera = gameObject:GetComponent('Camera')\ncamera.back";
    const auto completion = complete_lua(source, source.size());
    ASSERT_TRUE(completion);
    EXPECT_EQ(completion->members, (std::vector<std::string>{"backgroundColor"}));
    EXPECT_NE(completion->description("backgroundColor").find("0.16"), std::string::npos);
}

TEST(LuaCompletion, HandlesLongDelimitersAndIgnoresFakeAssignments) {
    for (const std::string source : {"--[=[\nInput.", "[==[\nInput.", "'escaped\\' Input.",
            "local thing = unknown:Add()\nthing:"})
        EXPECT_FALSE(complete_lua(source, source.size())) << source;
    for (const std::string source : {
            "local tr = transform\n-- tr = 42\ntr:Tr",
            "local tr = transform\nlocal text = 'tr = 42'\ntr:Tr",
            "local tr = transform -- trailing comment\ntr:Tr",
            "--[=[ignore]=]\ntransform:Tr"}) {
        const auto result = complete_lua(source, source.size());
        ASSERT_TRUE(result) << source;
        EXPECT_EQ(result->members, (std::vector<std::string>{"Translate"}));
    }
}

TEST(LuaCompletion, InfersAnimationControlMethodsAndProperties) {
    const std::string source = "local anim = gameObject:GetComponent(\"Animation\")\nanim:";
    auto result = complete_lua(source, source.size());
    ASSERT_TRUE(result);
    EXPECT_NE(std::find(result->members.begin(), result->members.end(), "CrossFade"), result->members.end());
    EXPECT_EQ(std::find(result->members.begin(), result->members.end(), "isPlaying"), result->members.end());
    const auto property = source.substr(0, source.size()-1) + ".is";
    result = complete_lua(property, property.size());
    ASSERT_TRUE(result);
    EXPECT_NE(std::find(result->members.begin(), result->members.end(), "isPlaying"), result->members.end());
}

TEST(LuaCompletion, SceneManagementAndPathfinderMembers) {
    const std::string scene="SceneManager.Load";
    auto result=complete_lua(scene,scene.size());
    ASSERT_TRUE(result);
    EXPECT_EQ(result->members,(std::vector<std::string>{"LoadScene"}));
    const std::string navigation="local route = gameObject:GetComponent(\"Pathfinder\")\nroute:Find";
    result=complete_lua(navigation,navigation.size());
    ASSERT_TRUE(result);
    EXPECT_EQ(result->members,(std::vector<std::string>{"FindPath"}));
}

TEST(LuaCompletion, CutscenePlaybackMethodsAreDocumented) {
    for (const auto* method : {"Cutscene.Play", "Cutscene.Pause", "Cutscene.Resume",
             "Cutscene.Stop", "Cutscene.IsPlaying", "Cutscene.GetLastError"}) {
        const auto result = complete_lua(std::string(method).substr(0, std::string(method).find_last_of('.') + 1),
            std::string(method).substr(0, std::string(method).find_last_of('.') + 1).size());
        ASSERT_TRUE(result) << method;
        EXPECT_NE(std::find(result->members.begin(), result->members.end(),
            std::string(method).substr(std::string(method).find_last_of('.') + 1)), result->members.end());
    }
}

TEST(LuaCompletion, TextEditingClipboardDeleteAndBothRedoShortcuts) {
    bgui::scoped_interface ui_scope;
    auto& io=bgui::get_context();io.m_input_map.clear();io.m_char_buffer.clear();
    std::string clipboard;
    io.m_set_clipboard=[&](const std::string& value){clipboard=value;};
    io.m_get_clipboard=[&]{return clipboard;};
    editor::ui::lua_inputbox input("print(1)");input.set_focused(true);
    const auto key=[&](bgui::input_key value,bool control) {
        io.m_input_map.clear();if(control) io.m_input_map[bgui::input_key::left_control]=bgui::input_action::press;
        io.m_input_map[value]=bgui::input_action::press;input.on_update();
        io.m_input_map.clear();input.on_update();
    };
    key(bgui::input_key::a,true);key(bgui::input_key::c,true);EXPECT_EQ(clipboard,"print(1)");
    key(bgui::input_key::x,true);EXPECT_TRUE(input.get_buffer().empty());
    key(bgui::input_key::z,true);EXPECT_EQ(input.get_buffer(),"print(1)");
    key(bgui::input_key::y,true);EXPECT_TRUE(input.get_buffer().empty());
    key(bgui::input_key::v,true);EXPECT_EQ(input.get_buffer(),"print(1)");
    key(bgui::input_key::a,true);key(bgui::input_key::delete_key,false);EXPECT_TRUE(input.get_buffer().empty());
    key(bgui::input_key::z,true);EXPECT_EQ(input.get_buffer(),"print(1)");
    io.m_input_map[bgui::input_key::left_control]=bgui::input_action::press;
    io.m_input_map[bgui::input_key::left_shift]=bgui::input_action::press;
    io.m_input_map[bgui::input_key::z]=bgui::input_action::press;input.on_update();
    EXPECT_TRUE(input.get_buffer().empty());
}

TEST(LuaCompletion, HudIdLookupAndAppearanceFields) {
    for(const std::string suffix:{"font","image","shader","opacity","relative","color","background","callback","borderSize"}) {
        const std::string source="local h = gameObject:AddHUD()\nlocal e = h:Find('health')\ne."+suffix;
        auto result=complete_lua(source,source.size());
        ASSERT_TRUE(result)<<suffix;
        EXPECT_NE(std::find(result->members.begin(),result->members.end(),suffix),result->members.end());
    }
}

TEST(LuaCompletion, GlobalsAndMaterialAndPostProcessUniforms) {
    for (const std::string source : {"Globals.Se", "Shader.GetU", "local r = gameObject:GetComponent('Renderer')\nr:SetU",
        "local c = gameObject:GetComponent('Camera')\nc:SetU", "local c = gameObject:GetComponent('Camera')\nc.postP"}) {
        const auto result = complete_lua(source, source.size());
        ASSERT_TRUE(result) << source;
        EXPECT_FALSE(result->members.empty()) << source;
    }
}

TEST(LuaCompletion, OffersSoundTransportAndPlaybackStatus) {
    for (const auto& [prefix, expected] : std::vector<std::pair<std::string, std::string>>{
        {"Pl", "Play"}, {"Pa", "Pause"}, {"Re", "Resume"}, {"St", "Stop"}, {"is", "isPlaying"}}) {
        const std::string source = "local audio = gameObject:GetComponent(\"SoundPlayer\")\naudio." + prefix;
        auto result = complete_lua(source, source.size());
        ASSERT_TRUE(result);
        EXPECT_EQ(result->members, (std::vector<std::string>{expected}));
    }
}

TEST(LuaCompletion, ProjectGlobalsAndLexicalScope) {
    const std::string library = "local secret = 2\n-- damage an entity\nfunction hit(amount) end\nhealth = 25";
    const auto project = editor::ui::declared_lua_symbols(library,
        editor::ui::mask_lua(library, library.size()).code, library.size(), true);
    EXPECT_FALSE(project.contains("secret"));
    auto hit = complete_lua("hi", 2, project);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->symbols.at("hit").detail, "(amount)");
    EXPECT_EQ(hit->description("hit"), "damage an entity");
    const std::string source = "local health = 5\ndo local hidden = true end\nhe";
    auto local = complete_lua(source, source.size(), project);
    ASSERT_TRUE(local);
    EXPECT_EQ(local->symbols.at("health").kind, "local");
    EXPECT_EQ(local->symbols.at("health").detail, "5");
    EXPECT_FALSE(local->symbols.contains("hidden"));
}

TEST(LuaCompletion, WorkspaceShortcutLeavesLuaAndPlainTextIntact) {
    bgui::scoped_interface ui_scope;
    auto& io = bgui::get_context();
    editor::ui::lua_inputbox lua("Time.W");
    lua.set_focused(true);
    lua.on_update();
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::tab] = bgui::input_action::press;
    lua.on_update();
    EXPECT_EQ(lua.get_buffer(), "Time.W");
    editor::ui::document_inputbox plain("text", "", .30f, nullptr, bgui::input_mode::multiline);
    plain.set_focused(true);
    plain.on_update();
    EXPECT_EQ(plain.get_buffer(), "text");
    EXPECT_EQ(io.m_input_map[bgui::input_key::tab], bgui::input_action::press);
    io.m_input_map.clear();
}

TEST(LuaCompletion, SharedKeysAreSuggestedOnlyInGlobalsCalls) {
    const std::string library = "Globals.Set('score', 0)\n-- Globals.Set('secret', 1)";
    const auto project = editor::ui::declared_lua_symbols(library,
        editor::ui::mask_lua(library, library.size()).code, library.size(), true);
    const std::string query = "Globals.Get('s')";
    auto keys = complete_lua(query, query.size() - 2, project);
    ASSERT_TRUE(keys);
    EXPECT_EQ(keys->members, (std::vector<std::string>{"score"}));
    EXPECT_FALSE(complete_lua("print('s", 8, project));
}
