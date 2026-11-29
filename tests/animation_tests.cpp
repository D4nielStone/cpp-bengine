#define GLFW_INCLUDE_NONE
#include <glad.h>
#include "animation_editor.hpp"
#include "entity_clipboard.hpp"
#include "animation_view.hpp"
#include "cutscene_view.hpp"
#include "cutscene_asset.hpp"
#include "cutscene_system.hpp"
#include "recent_projects.hpp"
#include "project_persistence_system.hpp"
#include "components/camera.hpp"
#include "components/transform.hpp"
#include "components/sound_player.hpp"
#include <gtest/gtest.h>
#include <os/asset_manager.hpp>
#include <chrono>

namespace {
struct AnimationTest : testing::Test {
    std::shared_ptr<commons::ecs> registry = std::make_shared<commons::ecs>();
    std::shared_ptr<editor::ui::editor_context> context = std::make_shared<editor::ui::editor_context>(registry);
    commons::entity target = registry->create();
    editor::ui::animation_editor editor{context};
    std::filesystem::path root = std::filesystem::temp_directory_path() / ("bengine-animation-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    void SetUp() override { std::filesystem::create_directories(root); context->selected_entity = target.id; }
    void TearDown() override { std::filesystem::remove_all(root); }
    commons::animation_clip clip() {
        commons::animation_clip result;
        result.tracks.push_back({commons::transform::mask, "position.x", false, {{0,0},{2,4}}});
        return result;
    }
};
}
TEST_F(AnimationTest, SamplesBoundariesLinearAndSteppedAndReplacesDuplicateTime) {
    auto track = clip().tracks.front();
    EXPECT_DOUBLE_EQ(*track.sample(-1), 0);
    EXPECT_DOUBLE_EQ(*track.sample(1), 2);
    EXPECT_DOUBLE_EQ(*track.sample(3), 4);
    track.stepped = true;
    EXPECT_DOUBLE_EQ(*track.sample(1), 0);
    track.insert({2,8});
    EXPECT_EQ(track.keys.size(), 2u);
    EXPECT_DOUBLE_EQ(*track.sample(2), 8);
    EXPECT_THROW(track.insert({-1,3}), std::invalid_argument);
    EXPECT_FALSE(track.sample(std::numeric_limits<double>::quiet_NaN()));
}
TEST_F(AnimationTest, RejectsMalformedAnimationWithoutMutatingPreviousData) {
    auto previous = clip();
    rapidjson::Document document(rapidjson::kObjectType);
    ASSERT_TRUE(previous.serialize(document, document.GetAllocator()));
    document["tracks"][0]["keys"][1][0].SetDouble(-1);
    EXPECT_FALSE(previous.analyze(document));
    EXPECT_DOUBLE_EQ(previous.tracks.front().keys.back().time, 2);
    document["tracks"][0]["keys"][1][0].SetDouble(0);
    EXPECT_FALSE(previous.analyze(document));
}
TEST_F(AnimationTest, SupportsExtensibleComponentChannels) {
    struct custom : commons::component {
        double value = 2;
        std::vector<commons::animation_property> animation_properties() const override { return {{"custom",0,10,false}}; }
        std::optional<double> read_animation_property(const std::string& p) const override { return p == "custom" ? std::optional<double>(value) : std::nullopt; }
        bool write_animation_property(const std::string& p, double n) override { if (p != "custom" || n < 0 || n > 10) return false; value = n; return true; }
    } value;
    ASSERT_EQ(commons::animation_properties(value).size(),1u);
    EXPECT_TRUE(commons::write_animation_property(value,"custom",4));
    EXPECT_DOUBLE_EQ(*commons::read_animation_property(value,"custom"),4);
}
TEST_F(AnimationTest, PreviewIsUndoableAndIgnoresRemovedOrReplacedComponents) {
    ASSERT_TRUE(editor.commit(target.id,clip()));
    ASSERT_TRUE(editor.preview(target.id,1));
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x,2);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x,0);
    ASSERT_TRUE(context->redo());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x,2);
    registry->add<commons::transform>(target);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x,0);
    registry->remove<commons::transform>(target.id);
    EXPECT_FALSE(editor.preview(target.id,1));
}
TEST_F(AnimationTest, KeyframeCreationUndoRedoAndEntityReuseAreSafe) {
    ASSERT_TRUE(editor.commit(target.id,clip()));
    ASSERT_EQ(registry->get<commons::animation>(target.id)->my_object, target.id);
    ASSERT_TRUE(context->undo());
    EXPECT_FALSE(editor.clip(target.id));
    ASSERT_TRUE(context->redo());
    ASSERT_TRUE(editor.clip(target.id));
    ASSERT_TRUE(context->undo());
    registry->remove(target.id); auto replacement = registry->create(target.id);
    ASSERT_TRUE(context->redo());
    EXPECT_FALSE(editor.clip(replacement.id));
}
TEST_F(AnimationTest, RuntimeLoopsAndIgnoresMissingTargets) {
    ASSERT_TRUE(editor.commit(target.id,clip()));
    double dt=1.; commons::animation_system system([&]{ return dt; });
    system.update(registry); system.update(registry);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x,2);
    dt=4.; system.update(registry);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x,4);
    dt=0.; system.update(registry);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x,2);
    registry->remove<commons::transform>(target.id);
    EXPECT_NO_THROW(system.update(registry));
    registry->remove(target.id);
    EXPECT_NO_THROW(system.update(registry));
}
TEST_F(AnimationTest, SoundChannelsValidateRangesAndBooleanState) {
    commons::sound_player sound;
    EXPECT_FALSE(commons::write_animation_property(sound,"volume",2));
    EXPECT_TRUE(commons::write_animation_property(sound,"volume",.25));
    EXPECT_FLOAT_EQ(sound.volume,.25);
    EXPECT_TRUE(commons::write_animation_property(sound,"looping",1));
    EXPECT_TRUE(sound.looping);
    EXPECT_FALSE(commons::write_animation_property(sound,"pitch",std::numeric_limits<double>::infinity()));
}
TEST_F(AnimationTest, ScenePersistenceRoundTripsKeyframes) {
    auto camera = registry->create(); registry->add<commons::camera>(camera);
    ASSERT_TRUE(editor.commit(target.id,clip()));
    editor::ui::project_persistence_system persistence(registry,camera.id);
    std::string error; const auto path = root / "project.bengine";
    ASSERT_TRUE(persistence.save(path.string(),error)) << error;
    registry->remove<commons::animation>(target.id);
    ASSERT_TRUE(persistence.load(path.string(),error)) << error;
    auto loaded = registry->get<commons::animation>(target.id);
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->data->tracks,clip().tracks);
}
TEST_F(AnimationTest, RecentProjectsUsesLastSuccessAndSkipsMissingPaths) {
    editor::ui::recent_projects recent(root/"recent.cfg"); std::string error;
    const auto first=root/"first.bengine", second=root/"second.bengine";
    std::ofstream(first)<<"{}"; std::ofstream(second)<<"{}";
    ASSERT_TRUE(recent.remember(first.string(),error)) << error;
    ASSERT_TRUE(recent.remember(second.string(),error)) << error;
    ASSERT_EQ(recent.last(),second.string());
    std::filesystem::remove(second);
    ASSERT_EQ(recent.last(),first.string());
}
TEST_F(AnimationTest, AnimationPanelSurvivesClosingAndReopening) {
    bgui::scoped_interface scope;
    auto& dock=bgui::get_layout().add<bgui::dock>();
    editor::ui::animation_view panel(context); panel.build(dock); panel.update();
    bgui::window* window = nullptr;
    for (auto& [layer, elements] : dock.get_elements()) for (auto& e : elements)
        if (auto* w=dynamic_cast<bgui::window*>(e.get()); w && w->get_title().get_buffer()==editor::ui::tr("Animação")) window=w;
    ASSERT_NE(window,nullptr);
    ASSERT_TRUE(dock.remove_window(window));
    EXPECT_NO_THROW(panel.update());
    EXPECT_NO_THROW(panel.show());
    EXPECT_NO_THROW(panel.update());
}

TEST_F(AnimationTest, ClipboardPreservesAnimationTracks) {
    ASSERT_TRUE(editor.commit(target.id,clip()));
    editor::ui::entity_clipboard clipboard;
    std::string error;
    ASSERT_TRUE(clipboard.copy(context,error)) << error;
    ASSERT_TRUE(clipboard.paste(context,error)) << error;
    ASSERT_TRUE(context->selected_entity);
    EXPECT_NE(*context->selected_entity,target.id);
    auto copied = registry->get<commons::animation>(*context->selected_entity);
    ASSERT_TRUE(copied);
    EXPECT_EQ(copied->data->tracks,clip().tracks);
}

TEST_F(AnimationTest, TimelineRulerLeavesRoomForKeyframeEditors) {
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    ASSERT_TRUE(editor.commit(target.id,clip()));
    editor::ui::animation_view panel(context);
    panel.build(dock);
    panel.update();
    dock.compute_style();
    dock.process_required_size({1200,800});
    dock.set_final_rect(0,0,1200,800);
    dock.cascade_style();
    dock.on_update();
    bgui::element::begin_arranging();
    dock.arrange();
    bgui::element::end_arranging();
    bgui::text* start = nullptr;
    std::function<void(bgui::layout&)> find = [&](bgui::layout& parent) {
        for (auto& [layer, elements] : parent.get_elements()) for (auto& value : elements) {
            if (auto* label = dynamic_cast<bgui::text*>(value.get()); label && label->get_buffer() == "0 s") start=label;
            if (auto* layout=value->as_layout()) find(*layout);
        }
    };
    find(dock);
    ASSERT_NE(start,nullptr);
    EXPECT_GT(start->get_parent()->processed_height(),0);
    EXPECT_LT(start->get_parent()->processed_height(),32);
}

TEST_F(AnimationTest, LuaChannelsUpdateLivePropertiesWithoutReloadingScript) {
    commons::code script;
    script.file="movement.lua";
    script.properties.push_back({"speed","number",2.0});
    script.estado_lua["properties"] = script.estado_lua.create_table();
    ASSERT_TRUE(commons::write_animation_property(script,"script[movement.lua].speed",5));
    EXPECT_DOUBLE_EQ(std::get<double>(script.properties.front().value),5);
    sol::table table=script.estado_lua["properties"];
    EXPECT_DOUBLE_EQ(table["speed"].get<double>(),5);
}

TEST_F(AnimationTest, HudChannelsFollowStableIdsWhenElementsAreReordered) {
    commons::hud hud;
    auto first=hud.add("text","First");
    auto second=hud.add("text","Second");
    first->id="first"; second->id="second";
    const auto unchanged_width = second->width;
    std::swap(hud.elements[0],hud.elements[1]);
    ASSERT_TRUE(commons::write_animation_property(hud,"elements[first].width",120));
    EXPECT_FLOAT_EQ(first->width,120);
    EXPECT_FLOAT_EQ(second->width,unchanged_width);
}

TEST_F(AnimationTest, CreatesExternalClipAndSceneContainsOnlyPlayerReference) {
    context->project_root=root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Walk",error)) << error;
    auto player=editor.player(target.id);
    ASSERT_TRUE(player);
    EXPECT_EQ(player->clip,"assets/animations/Walk.banim");
    ASSERT_TRUE(std::filesystem::is_regular_file(root/player->clip));
    auto next=*editor.clip(target.id); next.tracks=clip().tracks;
    ASSERT_TRUE(editor.commit(target.id,next));
    ASSERT_TRUE(editor.save(target.id,error)) << error;
    rapidjson::Document component(rapidjson::kObjectType);
    ASSERT_TRUE(player->serialize(component,component.GetAllocator()));
    EXPECT_TRUE(component.HasMember("clip"));
    EXPECT_FALSE(component.HasMember("tracks"));
    auto loaded=commons::load_animation_clip(root/player->clip);
    EXPECT_EQ(loaded->tracks,next.tracks);
}

TEST_F(AnimationTest, SharedClipEditsAreVisibleToAllAssignedEntities) {
    context->project_root=root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Shared",error)) << error;
    auto other=registry->create();
    ASSERT_TRUE(editor.assign(other.id,"assets/animations/Shared.banim",error)) << error;
    EXPECT_EQ(editor.clip(other.id),editor.clip(target.id));
    auto next=*editor.clip(target.id); next.tracks=clip().tracks;
    ASSERT_TRUE(editor.commit(target.id,next));
    EXPECT_EQ(editor.clip(other.id)->tracks,next.tracks);
    ASSERT_TRUE(context->undo());
    EXPECT_TRUE(editor.clip(other.id)->tracks.empty());
}

TEST_F(AnimationTest, RecordingAutomaticallyCreatesTracksForChangedProperties) {
    context->project_root=root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Recorded",error)) << error;
    editor.begin_recording(target.id);
    auto transform=registry->get<commons::transform>(target.id);
    transform->position.x=3; transform->rotation.y=90;
    ASSERT_TRUE(editor.record_changes(target.id,2));
    auto data=editor.clip(target.id);
    ASSERT_EQ(data->tracks.size(),2u);
    for(const auto& track:data->tracks) {
        ASSERT_EQ(track.keys.size(),2u);
        EXPECT_DOUBLE_EQ(track.keys[0].time,0);
        EXPECT_DOUBLE_EQ(track.keys[1].time,2);
    }
    EXPECT_FALSE(editor.record_changes(target.id,2));
    transform->position.x=5;
    ASSERT_TRUE(editor.record_changes(target.id,2));
    auto track=std::find_if(data->tracks.begin(),data->tracks.end(),[](const auto& t){return t.property=="position.x";});
    ASSERT_NE(track,data->tracks.end());
    EXPECT_EQ(track->keys.size(),2u);
    EXPECT_DOUBLE_EQ(track->keys.back().value,5);
}

TEST_F(AnimationTest, RecordingIgnoresPreviewAndCombinesInspectorUndo) {
    context->project_root=root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Undo",error)) << error;
    editor.begin_recording(target.id);
    auto transform=registry->get<commons::transform>(target.id);
    transform->position.x=4;
    context->record_action([transform]{transform->position.x=0;},[transform]{transform->position.x=4;});
    ASSERT_TRUE(editor.record_changes(target.id,2));
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(transform->position.x,0);
    EXPECT_TRUE(editor.clip(target.id)->tracks.empty());
    EXPECT_FALSE(editor.record_changes(target.id,2));
    ASSERT_TRUE(context->redo());
    editor.begin_recording(target.id);
    ASSERT_TRUE(editor.preview(target.id,1));
    EXPECT_FALSE(editor.record_changes(target.id,1));
}

TEST_F(AnimationTest, MissingOrMalformedClipAssignmentPreservesExistingPlayer) {
    context->project_root=root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Original",error)) << error;
    const auto original=editor.clip(target.id);
    EXPECT_FALSE(editor.assign(target.id,"assets/animations/missing.banim",error));
    EXPECT_EQ(editor.clip(target.id),original);
    std::ofstream(root/"bad.banim")<<"not json";
    EXPECT_FALSE(editor.assign(target.id,"bad.banim",error));
    EXPECT_EQ(editor.clip(target.id),original);
    EXPECT_FALSE(editor.assign(target.id,"../outside.banim",error));
}

TEST_F(AnimationTest, SaveRejectsExternalEditsAndKeepsOriginalDiskContents) {
    context->project_root=root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Conflict",error)) << error;
    auto next=*editor.clip(target.id); next.tracks=clip().tracks;
    ASSERT_TRUE(editor.commit(target.id,next));
    const auto path=root/editor.player(target.id)->clip;
    std::ofstream(path)<<"external change";
    EXPECT_FALSE(editor.save(target.id,error));
    EXPECT_EQ(editor::ui::project_files::read(path),"external change");
    EXPECT_TRUE(editor.clip(target.id)->dirty());
}

TEST_F(AnimationTest, ProjectSaveKeepsDirtyAssetAfterUnassigningOrDeletingEntity) {
    context->project_root=root;
    std::string error;
    auto camera=registry->create(); registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry,camera.id);
    persistence.set_animation_assets_provider([this]{return context->animation_assets;});
    ASSERT_TRUE(editor.create(target.id,"Retained",error)) << error;
    const auto path=root/editor.player(target.id)->clip;
    auto next=*editor.clip(target.id); next.tracks=clip().tracks;
    ASSERT_TRUE(editor.commit(target.id,next));
    registry->remove(target.id);
    ASSERT_TRUE(persistence.save((root/"project.bengine").string(),error)) << error;
    EXPECT_EQ(commons::load_animation_clip(path)->tracks,next.tracks);
}

TEST_F(AnimationTest, RecorderCreatesConstantBooleanTracksWithoutChoosingAChannel) {
    context->project_root=root;
    registry->add<commons::renderer>(target);
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Visibility",error)) << error;
    editor.begin_recording(target.id);
    registry->get<commons::renderer>(target.id)->visible=false;
    ASSERT_TRUE(editor.record_changes(target.id,1));
    auto asset=editor.clip(target.id);
    ASSERT_EQ(asset->tracks.size(),1u);
    EXPECT_EQ(asset->tracks.front().property,"visible");
    EXPECT_TRUE(asset->tracks.front().stepped);
    EXPECT_DOUBLE_EQ(*asset->tracks.front().sample(.5),1);
    EXPECT_DOUBLE_EQ(*asset->tracks.front().sample(1),0);
}

TEST_F(AnimationTest, MissingReferencedClipDoesNotReplaceTheCurrentScene) {
    context->project_root=root;
    auto camera=registry->create(); registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry,camera.id);
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Missing",error)) << error;
    ASSERT_TRUE(persistence.save((root/"project.bengine").string(),error)) << error;
    std::filesystem::remove(root/editor.player(target.id)->clip);
    registry->get<commons::transform>(target.id)->position.x=7;
    EXPECT_FALSE(persistence.load((root/"project.bengine").string(),error));
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x,7);
}

TEST_F(AnimationTest, LegacyInlineAnimationMigratesWithoutKeepingCurvesInTheScene) {
    context->project_root=root;
    auto camera=registry->create(); registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry,camera.id);
    ASSERT_TRUE(editor.commit(target.id,clip()));
    EXPECT_TRUE(editor.player(target.id)->clip.empty());
    std::string error;
    ASSERT_TRUE(persistence.save((root/"project.bengine").string(),error)) << error;
    ASSERT_FALSE(editor.player(target.id)->clip.empty());
    EXPECT_TRUE(std::filesystem::is_regular_file(root/editor.player(target.id)->clip));
    rapidjson::Document project;
    const auto project_text=editor::ui::project_files::read(root/"project.bengine");
    project.Parse(project_text.c_str());
    rapidjson::Document scene;
    const auto scene_text=editor::ui::project_files::read(root/project["scene"].GetString());
    scene.Parse(scene_text.c_str());
    const auto& data=scene["entities"][0]["components"]["animation"];
    EXPECT_TRUE(data.HasMember("clip"));
    EXPECT_FALSE(data.HasMember("tracks"));
    EXPECT_EQ(commons::load_animation_clip(root/data["clip"].GetString())->tracks,clip().tracks);
}

TEST_F(AnimationTest, ReloadingAClipPreservesLocalEditsInUndoHistory) {
    context->project_root=root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Reload",error)) << error;
    auto next=*editor.clip(target.id); next.tracks=clip().tracks;
    ASSERT_TRUE(editor.commit(target.id,next));
    auto disk=commons::animation_clip{}; disk.duration=2;
    std::ofstream(editor.clip(target.id)->source_path)<<disk.encode();
    ASSERT_TRUE(editor.reload(target.id,error)) << error;
    EXPECT_TRUE(editor.clip(target.id)->tracks.empty());
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(editor.clip(target.id)->tracks,next.tracks);
    ASSERT_TRUE(editor.save(target.id,error)) << error;
}

TEST_F(AnimationTest, PanelRecordsInspectorChangesWithoutAPropertyPicker) {
    bgui::scoped_interface scope;
    context->project_root=root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id,"Panel",error)) << error;
    auto& dock=bgui::get_layout().add<bgui::dock>();
    editor::ui::animation_view panel(context); panel.build(dock); panel.update();
    bgui::button* record=nullptr;
    std::function<void(bgui::layout&)> find=[&](bgui::layout& parent) {
        for(auto& [layer, elements]:parent.get_elements()) for(auto& value:elements) {
            if(auto* button=dynamic_cast<bgui::button*>(value.get()); button && button->get_label().get_buffer()==editor::ui::tr("● Gravar")) record=button;
            if(auto* layout=value->as_layout()) find(*layout);
        }
    };
    find(dock);
    ASSERT_NE(record,nullptr);
    record->on_released(); bgui::on_update();
    registry->get<commons::transform>(target.id)->position.x=9;
    panel.update();
    auto data=editor.clip(target.id);
    ASSERT_EQ(data->tracks.size(),1u);
    EXPECT_EQ(data->tracks.front().property,"position.x");
    EXPECT_DOUBLE_EQ(data->tracks.front().keys.front().value,9);
    context->is_playing=true; panel.update();
    context->is_playing=false; panel.update();
    registry->get<commons::transform>(target.id)->position.x=10;
    panel.update();
    EXPECT_DOUBLE_EQ(data->tracks.front().keys.front().value,9);
}

TEST_F(AnimationTest, ClipPathAndActionsRemainSeparatedAtEditorPanelWidths) {
    bgui::scoped_interface scope;
    auto& styles = bgui::style_manager::get_instance();
    struct restore_theme {
        bgui::theme previous;
        ~restore_theme() { bgui::style_manager::get_instance().apply_theme(previous); }
    } restore{styles.get_theme()};
    styles.apply_theme(bgui::dark_theme());
    bgui::font font;
    font.ascent = 36;
    font.descent = 10;
    for (char32_t c = 32; c < 256; ++c) {
        bgui::character glyph;
        glyph.size = {24, 46};
        glyph.advance = 24;
        font.chs.emplace(c, glyph);
    }
    bgui::asset_manager::get_instance().store_font("animation-layout-test",
        bgui::font_manager::m_default_resolution, std::move(font));
    auto& dock = bgui::get_layout().add<bgui::dock>();
    ASSERT_TRUE(editor.commit(target.id, clip()));
    editor::ui::animation_view panel(context);
    panel.build(dock);
    panel.update();
    bgui::field* path = nullptr;
    std::vector<bgui::button*> actions;
    std::function<void(bgui::layout&)> find = [&](bgui::layout& parent) {
        for (auto& [layer, elements] : parent.get_elements()) for (auto& value : elements) {
            if (auto* label = dynamic_cast<bgui::text*>(value.get()))
                label->style.visual.font = "animation-layout-test";
            if (auto* field = dynamic_cast<bgui::field*>(value.get()); field && field->get_label().get_buffer() == editor::ui::tr("Clipe"))
                path = field;
            if (auto* button = dynamic_cast<bgui::button*>(value.get()); button &&
                (button->get_label().get_buffer() == editor::ui::tr("Atribuir .banim") ||
                 button->get_label().get_buffer() == editor::ui::tr("Salvar clipe") ||
                 button->get_label().get_buffer() == editor::ui::tr("Recarregar"))) actions.push_back(button);
            if (auto* layout = value->as_layout()) find(*layout);
        }
    };
    find(dock);
    ASSERT_NE(path, nullptr);
    ASSERT_EQ(actions.size(), 3);
    for (int width : {680, 900}) {
        for (int frame = 0; frame < 3; ++frame) {
            dock.compute_style();
            dock.process_required_size({width, 800});
            dock.set_final_rect(0, 0, width, 800);
            dock.cascade_style();
            dock.on_update();
            dock.calculate_content_sizes();
            bgui::element::begin_arranging();
            dock.arrange();
            bgui::element::end_arranging();
        }
        EXPECT_GT(path->get_inputbox().processed_width(), 400);
        for (auto* action : actions) {
            EXPECT_GE(action->processed_y(), path->processed_y() + path->processed_height());
            EXPECT_EQ(action->processed_height(), 22);
            EXPECT_GT(action->processed_width(), action->get_label().processed_width());
            EXPECT_LE(action->processed_x() + action->processed_width(), width);
        }
        for (std::size_t i = 1; i < actions.size(); ++i)
            EXPECT_GE(actions[i]->processed_x(), actions[i-1]->processed_x() + actions[i-1]->processed_width() + 6);
    }
}

TEST_F(AnimationTest, ContinuousPreviewGroupsHistoryAndStopsExtendingAfterUndo) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    registry->get<commons::transform>(target.id)->position.x = 7;
    const auto count = context->undo_stack.size();
    ASSERT_TRUE(editor.preview(target.id, 0, true));
    ASSERT_TRUE(editor.preview(target.id, 1, true));
    ASSERT_TRUE(editor.preview(target.id, 2, true));
    EXPECT_EQ(context->undo_stack.size(), count + 1);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 4);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 7);
    ASSERT_TRUE(context->redo());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 4);
    editor.end_preview();
    ASSERT_TRUE(editor.preview(target.id, 1, true));
    EXPECT_EQ(context->undo_stack.size(), count + 2);
    EXPECT_EQ(editor.clip(target.id)->tracks, clip().tracks);
}

TEST_F(AnimationTest, PanelPreviewPlaysPausesLoopsStopsAndDoesNotRecordKeys) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    auto data = editor.clip(target.id);
    data->duration = 2;
    data->loop = false;
    editor.player(target.id)->speed = 2;
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::animation_view::clock::time_point now{};
    editor::ui::animation_view panel(context, [&] { return now; });
    panel.build(dock); panel.update();
    auto click = [&](const std::string& label) {
        bgui::button* found = nullptr;
        std::function<void(bgui::layout&)> find = [&](bgui::layout& parent) {
            for (auto& [layer, elements] : parent.get_elements()) for (auto& value : elements) {
                if (auto* button = dynamic_cast<bgui::button*>(value.get()); button && button->get_label().get_buffer() == label) found = button;
                if (auto* layout = value->as_layout()) find(*layout);
            }
        };
        find(dock);
        if (!found) return false;
        found->on_released(); bgui::on_update(); panel.update();
        return true;
    };
    auto tick = [&](int milliseconds) { now += std::chrono::milliseconds(milliseconds); panel.update(); };
    ASSERT_TRUE(click(editor::ui::tr("● Gravar")));
    const auto history = context->undo_stack.size();
    ASSERT_TRUE(click(editor::ui::tr("Reproduzir prévia")));
    tick(250);
    EXPECT_DOUBLE_EQ(panel.time(), .5);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 1);
    tick(250);
    EXPECT_EQ(context->undo_stack.size(), history + 1);
    ASSERT_TRUE(click(editor::ui::tr("Pausar prévia")));
    tick(500);
    EXPECT_DOUBLE_EQ(panel.time(), 1);
    ASSERT_TRUE(click(editor::ui::tr("Reproduzir prévia")));
    tick(1000);
    EXPECT_DOUBLE_EQ(panel.time(), 2);
    tick(500);
    EXPECT_DOUBLE_EQ(panel.time(), 2);
    ASSERT_TRUE(click(editor::ui::tr("Reproduzir prévia")));
    EXPECT_DOUBLE_EQ(panel.time(), 0);
    data->loop = true;
    tick(1250);
    EXPECT_DOUBLE_EQ(panel.time(), .5);
    ASSERT_TRUE(click(editor::ui::tr("Parar prévia")));
    EXPECT_DOUBLE_EQ(panel.time(), 0);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 0);
    EXPECT_EQ(data->tracks, clip().tracks);
    ASSERT_TRUE(click(editor::ui::tr("Reproduzir prévia")));
    tick(250);
    ASSERT_TRUE(context->undo());
    panel.update(); tick(500);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 0);
    ASSERT_TRUE(click(editor::ui::tr("Reproduzir prévia")));
    editor.player(target.id)->speed = 0;
    const auto frozen = panel.time();
    tick(500);
    EXPECT_DOUBLE_EQ(panel.time(), frozen);
    editor.player(target.id)->speed = 2;
    context->is_playing = true; panel.update();
    context->is_playing = false; panel.update(); tick(500);
    EXPECT_DOUBLE_EQ(panel.time(), frozen);
    ASSERT_TRUE(click(editor::ui::tr("Reproduzir prévia")));
    context->locked_entities.insert(target.id); panel.update();
    context->locked_entities.clear(); context->select_entity(target.id); panel.update(); tick(500);
    EXPECT_DOUBLE_EQ(panel.time(), frozen);
    ASSERT_TRUE(click(editor::ui::tr("Reproduzir prévia")));
    context->selected_entity = registry->create().id; panel.update(); tick(500);
    EXPECT_DOUBLE_EQ(panel.time(), 0);
    context->selected_entity = target.id; panel.update();
    EXPECT_DOUBLE_EQ(panel.time(), frozen);
    ASSERT_TRUE(click(editor::ui::tr("Reproduzir prévia")));
    registry->remove<commons::animation>(target.id);
    EXPECT_NO_THROW(panel.update());
    EXPECT_NO_THROW(tick(500));
}

TEST_F(AnimationTest, ContinuousPreviewValidatesTimeAndComponentIdentity) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    ASSERT_TRUE(editor.preview(target.id, 1, true));
    const auto history = context->undo_stack.size();
    EXPECT_FALSE(editor.preview(target.id, std::numeric_limits<double>::quiet_NaN(), true));
    EXPECT_FALSE(editor.preview(target.id, -1, true));
    EXPECT_FALSE(editor.preview(target.id, 6, true));
    EXPECT_EQ(context->undo_stack.size(), history);
    registry->add<commons::transform>(target);
    auto replacement = registry->get<commons::transform>(target.id);
    replacement->position.x = 8;
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(replacement->position.x, 8);
    ASSERT_TRUE(context->redo());
    EXPECT_FLOAT_EQ(replacement->position.x, 8);
    registry->remove<commons::transform>(target.id);
    EXPECT_FALSE(editor.preview(target.id, 2, true));
}

TEST_F(AnimationTest, MovingKeysSortsWithoutLosingValuesAndSupportsUndo) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    auto asset = editor.clip(target.id);
    const auto original = asset->tracks;
    const auto history = context->undo_stack.size();
    EXPECT_FALSE(editor.move_key(target.id, 0, 0, 2));
    EXPECT_FALSE(editor.move_key(target.id, 0, 0, -1));
    EXPECT_FALSE(editor.move_key(target.id, 0, 0, std::numeric_limits<double>::infinity()));
    EXPECT_FALSE(editor.move_key(target.id, 1, 0, 1));
    EXPECT_EQ(context->undo_stack.size(), history);
    ASSERT_TRUE(editor.move_key(target.id, 0, 0, 3));
    EXPECT_EQ(asset->tracks.front().keys, (std::vector<commons::animation_key>{{2,4},{3,0}}));
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(asset->tracks, original);
    ASSERT_TRUE(context->redo());
    EXPECT_DOUBLE_EQ(asset->tracks.front().keys.back().time, 3);
}

TEST_F(AnimationTest, TimelineDragCommitsOnceOnRelease) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::animation_view panel(context); panel.build(dock); panel.update();
    std::vector<bgui::element*> plots;
    std::function<void(bgui::layout&)> find = [&](bgui::layout& parent) {
        for (auto& [layer, elements] : parent.get_elements()) for (auto& value : elements) {
            if (value->type == "animation-timeline") plots.push_back(value.get());
            if (auto* nested = value->as_layout()) find(*nested);
        }
    };
    find(dock);
    ASSERT_EQ(plots.size(), 2u);
    auto* track = plots.back();
    track->set_final_rect(0, 0, 1000, 40);
    const auto history = context->undo_stack.size();
    auto& io = bgui::get_context();
    io.m_mouse_position = {0, 20}; track->on_clicked(); track->on_pressed();
    io.m_mouse_position = {200, 20}; track->set_drag({200, 0});
    panel.update();
    EXPECT_EQ(context->undo_stack.size(), history);
    EXPECT_DOUBLE_EQ(editor.clip(target.id)->tracks.front().keys.front().time, 0);
    track->on_released();
    EXPECT_EQ(context->undo_stack.size(), history + 1);
    EXPECT_DOUBLE_EQ(editor.clip(target.id)->tracks.front().keys.front().time, 1);
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(editor.clip(target.id)->tracks, clip().tracks);
}

TEST_F(AnimationTest, RuntimeCommandsPauseSeekStopAndRespectAutoplay) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    auto player = editor.player(target.id); player->autoplay = false;
    double dt = 1;
    commons::animation_system system([&] { return dt; });
    system.update(registry);
    EXPECT_FALSE(player->is_playing());
    ASSERT_TRUE(player->play()); system.update(registry); system.update(registry);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 2);
    ASSERT_TRUE(player->pause()); system.update(registry); system.update(registry);
    EXPECT_FALSE(player->is_playing());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 2);
    ASSERT_TRUE(player->seek(2)); system.update(registry);
    EXPECT_DOUBLE_EQ(player->playback_time(), 2);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 4);
    ASSERT_TRUE(player->stop()); system.update(registry);
    EXPECT_DOUBLE_EQ(player->playback_time(), 0);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 0);
    EXPECT_FALSE(player->seek(-1)); EXPECT_FALSE(player->set_speed(101));
    registry->remove<commons::animation>(target.id);
    EXPECT_FALSE(player->play()); EXPECT_FALSE(player->pause()); EXPECT_FALSE(player->is_playing());
}

TEST_F(AnimationTest, RuntimeCrossFadeInterpolatesAndRejectsInvalidPathsWithoutMutation) {
    context->project_root = root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id, "Source", error)) << error;
    auto source = clip(); source.duration = 2; source.loop = false;
    ASSERT_TRUE(editor.commit(target.id, source));
    auto destination = source;
    destination.tracks.front().keys = {{0,10},{2,10}};
    destination.tracks.push_back({commons::transform::mask, "position.y", false, {{0,10}}});
    registry->get<commons::transform>(target.id)->position.y = 4;
    std::ofstream(root / "assets/animations/Target.banim") << destination.encode();
    auto player = editor.player(target.id);
    double dt = .5;
    commons::animation_system system([&] { return dt; });
    system.update(registry);
    EXPECT_FALSE(player->cross_fade("../escape.banim", 1));
    EXPECT_FALSE(player->cross_fade("assets/animations/missing.banim", 1));
    EXPECT_FALSE(player->cross_fade("assets/animations/Target.banim", -1));
    ASSERT_TRUE(player->cross_fade("assets/animations/Target.banim", 1));
    system.update(registry); // source at .5 s, weight 0
    EXPECT_TRUE(player->is_blending());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 1);
    ASSERT_TRUE(player->pause()); system.update(registry); system.update(registry);
    EXPECT_TRUE(player->is_blending()); EXPECT_FALSE(player->is_playing());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 1);
    ASSERT_TRUE(player->play());
    system.update(registry); // source at 1 s, weight .5
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 6);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.y, 7);
    system.update(registry);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 10);
    EXPECT_FALSE(player->is_blending());
    EXPECT_EQ(player->clip, "assets/animations/Source.banim");
    EXPECT_EQ(player->data->tracks, source.tracks);
    ASSERT_TRUE(player->cross_fade("assets/animations/Target.banim", 0));
    system.update(registry);
    EXPECT_FALSE(player->is_blending());
}

TEST_F(AnimationTest, CrossFadeHandlesDiscreteMissingAndReplacedTargetsAndInterruption) {
    context->project_root = root;
    std::string error;
    ASSERT_TRUE(editor.create(target.id, "Blend", error)) << error;
    registry->add<commons::sound_player>(target);
    auto source = clip();
    source.tracks.push_back({commons::sound_player::mask, "looping", true, {{0,0}}});
    ASSERT_TRUE(editor.commit(target.id, source));
    auto destination = source;
    destination.tracks.front().keys = {{0,10}};
    destination.tracks.back().keys = {{0,1}};
    std::ofstream(root / "assets/animations/Discrete.banim") << destination.encode();
    destination.tracks.front().keys = {{0,20}};
    std::ofstream(root / "assets/animations/Interrupted.banim") << destination.encode();
    auto player = editor.player(target.id);
    double dt = .5;
    commons::animation_system system([&] { return dt; });
    system.update(registry);
    ASSERT_TRUE(player->cross_fade("assets/animations/Discrete.banim", 1));
    system.update(registry);
    EXPECT_FALSE(registry->get<commons::sound_player>(target.id)->looping);
    system.update(registry);
    EXPECT_TRUE(registry->get<commons::sound_player>(target.id)->looping);
    const auto before = registry->get<commons::transform>(target.id)->position.x;
    ASSERT_TRUE(player->cross_fade("assets/animations/Interrupted.banim", 1));
    system.update(registry);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, before);
    registry->add<commons::sound_player>(target);
    system.update(registry);
    EXPECT_FALSE(registry->get<commons::sound_player>(target.id)->looping);
    registry->remove<commons::transform>(target.id);
    EXPECT_NO_THROW(system.update(registry));
    EXPECT_FALSE(player->is_blending());
    // Replaced components become normal live destinations after blending ends.
    system.update(registry);
    EXPECT_TRUE(registry->get<commons::sound_player>(target.id)->looping);
}

TEST_F(AnimationTest, SelectionRoundTripRestoresCursorAndRecordingWithoutCapturingOtherEntity) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    const auto other = registry->create();
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::animation_view::clock::time_point now{};
    editor::ui::animation_view panel(context, [&] { return now; });
    panel.build(dock); panel.update();
    const auto click = [&](const std::string& label) {
        bgui::button* found = nullptr;
        std::function<void(bgui::layout&)> visit = [&](bgui::layout& layout) {
            for (auto& [layer, children] : layout.get_elements()) for (auto& child : children) {
                if (auto* button = dynamic_cast<bgui::button*>(child.get()); button && button->get_label().get_buffer() == editor::ui::tr(label)) found = button;
                if (auto* nested = child->as_layout()) visit(*nested);
            }
        };
        visit(dock);
        if (!found) return false;
        found->on_released(); bgui::on_update(); panel.update(); return true;
    };
    ASSERT_TRUE(click("Reproduzir prévia"));
    now += std::chrono::milliseconds(500); panel.update();
    ASSERT_TRUE(click("Pausar prévia"));
    const double cursor = panel.time();
    ASSERT_GT(cursor, 0);
    ASSERT_TRUE(click("● Gravar"));
    context->select_entity(other.id); panel.update();
    EXPECT_DOUBLE_EQ(panel.time(), 0);
    registry->get<commons::transform>(other.id)->position.x = 42;
    panel.update();
    context->select_entity(target.id); panel.update();
    EXPECT_DOUBLE_EQ(panel.time(), cursor);
    registry->get<commons::transform>(target.id)->position.x = 7;
    panel.update();
    const auto data = editor.clip(target.id);
    const auto& keys = data->tracks.front().keys;
    EXPECT_TRUE(std::any_of(keys.begin(), keys.end(), [&](const auto& key) { return key.time == cursor && key.value == 7; }));
}

TEST_F(AnimationTest, ImportsExternalClipWithoutOverwritingAndRejectsMalformedInput) {
    context->project_root = root;
    const auto source = root / "Walk.banim";
    std::ofstream(source) << clip().encode();
    std::string error;
    ASSERT_TRUE(editor.import_clip(target.id, source, error)) << error;
    const auto first = editor.player(target.id)->clip;
    EXPECT_EQ(first, "assets/animations/Walk.banim");
    EXPECT_EQ(editor.clip(target.id)->tracks, clip().tracks);
    ASSERT_TRUE(editor.import_clip(target.id, source, error)) << error;
    EXPECT_NE(editor.player(target.id)->clip, first);
    const auto assigned = editor.player(target.id)->clip;
    std::ofstream(source) << "invalid";
    EXPECT_FALSE(editor.import_clip(target.id, source, error));
    EXPECT_EQ(editor.player(target.id)->clip, assigned);
    EXPECT_EQ(commons::load_animation_clip(root / first)->tracks, clip().tracks);
}

namespace {
template<class T, class Predicate>
T* find_animation_widget(bgui::element& root, Predicate predicate) {
    if (auto* value = dynamic_cast<T*>(&root); value && predicate(*value)) return value;
    if (auto* layout = root.as_layout())
        for (auto& [layer, children] : layout->get_elements()) for (auto& child : children)
            if (auto* found = find_animation_widget<T>(*child, predicate)) return found;
    return nullptr;
}
}
TEST_F(AnimationTest, TimelineScrubbingKeepsWidgetsAndGroupsHistoryWithoutRecordingPreview) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::animation_view panel(context); panel.build(dock); panel.update();
    auto* plot = find_animation_widget<bgui::element>(dock, [](auto& value) { return value.type == "animation-timeline"; });
    auto* time = find_animation_widget<bgui::field>(dock, [](auto& field) { return field.get_label().get_buffer() == editor::ui::tr("Tempo (s)"); });
    auto* record = find_animation_widget<bgui::button>(dock, [](auto& button) { return button.get_label().get_buffer() == editor::ui::tr("● Gravar"); });
    ASSERT_NE(plot, nullptr); ASSERT_NE(time, nullptr); ASSERT_NE(record, nullptr);
    record->on_released(); bgui::on_update(); panel.update();
    ASSERT_EQ(find_animation_widget<bgui::field>(dock, [](auto& field) { return field.get_label().get_buffer() == editor::ui::tr("Tempo (s)"); }), time);
    plot->set_final_rect(0, 0, 1000, 40);
    const auto history = context->undo_stack.size();
    auto& io = bgui::get_context();
    io.m_mouse_position = {200,30}; plot->on_clicked(); panel.update();
    EXPECT_DOUBLE_EQ(panel.time(), 1);
    io.m_mouse_position = {300,30}; plot->set_drag({100,0}); panel.update();
    EXPECT_DOUBLE_EQ(panel.time(), 1.5);
    plot->on_released(); panel.update();
    EXPECT_EQ(context->undo_stack.size(), history + 1);
    EXPECT_EQ(editor.clip(target.id)->tracks, clip().tracks);
    EXPECT_EQ(find_animation_widget<bgui::element>(dock, [](auto& value) { return value.type == "animation-timeline"; }), plot);
    EXPECT_EQ(find_animation_widget<bgui::field>(dock, [](auto& field) { return field.get_label().get_buffer() == editor::ui::tr("Tempo (s)"); }), time);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 3);
}

TEST_F(AnimationTest, TimelineScrollsHorizontallyAndZoomPreservesTheCanvas) {
    ASSERT_TRUE(editor.commit(target.id, clip()));
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::animation_view panel(context); panel.build(dock); panel.update();
    auto* scroll = find_animation_widget<bgui::linear>(dock, [](auto& value) { return value.has_class("animation-timeline-scroll"); });
    auto* canvas = find_animation_widget<bgui::linear>(dock, [](auto& value) { return value.has_class("animation-timeline-content"); });
    ASSERT_NE(scroll, nullptr); ASSERT_NE(canvas, nullptr);
    scroll->compute_style(); scroll->cascade_style();
    scroll->process_required_size({420,260}); scroll->set_final_rect(0,0,420,260);
    bgui::element::begin_arranging(); scroll->arrange(); bgui::element::end_arranging();
    auto& io = bgui::get_context(); io.m_mouse_position = {200,100}; io.m_scroll_delta_x = -3;
    scroll->on_update();
    EXPECT_GT(scroll->get_horizontal_scroll_offset(), 0);
    EXPECT_FLOAT_EQ(io.m_scroll_delta_x, 0);
    const auto width = canvas->style.layout.size->x;
    auto* zoom = find_animation_widget<bgui::button>(dock, [](auto& button) { return button.get_label().get_buffer() == "+"; });
    ASSERT_NE(zoom, nullptr); zoom->on_released(); bgui::on_update(); panel.update();
    EXPECT_EQ(find_animation_widget<bgui::linear>(dock, [](auto& value) { return value.has_class("animation-timeline-content"); }), canvas);
    EXPECT_GT(canvas->style.layout.size->x, width);
}

TEST_F(AnimationTest, CutsceneTracksInterpolateAndReplaceDuplicateTimes) {
    editor::ui::cutscene_property_track track{
        target.id, commons::transform::mask, "position.x", false, {{0, 0}, {2, 4}}};
    ASSERT_TRUE(track.sample(1));
    EXPECT_DOUBLE_EQ(*track.sample(1), 2);
    track.insert({2, 8});
    EXPECT_EQ(track.keys.size(), 2u);
    EXPECT_DOUBLE_EQ(*track.sample(2), 8);
    EXPECT_THROW(track.insert({-1, 0}), std::invalid_argument);
}

TEST_F(AnimationTest, CutsceneSerializationValidatesPropertyAndAudioTimelines) {
    editor::ui::cutscene_asset asset;
    asset.duration = 4;
    asset.restore_on_finish = true;
    asset.property_tracks.push_back({target.id, commons::transform::mask, "position.x", false, {{0, 0}, {4, 8}}});
    asset.audio_tracks.push_back({"assets/audio/intro.wav", 1, 2, .5, .5, .75});
    rapidjson::Document document(rapidjson::kObjectType);
    ASSERT_TRUE(asset.serialize(document, document.GetAllocator()));
    editor::ui::cutscene_asset loaded;
    ASSERT_TRUE(loaded.analyze(document));
    EXPECT_EQ(loaded.property_tracks, asset.property_tracks);
    EXPECT_EQ(loaded.audio_tracks, asset.audio_tracks);
    ASSERT_EQ(loaded.object_tracks.size(), 1u);
    EXPECT_EQ(loaded.object_tracks.front().entity, target.id);
    EXPECT_TRUE(loaded.restore_on_finish);

    document["audio_tracks"][0]["fade_in"].SetDouble(2);
    EXPECT_FALSE(loaded.analyze(document));
    EXPECT_EQ(loaded.audio_tracks, asset.audio_tracks);
    document["audio_tracks"][0]["fade_in"].SetDouble(.5);
    document["property_tracks"][0]["entity"].SetUint(0);
    EXPECT_FALSE(loaded.analyze(document));
    document["property_tracks"][0]["entity"].SetUint(target.id);
    document["audio_tracks"][0]["clip"].SetString("../outside.wav", document.GetAllocator());
    EXPECT_FALSE(loaded.analyze(document));
}

TEST_F(AnimationTest, CutsceneAssetsRoundTripAndRefuseExternalChanges) {
    const auto path = editor::ui::cutscene_asset_path(root, "assets/cutscenes/intro.bcutscene");
    editor::ui::cutscene_asset asset;
    asset.source_path = path;
    asset.restore_on_finish = true;
    asset.property_tracks.push_back({target.id, commons::transform::mask, "position.x", false, {{0, 1}}});
    asset.audio_tracks.push_back({"assets/audio/intro.wav", 0, 2, .25, .5, .8});
    std::string error;
    ASSERT_TRUE(editor::ui::save_cutscene_asset(asset, error)) << error;
    auto loaded = editor::ui::load_cutscene_asset(path);
    EXPECT_EQ(loaded->property_tracks, asset.property_tracks);
    EXPECT_EQ(loaded->audio_tracks, asset.audio_tracks);
    EXPECT_EQ(loaded->restore_on_finish, asset.restore_on_finish);

    std::ofstream(path, std::ios::trunc) << "{}";
    asset.duration = 8;
    EXPECT_FALSE(editor::ui::save_cutscene_asset(asset, error));
    EXPECT_NE(error.find("changed on disk"), std::string::npos);
}

TEST_F(AnimationTest, CutscenePanelSurvivesClosingAndReopening) {
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::cutscene_view panel(context);
    panel.build(dock);
    panel.update();
    bgui::window* window = nullptr;
    for (auto& [layer, elements] : dock.get_elements()) for (auto& element : elements)
        if (auto* candidate = dynamic_cast<bgui::window*>(element.get());
            candidate && candidate->get_title().get_buffer() == editor::ui::tr("Cutscene"))
            window = candidate;
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(dock.remove_window(window));
    EXPECT_NO_THROW(panel.update());
    EXPECT_NO_THROW(panel.show());
    EXPECT_NO_THROW(panel.update());
}

TEST_F(AnimationTest, CutsceneRecordingAutomaticallyCapturesChangedPropertiesFromMultipleEntities) {
    context->project_root = root;
    auto other = registry->create();
    auto now = editor::ui::cutscene_view::clock::time_point{};
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::cutscene_view panel(context, [&] { return now; });
    panel.build(dock);
    panel.update();
    const auto click = [&](const std::string& label) {
        auto* button = find_animation_widget<bgui::button>(dock, [&](auto& value) {
            return value.get_label().get_buffer() == editor::ui::tr(label);
        });
        if (!button) return false;
        button->on_released();
        bgui::on_update();
        panel.update();
        return true;
    };

    ASSERT_TRUE(click("Criar cutscene"));
    const auto history_before_recording = context->undo_stack.size();
    ASSERT_TRUE(click("● Gravar"));
    registry->get<commons::transform>(target.id)->position.x = 3.f;
    registry->get<commons::transform>(other.id)->position.x = 7.f;
    now += std::chrono::seconds(1);
    panel.update();
    ASSERT_TRUE(click("■ Gravando"));
    EXPECT_EQ(context->undo_stack.size(), history_before_recording + 1);
    ASSERT_TRUE(click("Salvar"));

    const auto saved = editor::ui::load_cutscene_asset(root / "assets/cutscenes/intro.bcutscene");
    ASSERT_EQ(saved->property_tracks.size(), 2u);
    const auto track_for = [&](std::uint32_t id) -> const editor::ui::cutscene_property_track* {
        const auto found = std::find_if(saved->property_tracks.begin(), saved->property_tracks.end(),
            [&](const auto& track) {
                return track.entity == id && track.component == commons::transform::mask &&
                    track.property == "position.x";
            });
        return found == saved->property_tracks.end() ? nullptr : &*found;
    };
    for (const auto [id, value] : {std::pair{target.id, 3.}, std::pair{other.id, 7.}}) {
        const auto* track = track_for(id);
        ASSERT_NE(track, nullptr);
        ASSERT_EQ(track->keys.size(), 2u);
        EXPECT_DOUBLE_EQ(track->keys.front().time, 0.);
        EXPECT_DOUBLE_EQ(track->keys.front().value, 0.);
        EXPECT_DOUBLE_EQ(track->keys.back().time, 1.);
        EXPECT_DOUBLE_EQ(track->keys.back().value, value);
    }
}

TEST_F(AnimationTest, CutsceneTimelineMovesPropertyKeyframesByDragging) {
    context->project_root = root;
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::cutscene_view panel(context);
    panel.build(dock);
    panel.update();
    const auto click = [&](const std::string& label) {
        auto* button = find_animation_widget<bgui::button>(dock, [&](auto& value) {
            return value.get_label().get_buffer() == editor::ui::tr(label);
        });
        if (!button) return false;
        button->on_released();
        bgui::on_update();
        panel.update();
        return true;
    };
    ASSERT_TRUE(click("Criar cutscene"));
    ASSERT_TRUE(click("Adicionar trilha"));
    ASSERT_TRUE(click("Adicionar chave no cursor"));

    auto* ruler = find_animation_widget<bgui::element>(dock, [](const auto& value) {
        return value.type == "cutscene-timeline-lane";
    });
    ASSERT_NE(ruler, nullptr);
    ruler->set_final_rect(0, 0, 1000, 32);
    auto& input = bgui::get_context();
    input.m_mouse_position = {200, 16};
    ruler->on_clicked();
    ASSERT_TRUE(click("Adicionar chave no cursor"));

    std::vector<bgui::element*> lanes;
    std::function<void(bgui::layout&)> find_lanes = [&](bgui::layout& layout) {
        for (auto& [layer, children] : layout.get_elements()) for (auto& child : children) {
            if (child->type == "cutscene-timeline-lane") lanes.push_back(child.get());
            if (auto* nested = child->as_layout()) find_lanes(*nested);
        }
    };
    find_lanes(dock);
    ASSERT_EQ(lanes.size(), 3u);
    for (auto* lane : lanes) {
        auto* row = lane->get_parent();
        ASSERT_NE(row, nullptr);
        auto* header = find_animation_widget<bgui::text>(*row, [](auto&) { return true; });
        ASSERT_NE(header, nullptr);
        EXPECT_FALSE(header->is_wrap_enabled());
        const auto& siblings = row->get_elements().at(bgui::layer::base);
        ASSERT_EQ(siblings.size(), 2u);
        EXPECT_EQ(siblings.back().get(), lane);
        EXPECT_EQ(siblings.front()->style.layout.size_mode.value()[0], bgui::mode::pixel);
    }
    auto* track_lane = lanes.back();
    track_lane->set_final_rect(0, 0, 1000, 32);
    input.m_mouse_position = {0, 16};
    track_lane->on_clicked();
    input.m_mouse_position = {400, 16};
    track_lane->set_drag({400, 0});
    track_lane->on_released();
    panel.update();
    ASSERT_TRUE(click("Salvar"));

    const auto saved = editor::ui::load_cutscene_asset(root / "assets/cutscenes/intro.bcutscene");
    ASSERT_EQ(saved->property_tracks.size(), 1u);
    ASSERT_EQ(saved->property_tracks.front().keys.size(), 2u);
    EXPECT_DOUBLE_EQ(saved->property_tracks.front().keys.front().time, 1);
    EXPECT_DOUBLE_EQ(saved->property_tracks.front().keys.back().time, 2);
}

TEST_F(AnimationTest, CutsceneTimelineZoomsAndAdvancesPlayheadDynamically) {
    context->project_root = root;
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    auto now = editor::ui::cutscene_view::clock::time_point{};
    editor::ui::cutscene_view panel(context, [&] { return now; });
    panel.build(dock);
    panel.update();
    const auto click = [&](const std::string& label) {
        auto* button = find_animation_widget<bgui::button>(dock, [&](auto& value) {
            return value.get_label().get_buffer() == label;
        });
        if (!button) return false;
        button->on_released();
        bgui::on_update();
        panel.update();
        return true;
    };
    ASSERT_TRUE(click(editor::ui::tr("Criar cutscene")));
    auto* canvas = find_animation_widget<bgui::linear>(dock, [](auto& value) {
        return value.has_class("cutscene-timeline-canvas");
    });
    ASSERT_NE(canvas, nullptr);
    auto* time_ruler = find_animation_widget<bgui::linear>(dock, [](auto& value) {
        return value.has_class("cutscene-time-ruler");
    });
    ASSERT_NE(time_ruler, nullptr);
    const float initial_width = canvas->style.layout.size->x;
    ASSERT_TRUE(click("+"));
    EXPECT_GT(canvas->style.layout.size->x, initial_width);
    EXPECT_EQ(time_ruler->style.layout.size->x, canvas->style.layout.size->x);
    auto* scroll = find_animation_widget<bgui::linear>(dock, [](auto& value) {
        return value.has_class("cutscene-timeline-scroll");
    });
    ASSERT_NE(scroll, nullptr);
    scroll->compute_style();
    scroll->cascade_style();
    scroll->process_required_size({420, 310});
    scroll->set_final_rect(0, 0, 420, 310);
    bgui::element::begin_arranging();
    scroll->arrange();
    bgui::element::end_arranging();
    auto& input = bgui::get_context();
    input.m_mouse_position = {200, 100};
    input.m_scroll_delta_x = -3;
    scroll->on_update();
    EXPECT_GT(scroll->get_horizontal_scroll_offset(), 0);
    EXPECT_FLOAT_EQ(input.m_scroll_delta_x, 0);

    auto* ruler = find_animation_widget<bgui::element>(dock, [](auto& value) {
        return value.has_class("cutscene-ruler");
    });
    ASSERT_NE(ruler, nullptr);
    ruler->set_final_rect(0, 0, 1000, 25);
    input.m_mouse_position = {0, 12};
    ruler->on_clicked();
    input.m_mouse_position = {500, 12};
    ruler->set_drag({500, 0});
    EXPECT_NEAR(panel.time(), 2.5, .001);
    ruler->on_released();

    ASSERT_TRUE(click("|◀"));
    ASSERT_TRUE(click("▶"));
    EXPECT_TRUE(panel.playing());
    now += std::chrono::milliseconds(750);
    panel.update();
    EXPECT_NEAR(panel.time(), .75, .001);
    now += std::chrono::seconds(10);
    panel.update();
    EXPECT_DOUBLE_EQ(panel.time(), 5.);
    EXPECT_FALSE(panel.playing());
}

TEST_F(AnimationTest, CutscenePlaybackSamplesPausesAndRestoresTrackedState) {
    const auto path = root / "assets/cutscenes/runtime.bcutscene";
    editor::ui::cutscene_asset asset;
    asset.duration = 2.;
    asset.restore_on_finish = true;
    asset.property_tracks.push_back({target.id, commons::transform::mask, "position.x", false,
        {{0., 0.}, {2., 4.}}});
    asset.object_tracks.push_back({target.id, 0., 2.});
    asset.source_path = path;
    std::string error;
    ASSERT_TRUE(editor::ui::save_cutscene_asset(asset, error)) << error;
    registry->get<commons::transform>(target.id)->position.x = 9.f;
    editor::ui::cutscene_system player(root, [] { return 0.; });
    ASSERT_TRUE(player.play("assets/cutscenes/runtime.bcutscene", registry)) << player.last_error();
    player.update(registry, 1.);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 2.f);
    ASSERT_TRUE(player.pause());
    player.update(registry, .5);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 2.f);
    ASSERT_TRUE(player.resume());
    player.update(registry, 1.);
    EXPECT_FALSE(player.is_playing());
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 9.f);
}

TEST_F(AnimationTest, CutscenePanelPlayPauseAndStopPreviewLiveProperties) {
    context->project_root = root;
    registry->get<commons::transform>(target.id)->position.x = 9.f;
    const auto path = root / "assets/cutscenes/preview.bcutscene";
    editor::ui::cutscene_asset asset;
    asset.duration = 2.;
    asset.restore_on_finish = true;
    asset.property_tracks.push_back({target.id, commons::transform::mask, "position.x", false,
        {{0., 0.}, {2., 4.}}});
    asset.object_tracks.push_back({target.id, 0., 2.});
    asset.source_path = path;
    std::string error;
    ASSERT_TRUE(editor::ui::save_cutscene_asset(asset, error)) << error;

    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    auto now = editor::ui::cutscene_view::clock::time_point{};
    editor::ui::cutscene_view panel(context, [&] { return now; });
    panel.build(dock);
    panel.update();
    auto* path_input = find_animation_widget<bgui::inputbox>(dock, [](const auto&) { return true; });
    ASSERT_NE(path_input, nullptr);
    path_input->set_buffer("assets/cutscenes/preview.bcutscene");
    const auto click = [&](const std::string& label) {
        auto* button = find_animation_widget<bgui::button>(dock, [&](auto& value) {
            return value.get_label().get_buffer() == label;
        });
        if (!button) return false;
        button->on_released();
        bgui::on_update();
        panel.update();
        return true;
    };
    ASSERT_TRUE(click(editor::ui::tr("Abrir")));
    ASSERT_TRUE(click("▶"));
    now += std::chrono::seconds(1);
    panel.update();
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 2.f);
    ASSERT_TRUE(click("❚❚"));
    now += std::chrono::seconds(1);
    panel.update();
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 2.f);
    ASSERT_TRUE(click("▶"));
    now += std::chrono::milliseconds(500);
    panel.update();
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 3.f);
    ASSERT_TRUE(click("|◀"));
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(target.id)->position.x, 9.f);
}

TEST_F(AnimationTest, CutscenePlaybackDoesNotWriteOrRestoreReplacedComponents) {
    const auto path = root / "assets/cutscenes/replaced.bcutscene";
    editor::ui::cutscene_asset asset;
    asset.duration = 1.;
    asset.restore_on_finish = true;
    asset.property_tracks.push_back({target.id, commons::transform::mask, "position.x", false,
        {{0., 0.}, {1., 10.}}});
    asset.object_tracks.push_back({target.id, 0., 1.});
    asset.source_path = path;
    std::string error;
    ASSERT_TRUE(editor::ui::save_cutscene_asset(asset, error)) << error;
    editor::ui::cutscene_system player(root, [] { return 0.; });
    ASSERT_TRUE(player.play("assets/cutscenes/replaced.bcutscene", registry)) << player.last_error();
    registry->remove<commons::transform>(target.id);
    registry->add<commons::transform>(target);
    auto replacement = registry->get<commons::transform>(target.id);
    replacement->position.x = 30.f;
    player.update(registry, .5);
    EXPECT_FLOAT_EQ(replacement->position.x, 30.f);
    ASSERT_TRUE(player.stop());
    EXPECT_FLOAT_EQ(replacement->position.x, 30.f);
}

TEST_F(AnimationTest, CutsceneObjectLaneCanBeResizedAndMoved) {
    context->project_root = root;
    bgui::scoped_interface scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::cutscene_view panel(context);
    panel.build(dock);
    panel.update();
    const auto click = [&](const std::string& label) {
        auto* button = find_animation_widget<bgui::button>(dock, [&](auto& value) {
            return value.get_label().get_buffer() == editor::ui::tr(label);
        });
        if (!button) return false;
        button->on_released();
        bgui::on_update();
        panel.update();
        return true;
    };
    ASSERT_TRUE(click("Criar cutscene"));
    ASSERT_TRUE(click("Adicionar trilha"));
    const auto find_lanes = [&] {
        std::vector<bgui::element*> lanes;
        std::function<void(bgui::layout&)> visit = [&](bgui::layout& layout) {
            for (auto& [layer, children] : layout.get_elements()) for (auto& child : children) {
                if (child->type == "cutscene-timeline-lane") lanes.push_back(child.get());
                if (auto* nested = child->as_layout()) visit(*nested);
            }
        };
        visit(dock);
        return lanes;
    };
    auto lanes = find_lanes();
    ASSERT_EQ(lanes.size(), 3u);
    const auto toggle_object = [&](bgui::element* lane) {
        auto* toggle = find_animation_widget<bgui::button>(*lane->get_parent(), [](auto&) { return true; });
        if (!toggle) return false;
        toggle->on_released();
        bgui::on_update();
        panel.update();
        return true;
    };
    ASSERT_TRUE(toggle_object(lanes[1]));
    lanes = find_lanes();
    ASSERT_EQ(lanes.size(), 2u);
    ASSERT_TRUE(toggle_object(lanes[1]));
    lanes = find_lanes();
    ASSERT_EQ(lanes.size(), 3u);
    auto* object_lane = lanes[1];
    object_lane->set_final_rect(0, 0, 1000, 32);
    auto& input = bgui::get_context();
    input.m_mouse_position = {1000, 16};
    object_lane->on_clicked();
    input.m_mouse_position = {600, 16};
    object_lane->set_drag({600, 0});
    object_lane->on_released();
    panel.update();

    lanes = find_lanes();
    ASSERT_EQ(lanes.size(), 3u);
    object_lane = lanes[1];
    object_lane->set_final_rect(0, 0, 1000, 32);
    input.m_mouse_position = {100, 16};
    object_lane->on_clicked();
    input.m_mouse_position = {200, 16};
    object_lane->set_drag({200, 0});
    object_lane->on_released();
    panel.update();
    ASSERT_TRUE(click("Salvar"));
    const auto saved = editor::ui::load_cutscene_asset(root / "assets/cutscenes/intro.bcutscene");
    ASSERT_EQ(saved->object_tracks.size(), 1u);
    EXPECT_NEAR(saved->object_tracks.front().start, .5, 1.e-9);
    EXPECT_NEAR(saved->object_tracks.front().duration, 3., 1.e-9);
}

TEST_F(AnimationTest, CutsceneAudioFadeTracksUseRuntimeTransportAndCleanUp) {
    const auto path = root / "assets/cutscenes/audio.bcutscene";
    editor::ui::cutscene_asset asset;
    asset.duration = 2.;
    asset.audio_tracks.push_back({"assets/audio/intro.wav", 0., 1., .5, .25, 1., target.id});
    asset.source_path = path;
    std::string error;
    ASSERT_TRUE(editor::ui::save_cutscene_asset(asset, error)) << error;
    registry->get<commons::transform>(target.id)->position.x = 5.f;
    editor::ui::cutscene_system player(root, [] { return 0.; });
    ASSERT_TRUE(player.play("assets/cutscenes/audio.bcutscene", registry)) << player.last_error();
    player.update(registry, .25);
    std::uint32_t audio_id{};
    registry->cada<commons::sound_player>([&](const auto id) {
        if (id != target.id) audio_id = id;
    });
    ASSERT_NE(audio_id, 0u);
    EXPECT_NEAR(registry->get<commons::sound_player>(audio_id)->volume, .5, 1.e-6);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(audio_id)->get_position().x, 5.f);
    ASSERT_TRUE(player.pause());
    player.update(registry, .25);
    EXPECT_NEAR(registry->get<commons::sound_player>(audio_id)->volume, .5, 1.e-6);
    ASSERT_TRUE(player.resume());
    registry->get<commons::transform>(target.id)->position.x = 7.f;
    player.update(registry, .25);
    EXPECT_FLOAT_EQ(registry->get<commons::sound_player>(audio_id)->volume, 1.f);
    EXPECT_FLOAT_EQ(registry->get<commons::transform>(audio_id)->get_position().x, 7.f);
    ASSERT_TRUE(player.stop());
    EXPECT_FALSE(registry->is_alive(audio_id));
}
