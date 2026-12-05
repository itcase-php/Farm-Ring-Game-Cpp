#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <vector>
#include <raylib.h>

namespace farm {
    //只管理本窗口的GPU资源，生命周期必须短于Raylib图形上下文
    class AssetStore {
    public:
        AssetStore() = default;
        ~AssetStore();
        AssetStore(const AssetStore&) = delete;
        AssetStore& operator=(const AssetStore&) = delete;
        void Load(const std::filesystem::path& root);
        Texture2D texture(const std::string& name) const { return a_textures.at(name); }
        Font artFont() const { return a_artFont; }
        Font chineseFont() const { return a_chineseFont; }
        const std::vector<std::string>& fruitNames() const { return a_fruitNames; }
        const std::vector<std::string>& carNames() const { return a_carNames; }
        const std::string& roadName() const { return a_roadName; }
        int textureCount() const { return static_cast<int>(a_textures.size()); }
    private:
        Font LoadBundledFont(const std::filesystem::path& path, bool chinese);
        std::map<std::string, Texture2D> a_textures; //按运行名查找纹理，不把GPU对象放入核心模型
        Font a_artFont{}, a_chineseFont{};
        std::vector<std::string> a_fruitNames, a_carNames;
        std::string a_roadName;
    };
}
