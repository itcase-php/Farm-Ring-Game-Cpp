#pragma once
#include <filesystem>
#include "CanvasLayout.hpp"

namespace farm {
    //运行资源以exe的位置为准，不能依赖VS、VS Code或终端设置的当前工作目录
    std::filesystem::path ApplicationDirectory();
    WindowArea WindowWorkArea(void* window,WindowArea fallback);
}
