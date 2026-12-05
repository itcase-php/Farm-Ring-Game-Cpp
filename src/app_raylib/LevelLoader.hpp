#pragma once
#include "Config/RingLevel.hpp"
#include <filesystem>

namespace farm {
    //JSON只在边界层解析，纯C++模型拿到的是经过校验的类型化关卡
    RingLevelDefinition LoadRingLevel(const std::filesystem::path& path);
}
