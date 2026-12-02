#include "renderer/D3D11Renderer.hpp"
#include "model_profiles/ModelProfiles.hpp"
#include <algorithm>

bool D3D11Renderer::EnsureGallery() {
    // 资源相对exe定位，不依赖VS或命令行启动时的工作目录。
    if (!gallery_entries_.empty()) {
        return true;
    }

    wchar_t executable[MAX_PATH]{};
    GetModuleFileNameW(nullptr, executable, MAX_PATH);
    return LoadGalleryCatalog(std::filesystem::path(executable).parent_path() / L"assets/gallery",
                              gallery_entries_, content_error_);
}

D3D11Renderer::ContentSelection D3D11Renderer::CurrentContent() const {
    return {scene_selection_, gallery_selection_, portrait_, hair_mode_, custom_model_path_};
}

void D3D11Renderer::ClearHairState() {
    // 先释放持有资源引用的模拟器/骨架，防止换成静态模型后沿用旧姿态。
    spring_.reset();
    skeleton_.reset();
    skinned_mesh_ = SkinnedMesh{};
    rig_asset_ = SkinnedAsset{};
    hair_accumulator_ = hair_time_ = 0;
    current_head_yaw_ = head_yaw_degrees_ = 0;
    hair_paused_ = hair_debug_ = false;
}

bool D3D11Renderer::SelectContent(ContentSelection requested) {
    // 所有内容切换共用此入口：先校验并整理依赖，再尝试建立新场景。
    content_error_.clear();
    if (requested.scene < 0 || requested.scene > 3) {
        content_error_ = "Unknown scene.";
        return false;
    }

    if (requested.scene == 3) {
        if (!EnsureGallery()) {
            return false;
        }

        if (requested.gallery < 0 || requested.gallery >= static_cast<int>(gallery_entries_.size())) {
            content_error_ = "Unknown gallery model.";
            return false;
        }
    }
    // 当前只有VRoid半身资源具备骨骼；普通模型不能仅靠打开开关获得动画。
    const bool character = requested.scene == 3 &&
                           ModelProfiles::SupportsPortrait(gallery_entries_[requested.gallery].id);
    if (!character) {
        requested.portrait = requested.animated = false;
    }

    if (requested.animated) {
        requested.portrait = true;
    }

    if (requested.scene == 2 && !std::filesystem::is_regular_file(requested.custom_model)) {
        content_error_ = "Choose an existing OBJ file first.";
        return false;
    }

    const bool disable_taa = requested.animated && taa_enabled_;
    auto next_ssaa = ssaa_;
    auto next_ssao = ssao_;

    if (disable_taa && (!next_ssaa.Resize(context_.Get(), static_cast<UINT>(viewport_.Width),
                                          static_cast<UINT>(viewport_.Height), false, true, false) ||
                        !next_ssao.Resize(context_.Get(), next_ssaa.Width(), next_ssaa.Height()))) {
        content_error_ = "Unable to change anti-aliasing.";
        return false;
    }
    // CreateScene读取这些成员；若资源准备失败，恢复选项，保留旧场景供继续使用。
    const auto previous = CurrentContent();
    const bool previous_showcase = showcase_;
    scene_selection_ = requested.scene;
    gallery_selection_ = requested.gallery;
    portrait_ = requested.portrait;
    hair_mode_ = requested.animated;
    custom_model_path_ = requested.custom_model;

    if (!CreateScene()) {
        scene_selection_ = previous.scene;
        gallery_selection_ = previous.gallery;
        portrait_ = previous.portrait;
        hair_mode_ = previous.animated;
        custom_model_path_ = previous.custom_model;
        showcase_ = previous_showcase;

        if (content_error_.empty()) {
            content_error_ = "Unable to load content; the previous scene is retained.";
        }

        return false;
    }

    if (disable_taa) {
        next_ssaa.SetHdrOutput(NeedsHdr());
        ssaa_ = std::move(next_ssaa);
        ssao_ = std::move(next_ssao);
        ssaa_enabled_ = false;
        taa_enabled_ = false;
    }

    temporal_demo_ = false;
    temporal_base_transforms_.clear();
    temporal_previous_worlds_.clear();
    ResetTemporalHistory("content changed");
    showcase_preset_ = -1;
    return true;
}

bool D3D11Renderer::ApplyShowcasePreset(ShowcasePreset preset) {
    // 内容加载成功后再恢复对应画质/光照基准；重选同一预设也能重置调节项。
    if (preset < ShowcasePreset::CharacterPbr || preset >= ShowcasePreset::Count) {
        return false;
    }

    auto requested = CurrentContent();
    requested.scene = preset == ShowcasePreset::Village ? 0 : (preset == ShowcasePreset::Robot ? 1 : 3);
    requested.portrait = preset <= ShowcasePreset::Portrait || preset == ShowcasePreset::TemporalAA;
    requested.animated = preset <= ShowcasePreset::CharacterStudio;

    if (requested.scene == 3) {
        if (!EnsureGallery()) {
            return false;
        }

        const auto found =
            std::find_if(gallery_entries_.begin(), gallery_entries_.end(), [](const GalleryEntry& entry) {
                return ModelProfiles::SupportsPortrait(entry.id);
            });
        if (found == gallery_entries_.end()) {
            content_error_ = "The character resource is missing.";
            return false;
        }

        requested.gallery = static_cast<int>(found - gallery_entries_.begin());
    }

    if (!SelectContent(requested)) {
        return false;
    }

    shading_override_ = (preset == ShowcasePreset::CharacterPbr || preset == ShowcasePreset::TemporalAA)
                            ? static_cast<int>(MaterialShading::Pbr)
                            : -1;
    toon_ = studio_enabled_ = material_textures_enabled_ = outlines_ = shadows_ = ssao_enabled_ = true;
    wireframe_ = show_uv_debug_texture_ = false;
    debug_view_ = 0;
    physics_enabled_ = auto_head_ = true;
    head_range_ = 20;
    spring_settings_ = SpringSettings{};
    highlight_strength_ = exposure_ = 1;
    light_strength_ = 3.5f;
    fallback_material_ = GpuMaterial{};
    environment_enabled_ = true;
    environment_strength_ = .4f;
    reflection_strength_ = .8f;
    pbr_style_ = 1.f;
    ssao_settings_ = requested.portrait ? SsaoSettings{.15f, .015f, .35f} : SsaoSettings{};

    if (preset == ShowcasePreset::TemporalAA) {
        taa_settings_ = TaaSettings{};
        temporal_motion_ = TemporalMotion::Static;
        temporal_debug_ = TaaDebugView::Resolved;
        temporal_time_ = 0;
        temporal_camera_yaw_ = camera_yaw_;

        if (!AddTemporalOccluder()) {
            content_error_ = "Unable to create the temporal occluder.";
            return false;
        }

        temporal_base_transforms_.clear();
        for (const auto& object : render_objects_) {
            temporal_base_transforms_.push_back(object.transform);
        }

        physics_enabled_ = auto_head_ = false;
    }

    if (gui_ready_) {
        if (!SetAAMode(preset == ShowcasePreset::TemporalAA ? AAMode::TAA : AAMode::SSAA)) {
            content_error_ = "Unable to restore SSAA.";
            return false;
        }
    } else {
        ssaa_enabled_ = true;
    }

    temporal_demo_ = preset == ShowcasePreset::TemporalAA;
    showcase_preset_ = static_cast<int>(preset);
    return true;
}

bool D3D11Renderer::LoadCustomModel(const std::filesystem::path& path) {
    auto requested = CurrentContent();
    requested.scene = 2;
    requested.custom_model = path;
    return SelectContent(requested);
}
