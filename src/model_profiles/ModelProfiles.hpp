#pragma once
#include <string>

// VRoid 半身展示与骨骼资源；默认角色和各调用点共用同一份适配信息。
namespace ModelProfiles {
inline constexpr char portrait_id[] = "vroid-girl";
inline constexpr wchar_t portrait_id_wide[] = L"vroid-girl";
inline constexpr char portrait_model[] = "vroid-girl/portrait/model.obj";
inline constexpr wchar_t portrait_skin[] = L"assets/gallery/vroid-girl/hair/character.skin";

inline bool SupportsPortrait(const std::string& id) {
    return id == portrait_id;
}
}
