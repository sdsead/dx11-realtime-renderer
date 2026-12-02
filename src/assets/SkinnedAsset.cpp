#include "assets/SkinnedAsset.hpp"
#include <fstream>
#include <cmath>
#include <stdexcept>
#include <cstring>

namespace {
template <class T> T Read(std::ifstream& file) {
    T value{};
    if (!file.read(reinterpret_cast<char*>(&value), sizeof(value))) {
        throw std::runtime_error("Truncated rig cache");
    }

    return value;
}

template <class T> std::vector<T> Array(std::ifstream& file, std::size_t count) {
    std::vector<T> values(count);
    if (!file.read(reinterpret_cast<char*>(values.data()), count * sizeof(T))) {
        throw std::runtime_error("Truncated rig array");
    }

    return values;
}
} // namespace

bool LoadSkinnedAsset(const std::filesystem::path& path, std::size_t material_count, SkinnedAsset& asset,
                      std::string& error) {
    // 读取本项目离线生成的HRSKIN01缓存，不是在运行时直接解析VRM/PMX。
    // 按结构体原始字节读取，因此大小、字段顺序必须与缓存生成端一致。
    static_assert(sizeof(SkinnedVertex) == 76 && sizeof(RigNode) == 68 && sizeof(RigPalette) == 68,
                  "Rig cache ABI");
    try {
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            throw std::runtime_error("Cannot open rig cache");
        }

        char magic[8];
        if (!file.read(magic, 8) || std::memcmp(magic, "HRSKIN01", 8)) {
            throw std::runtime_error("Wrong rig cache format");
        }

        const auto header = Array<std::uint32_t>(file, 10);
        if (header[0] != 1 || header[1] > 512 || header[2] > 256 || !header[3] || header[3] > 1000000 ||
            !header[4] || header[4] > 3000000 || !header[5] || header[5] > 256 || header[6] > 128 ||
            header[7] > 128) {
            throw std::runtime_error("Unsupported rig cache counts");
        }

        SkinnedAsset loaded;
        loaded.head = header[8];
        loaded.neck = header[9];
        loaded.display = Read<DirectX::XMFLOAT4X4>(file);
        loaded.nodes = Array<RigNode>(file, header[1]);
        loaded.palette = Array<RigPalette>(file, header[2]);
        loaded.vertices = Array<SkinnedVertex>(file, header[3]);
        loaded.indices = Array<std::uint32_t>(file, header[4]);

        for (std::size_t i = 0; i < header[5]; ++i) {
            const auto range = Array<std::uint32_t>(file, 3);
            if (range[0] > loaded.indices.size() || range[1] > loaded.indices.size() - range[0] ||
                range[2] >= material_count) {
                throw std::runtime_error("Invalid rig draw range");
            }

            loaded.ranges.push_back({range[0], range[1], range[2]});
        }

        for (std::size_t i = 0; i < header[6]; ++i) {
            auto count = Read<std::uint32_t>(file);
            if (count > 64) {
                throw std::runtime_error("Unsupported hair chain");
            }

            HairChain chain;
            chain.stiffness = Read<float>(file);
            chain.gravity = Read<float>(file);
            chain.drag = Read<float>(file);
            chain.hit_radius = Read<float>(file);
            chain.gravity_direction = Read<DirectX::XMFLOAT3>(file);
            chain.nodes = Array<std::uint32_t>(file, count);
            loaded.chains.push_back(std::move(chain));
        }

        loaded.colliders = Array<HairCollider>(file, header[7]);
        if (loaded.head >= loaded.nodes.size() || loaded.neck >= loaded.nodes.size()) {
            throw std::runtime_error("Invalid head/neck node");
        }

        for (const auto& p : loaded.palette) {
            if (p.node >= loaded.nodes.size()) {
                throw std::runtime_error("Invalid palette node");
            }
        }

        for (auto index : loaded.indices) {
            if (index >= loaded.vertices.size()) {
                throw std::runtime_error("Invalid rig vertex index");
            }
        }

        for (const auto& v : loaded.vertices) {
            float sum = 0;
            for (int i = 0; i < 4; ++i) {
                if (v.skin.joints[i] >= loaded.palette.size() || !std::isfinite(v.skin.weights[i]) ||
                    v.skin.weights[i] < 0) {
                    throw std::runtime_error("Invalid skin weights");
                }

                sum += v.skin.weights[i];
            }

            if (std::abs(sum - 1) > 1e-4f) {
                throw std::runtime_error("Skin weights not normalized");
            }
        }

        for (const auto& chain : loaded.chains) {
            for (auto node : chain.nodes) {
                if (node >= loaded.nodes.size()) {
                    throw std::runtime_error("Invalid spring node");
                }
            }
        }

        for (const auto& collider : loaded.colliders) {
            if (collider.node >= loaded.nodes.size()) {
                throw std::runtime_error("Invalid collider node");
            }
        }
        // 骨骼、索引和归一化权重校验完成后才提交，失败保留调用方原资源。
        asset = std::move(loaded);
        error.clear();
        return true;
    } catch (const std::runtime_error& e) {
        error = path.string() + ": " + e.what();
        return false;
    }
}
