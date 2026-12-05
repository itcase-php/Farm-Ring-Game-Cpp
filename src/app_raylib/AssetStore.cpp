#include "AssetStore.hpp"
#include "CanvasLayout.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace farm {
    namespace {
        std::vector<unsigned char> ReadBytes(const std::filesystem::path& path) {
            //filesystem在Windows使用宽字符路径，随后从内存解码，避免中文目录被窄字符fopen误读
            std::ifstream stream(path, std::ios::binary);
            if (!stream) throw std::runtime_error("Cannot read asset: " + path.u8string());
            return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
        }
    }

    AssetStore::~AssetStore() {
        for (const auto& item : a_textures) UnloadTexture(item.second);
        if (a_artFont.texture.id) UnloadFont(a_artFont);
        if (a_chineseFont.texture.id) UnloadFont(a_chineseFont);
    }

    Font AssetStore::LoadBundledFont(const std::filesystem::path& path, bool chinese) {
        auto bytes = ReadBytes(path);
        std::vector<int> codepoints;
        for (int code = 32; code <= 126; ++code) codepoints.push_back(code);
        if (chinese) {
            //预览用字集中加载，正式玩法增加文案时同步补字，不在每一帧重新生成字体图集
            const char* text = u8"环形农场收集区停车场候车位入口出口引道道具待接入原始素材预览已选中点击水果检查缩放方向键切换窗口退出全屏飞碟机械爪车辆置换扩位保留主循环后续阶段官方中文字体第一步画面确认未发车蓝绿红黄大小载量道路同色收集顺时针无障碍空间颜色资源完整静态参考图构图前方有车阻挡已满等待驶出当前不能或续跑请选择未锁定的水果取消该颜色在内圈没有可用目标后续阶段开放已用完暂无当前进度已保留按恢复没有可用的发车续跑或道具目标已全部收集通关失败点击这里重新开始已暂停继续任意处蔬，：、下两交依次充至个次数再";
            const char* seedText=u8"·×→、。一上下不与两个中交亮仍件任位余依保候借停充全关具内再农出击分列则判前剩力动区单卡即原及发取口只可右合同名后向启吸回圈在场处复外多完定尾局已并库度延开当形待必态恒恢意或才扩扫拖择按挡换掠接收放救数整新方无时普暂最有未末本机束条果标格械次段每水没沿法波测消清渡满点爪片猜环用画留的盘目碟离秒空等结继续绿置胜能自至色获落蔬行补要规览触试该请负跑跨身车轨载辆过运这进选逐途通速道部释重量锁闭阻随集露静预颗颜额飞驶高，：；";
            const char* audioText=u8"音频设备静音乐已开启尚侧心为以且互得牌解计除游戏仅叭喇左弹搭效更档槽现表距轻锚";
            int audioCount=0;int* audioPoints=LoadCodepoints(audioText,&audioCount);
            codepoints.insert(codepoints.end(),audioPoints,audioPoints+audioCount);UnloadCodepoints(audioPoints);
            int seedCount=0;int* seedPoints=LoadCodepoints(seedText,&seedCount);
            codepoints.insert(codepoints.end(),seedPoints,seedPoints+seedCount);UnloadCodepoints(seedPoints);
            int count = 0;
            int* extra = LoadCodepoints(text, &count);
            codepoints.insert(codepoints.end(), extra, extra + count);
            UnloadCodepoints(extra);
            std::sort(codepoints.begin(), codepoints.end());
            codepoints.erase(std::unique(codepoints.begin(), codepoints.end()), codepoints.end());
        }
        Font font = LoadFontFromMemory(path.extension().string().c_str(), bytes.data(),
            static_cast<int>(bytes.size()), 48, codepoints.data(), static_cast<int>(codepoints.size()));
        if (!IsFontValid(font) || font.texture.id == GetFontDefault().texture.id)
            throw std::runtime_error("Bundled font failed: " + path.u8string());
        SetTextureFilter(font.texture, TEXTURE_FILTER_BILINEAR);
        return font;
    }

    void AssetStore::Load(const std::filesystem::path& root) {
        auto configBytes = ReadBytes(root / "levels/level_1.json");
        auto config = nlohmann::json::parse(configBytes);
        if (config.at("schemaVersion") != 1 || config.at("stage") != "stage-a" ||
            config.at("canvas").at("width") != CanvasWidth || config.at("canvas").at("height") != CanvasHeight)
            throw std::runtime_error("Unsupported preview configuration");
        a_fruitNames = config.at("fruitTextures").get<std::vector<std::string>>();
        a_carNames = config.at("carTextures").get<std::vector<std::string>>();
        a_roadName = config.at("roadTexture").get<std::string>();
        if (a_fruitNames.size() != 4 || a_carNames.size() != 3)
            throw std::runtime_error("Preview requires four fruit colors and three car sizes");

        //全部官方图片在启动时解码一次，预览截图和后续玩法可共用同一套纹理
        std::ifstream manifestStream(root / "manifest.json");
        const auto manifest = nlohmann::json::parse(manifestStream);
        auto loadTexture = [&](const std::string& name) {
            auto bytes = ReadBytes(root / std::filesystem::u8path(name));
            Image image = LoadImageFromMemory(".png", bytes.data(), static_cast<int>(bytes.size()));
            if (!IsImageValid(image)) throw std::runtime_error("Invalid image: " + name);
            Texture2D texture = LoadTextureFromImage(image);
            UnloadImage(image);
            if (!IsTextureValid(texture)) throw std::runtime_error("Invalid texture: " + name);
            SetTextureFilter(texture, TEXTURE_FILTER_BILINEAR);
            a_textures.emplace(name, texture);
        };
        int officialCount = 0;
        for (const auto& asset : manifest.at("official_assets")) {
            const auto name = asset.at("runtime").get<std::string>();
            if (std::filesystem::path(name).extension() != ".png") continue;
            loadTexture(name);
            ++officialCount;
        }
        //这三张按参考截图重绘，来源单独记录，不能算入官方原始PNG数量
        for (const char* name : {"props/ufo.png", "props/claw.png", "props/car_swap.png"}) loadTexture(name);
        //独立程序绘制菠萝不计入官方34张；配置中的其余水果仍直接使用官方PNG。
        for (const auto& name : a_fruitNames) if(a_textures.find(name)==a_textures.end()) loadTexture(name);
        for (const auto& name : a_fruitNames) (void)a_textures.at(name);
        for (const auto& name : a_carNames) (void)a_textures.at(name);
        (void)a_textures.at(a_roadName);
        a_artFont = LoadBundledFont(root / config.at("artFont").get<std::string>(), false);
        a_chineseFont = LoadBundledFont(root / config.at("chineseFont").get<std::string>(), true);
        TraceLog(LOG_INFO, "FARM: %i official textures, 3 reference-redrawn prop icons, and 2 bundled fonts loaded", officialCount);
    }
}
