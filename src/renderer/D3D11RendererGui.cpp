#include "renderer/D3D11Renderer.hpp"
#include "model_profiles/ModelProfiles.hpp"
#include "model_profiles/CharacterPresets.hpp"
#include "app/DisplaySettings.hpp"
#include "imgui.h"
#include <commdlg.h>
#include <algorithm>
#include <cmath>

namespace {
bool ChooseObj(HWND owner, std::filesystem::path& path) {
    wchar_t filename[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = L"OBJ model (*.obj)\0*.obj\0All files\0*.*\0";
    dialog.lpstrFile = filename;
    dialog.nMaxFile = 32768;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (!GetOpenFileNameW(&dialog)) {
        return false;
    }

    path = filename;
    return true;
}
}

void D3D11Renderer::DrawControls(UINT width, UINT height) {
    ImGui::SetNextWindowPos(ImVec2(12 * gui_dpi_scale_, 12 * gui_dpi_scale_), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(420 * gui_dpi_scale_, 520 * gui_dpi_scale_), ImGuiCond_FirstUseEver);
    ImGui::Begin("DX11 Toon Studio");
    ImGui::Text("%.1f FPS | GPU %.3f ms", ImGui::GetIO().Framerate, gpu_ms_);
    if (!content_error_.empty()) {
        ImGui::TextWrapped("%s", content_error_.c_str());
    }
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * .58f);
    if (ImGui::BeginTabBar("main_tabs")) {
        if (ImGui::BeginTabItem("Scene")) {
            DrawSceneTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Look")) {
            DrawLookTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Quality")) {
            DrawQualityTab(width, height);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Character")) {
            DrawCharacterTab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopItemWidth();
    ImGui::End();
    DrawDebugWindow(width, height);
}

void D3D11Renderer::DrawSceneTab() {
    // 用临时选项发起切换，加载失败时不要让UI先把当前场景状态改掉。
    int scene = scene_selection_;
    if (ImGui::Combo("Scene", &scene, "Village + Warrior\0Original robot\0Custom OBJ\0Asset Gallery\0")) {
        if (scene == 2 && custom_model_path_.empty()) {
            std::filesystem::path path;
            if (ChooseObj(window_, path)) {
                LoadCustomModel(path);
            }
        } else {
            auto requested = CurrentContent();
            requested.scene = scene;
            SelectContent(requested);
        }
    }

    if (ImGui::Button("Open OBJ...")) {
        std::filesystem::path path;
        if (ChooseObj(window_, path)) {
            LoadCustomModel(path);
        }
    }

    if (scene_selection_ == 3 && !gallery_entries_.empty()) {
        const auto& entry = gallery_entries_[gallery_selection_];
        ImGui::Text("%zu models | %s", gallery_entries_.size(), entry.category.c_str());

        if (ImGui::BeginCombo("Model", entry.label.c_str())) {
            for (size_t i = 0; i < gallery_entries_.size(); ++i) {
                const auto& model = gallery_entries_[i];
                if (ImGui::Selectable(model.label.c_str(),
                                      i == static_cast<size_t>(gallery_selection_))) {
                    auto requested = CurrentContent();
                    requested.gallery = static_cast<int>(i);
                    SelectContent(requested);
                }
            }

            ImGui::EndCombo();
        }

        if (ModelProfiles::SupportsPortrait(entry.id)) {
            bool portrait = portrait_;
            if (ImGui::Checkbox("Portrait framing", &portrait)) {
                auto requested = CurrentContent();
                requested.portrait = portrait;

                if (!portrait) {
                    requested.animated = false;
                }

                SelectContent(requested);
            }
        }
    }

    ImGui::Text("Objects %zu | Triangles %zu", render_objects_.size(), scene_triangles_);
    ImGui::Text("Materials %zu | Textures %zu", scene_materials_, scene_textures_);

    if (ImGui::Button("Reset camera")) {
        ResetCamera();
    }
}

void D3D11Renderer::DrawLookTab() {
    const char* names[] = {"Material default", "Toon", "Blinn-Phong", "Studio", "Stylized PBR"};
    int strategy = shading_override_ + 1;

    if (ImGui::Combo("Shading [F9]", &strategy, names, 5)) {
        shading_override_ = strategy - 1;
        showcase_preset_ = -1;
    }

    if (shading_override_ < 0) {
        ImGui::Checkbox("Default Toon [F2]", &toon_);
    }

    if (scene_selection_ == 3 && !gallery_entries_.empty()) {
        if (const auto* preset = FindCharacterPreset(gallery_entries_[gallery_selection_].id)) {
            ImGui::TextWrapped("Character preset: %s", preset->label);
            if (ImGui::Button("Use character materials + key light")) {
                shading_override_ = -1;
                light_direction_ = preset->light_direction;
                showcase_preset_ = -1;
            }

            if (shading_override_ >= 0) {
                ImGui::TextWrapped("Global Shading overrides the character's material strategy.");
            }
        }
    }

    ImGui::Checkbox("Material textures", &material_textures_enabled_);
    if (IsPortrait()) {
        ImGui::Checkbox("Studio backdrop / lighting", &studio_enabled_);
    }

    ImGui::BeginDisabled(shading_override_ == static_cast<int>(MaterialShading::Pbr));
    ImGui::SliderFloat("Legacy highlights", &highlight_strength_, 0, 2);
    ImGui::EndDisabled();
    ImGui::DragFloat3("Light direction", &light_direction_.x, .1f, -20, 20);

    if (light_direction_.x * light_direction_.x + light_direction_.y * light_direction_.y +
            light_direction_.z * light_direction_.z <
        .01f) {
        light_direction_ = {7, -12, 8};
    }

    ImGui::BeginDisabled(!NeedsHdr());
    ImGui::SliderFloat("PBR light strength", &light_strength_, .1f, 12);
    ImGui::SliderFloat("HDR exposure", &exposure_, .1f, 4);
    ImGui::Checkbox("Environment lighting (IBL)", &environment_enabled_);
    if (environment_enabled_) {
        ImGui::SliderFloat("Environment diffuse", &environment_strength_, 0, 2);
        ImGui::SliderFloat("Environment reflection", &reflection_strength_, 0, 2);
    }
    if (ImGui::TreeNode("Advanced lighting")) {
        ImGui::SliderFloat("PBR stylization", &pbr_style_, 0, 1);
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("1 preserves character shading; 0 uses continuous direct lighting.");
        }
        ImGui::TreePop();
    }
    ImGui::EndDisabled();
    ImGui::Text("HDR: %s", NeedsHdr() ? "ACES after resolve" : "off");

    if (ImGui::TreeNode("Per-material settings")) {
        if (showcase_ && !render_objects_.empty()) {
            static int object_index = 0;
            static int material_index = 0;
            object_index = std::clamp(object_index, 0, static_cast<int>(render_objects_.size()) - 1);
            ImGui::SliderInt("Object", &object_index, 0, static_cast<int>(render_objects_.size()) - 1);
            auto& object = render_objects_[object_index];
            ImGui::ColorEdit3("Base color", &object.color.x);
            auto& materials = model_materials_[object.mesh_index].materials;
            auto* edited = &fallback_material_;

            if (!materials.empty()) {
                material_index = std::clamp(material_index, 0, static_cast<int>(materials.size()) - 1);
                if (ImGui::BeginCombo("Material", materials[material_index].name.c_str())) {
                    for (int i = 0; i < static_cast<int>(materials.size()); ++i) {
                        if (ImGui::Selectable(materials[i].name.c_str(), i == material_index)) {
                            material_index = i;
                        }
                    }

                    ImGui::EndCombo();
                }

                edited = &materials[material_index];
            }

            ImGui::Checkbox("Follow scene shading", &edited->follow_scene);
            int selected = static_cast<int>(edited->shading);

            if (ImGui::Combo("Material shader", &selected, "Toon\0Blinn-Phong\0Studio\0PBR\0")) {
                edited->shading = static_cast<MaterialShading>(selected);
                edited->follow_scene = false;
            }
            // 按实际生效的策略禁用旋钮；全局覆盖时逐材质选择不会立即生效。
            ImGui::BeginDisabled(ShadingFor(*edited) != MaterialShading::Pbr);
            ImGui::SliderFloat("Metallic", &edited->metallic, 0, 1);
            ImGui::SliderFloat("Roughness", &edited->roughness, .045f, 1);
            ImGui::EndDisabled();
            const auto effective = ShadingFor(*edited);
            ImGui::BeginDisabled(effective != MaterialShading::Pbr &&
                                 effective != MaterialShading::Studio);
            ImGui::ColorEdit3("Shade color", &edited->studio.shade.x);
            ImGui::SliderFloat("Shade softness", &edited->studio.params.y, .02f, 1);
            ImGui::SliderFloat("Fill strength", &edited->studio.params.z, 0, .6f);
            ImGui::SliderFloat("Rim strength", &edited->studio.params.w, 0, .2f);
            ImGui::EndDisabled();
            ImGui::Text("Effective: %s", ShaderManager::Name(ShadingFor(*edited)));

            if (shading_override_ >= 0) {
                ImGui::TextWrapped("Choose Material default to enable individual material strategies.");
            }
        } else {
            ImGui::ColorEdit3("Base color", base_color_);
        }

        ImGui::TreePop();
    }

    ImGui::Separator();
    ImGui::Checkbox("Outline [F4]", &outlines_);
    if (outlines_) {
        ImGui::SliderFloat("Outline width", &outline_width_, .001f, .05f);
    }
}

void D3D11Renderer::DrawQualityTab(UINT width, UINT height) {
    const DisplaySettings::Size sizes[] = {{1280, 720}, {1920, 1080}, {2560, 1440}};
    const char* labels[] = {"720p", "1080p", "1440p"};
    const char* selected = "Custom window size";

    for (int i = 0; i < 3; ++i) {
        if (width == sizes[i].width && height == sizes[i].height) {
            selected = labels[i];
        }
    }

    if (ImGui::BeginCombo("Output size", selected)) {
        for (int i = 0; i < 3; ++i) {
            if (ImGui::Selectable(labels[i], selected == labels[i])) {
                DisplaySettings::ResizeClient(window_, sizes[i]);
            }
        }

        ImGui::EndCombo();
    }
    // 输出尺寸改变窗口像素数；SSAA则改变内部缓冲尺寸，需要同步重建AO资源。
    int aa = static_cast<int>(taa_enabled_ ? AAMode::TAA : (ssaa_enabled_ ? AAMode::SSAA : AAMode::None));
    if (ImGui::Combo("Anti-aliasing", &aa, "None\0SSAA 2x dimensions\0TAA (rigid motion)\0") &&
        !SetAAMode(static_cast<AAMode>(aa))) {
        content_error_ = "Unable to change anti-aliasing.";
    }

    if (taa_enabled_) {
        ImGui::TextWrapped("TAA supports camera and rigid motion with a static pose.");
    }

    ImGui::Checkbox("SSAO [F7]", &ssao_enabled_);
    if (ssao_enabled_) {
        ImGui::SliderFloat("AO radius", &ssao_settings_.radius, .05f, 1);
        ImGui::SliderFloat("AO strength", &ssao_settings_.strength, 0, 1);
        ImGui::SliderFloat("AO bias", &ssao_settings_.bias, 0, .05f);
    }
    ImGui::Checkbox("PCF shadows [F5]", &shadows_);
}

void D3D11Renderer::DrawCharacterTab() {
    const bool supports = scene_selection_ == 3 && !gallery_entries_.empty() &&
                          ModelProfiles::SupportsPortrait(gallery_entries_[gallery_selection_].id);

    if (!supports) {
        ImGui::TextWrapped("This model is static. Hair animation is available for the VRoid character.");
    } else {
        bool animated = hair_mode_;
        if (ImGui::Checkbox("Dynamic character (hair)", &animated)) {
            auto requested = CurrentContent();
            requested.animated = animated;
            SelectContent(requested);
        }

        if (IsHairActive()) {
            if (ImGui::Checkbox("Hair physics", &physics_enabled_)) {
                spring_->Reset(*skeleton_);
            }

            ImGui::Checkbox("Automatic head turn", &auto_head_);
            ImGui::BeginDisabled(auto_head_);
            ImGui::SliderFloat("Head yaw", &head_yaw_degrees_, -35, 35);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!auto_head_);
            ImGui::SliderFloat("Turn amplitude", &head_range_, 0, 30);
            ImGui::EndDisabled();
            ImGui::Checkbox("Pause hair simulation", &hair_paused_);
            if (physics_enabled_) {
                ImGui::Checkbox("Hair collisions", &spring_settings_.collision);
                ImGui::SliderFloat("Hair stiffness", &spring_settings_.stiffness, .2f, 3);
                ImGui::SliderFloat("Hair damping", &spring_settings_.drag, .25f, 2);
                ImGui::SliderFloat("Hair gravity", &spring_settings_.gravity, 0, 2);
            }

            if (ImGui::Button("Reset hair")) {
                current_head_yaw_ = auto_head_ ? 0 : head_yaw_degrees_;
                skeleton_->BeginPose(DirectX::XMConvertToRadians(current_head_yaw_));
                spring_->Reset(*skeleton_);
                hair_accumulator_ = hair_time_ = 0;
                skinned_mesh_.UploadPose(context_.Get(), skeleton_->Palette());
            }

            ImGui::Text("60 Hz | %zu chains | %zu segments", rig_asset_.chains.size(),
                        spring_->Segments().size());
        }
    }
}

void D3D11Renderer::DrawDebugWindow(UINT width, UINT height) {
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 12 * gui_dpi_scale_,
                                  12 * gui_dpi_scale_),
                            ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowSize(ImVec2(400 * gui_dpi_scale_, 520 * gui_dpi_scale_), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Renderer Debug", nullptr, ImGuiWindowFlags_NoMove)) {
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * .58f);
        if (ImGui::CollapsingHeader("Performance", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextWrapped("%s", adapter_name_);
            ImGui::Text("Output %ux%u | Internal %ux%u", width, height, ssaa_.Width(), ssaa_.Height());
            ImGui::Text("GPU frame %.3f ms", latest_profile_.gpu);
            ImGui::Text("CPU submit %.3f | Present %.3f ms", latest_profile_.cpu_submit, latest_profile_.present);
            const char* passes[] = {
                "Setup / backdrop", "Shadow",      "Temporal geometry", "AO geometry", "AO evaluate + filter",
                "Main + outline",   "TAA resolve", "Resolve / ACES",    "GUI"};
            for (size_t i = 0; i < 9; ++i) {
                ImGui::Text("%s: %.3f ms", passes[i], latest_profile_.passes[i]);
            }

            ImGui::TextWrapped("Asynchronous GPU timestamps. Main includes interleaved outlines. Present is "
                               "separate from CPU submission.");
        }
        if (ImGui::CollapsingHeader("TAA")) {
            if (ImGui::Button("Open TAA laboratory")) {
                ApplyShowcasePreset(ShowcasePreset::TemporalAA);
            }
            if (taa_enabled_) {
                ImGui::TextWrapped("TAA uses a static pose. Camera and whole-object motion are supported.");
                int view = static_cast<int>(temporal_debug_);

                if (ImGui::Combo("TAA view", &view, "Resolved\0Velocity\0Linear depth\0History rejection\0")) {
                    temporal_debug_ = static_cast<TaaDebugView>(view);
                }

                ImGui::SliderFloat("History weight", &taa_settings_.history_weight, 0, .97f);
                ImGui::SliderFloat("Depth tolerance", &taa_settings_.depth_tolerance, .001f, .05f, "%.3f");
                ImGui::Checkbox("Neighborhood clipping", &taa_settings_.neighborhood_clip);

                if (ImGui::Button("Reset TAA history")) {
                    ResetTemporalHistory("manual");
                }

                ImGui::Text("History %u frames | Resets %u", taa_.Frames(), temporal_resets_);
                ImGui::TextWrapped("Last reset: %s", temporal_reset_reason_.c_str());
            }

            if (temporal_demo_) {
                int motion = static_cast<int>(temporal_motion_);
                if (ImGui::Combo("Test motion", &motion,
                                 "Static\0Camera orbit\0Rigid character\0Moving occluder\0")) {
                    temporal_motion_ = static_cast<TemporalMotion>(motion);
                    temporal_time_ = 0;
                    camera_yaw_ = temporal_camera_yaw_;
                    ResetTemporalHistory("motion changed");
                }
            }
        }
        if (ImGui::CollapsingHeader("Visualization")) {
            ImGui::Checkbox("Wireframe [F1]", &wireframe_);
            ImGui::Checkbox("UV texture [F3]", &show_uv_debug_texture_);
            int mode = static_cast<int>(debug_view_);
            ImGui::Combo("Debug [F6]", &mode, "Shaded\0Normals\0UV\0AO\0");
            debug_view_ = mode;
            ImGui::TextWrapped("W/S: distance | RMB: orbit\nA/D/Q/E: pan | R: reset");
            if (IsHairActive()) {
                ImGui::Checkbox("Hair bones/colliders", &hair_debug_);
            }
        }
        ImGui::PopItemWidth();
    }
    ImGui::End();
}
