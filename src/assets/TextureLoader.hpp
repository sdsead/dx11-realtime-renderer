#pragma once

#include <filesystem>
#include <string>

#include <d3d11.h>
#include <wrl/client.h>

bool LoadWicTexture(ID3D11Device* device, const std::filesystem::path& path,
                    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& texture_view, std::string& error);
