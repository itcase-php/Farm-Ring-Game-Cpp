# 编译和本地资源导入

## 不导入素材也能做什么

公开仓库保留所有当前玩法和显示层源码、关卡配置、测试，以及json的原版单头文件。原题美术、艺术字体、音频和题面没有上传。默认构建核心测试，不加载这些资源，也不下载Raylib。

需要Windows x64、CMake 3.25或以上、Visual Studio的C++桌面开发组件和Windows SDK。已实际验证MSVC 2026；VS2022检测入口未单独实测。

```powershell
cmake --preset core
cmake --build --preset core-debug
ctest --preset core-debug
cmake --build --preset core-release
ctest --preset core-release
```

也可以用脚本一次构建两种配置：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/Build.ps1
```

核心测试程序位于 `out/build/core/bin/Debug` 或 `Release`。核心测试不需要Python、贴图或声卡。

## 导入自己的本地资源后运行完整游戏

如果你已经持有自己的完整交付ZIP，可以用下面的脚本只提取其中的assets：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/Import-LocalAssets.ps1 -DeliveryZip "D:\我的文件\FarmDemo.zip"
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/Build.ps1 -Game
```

脚本支持本项目交付包里的 `FarmDemo_Delivery/Source/assets/` 和 `FarmDemo_Delivery/Playable/assets/` 两种位置，只写本机assets目录。关卡配置与仓库版本不同会拒绝导入；其他资源不会加入Git。不要用`git add -f`把本地素材强制提交。

完整游戏需要匹配代码资源键的图片、字体、图标、音频和清单。没有自己的匹配资源时，请使用核心测试模式；仓库不提供原题素材下载入口。直接设置`FARM_BUILD_APP=ON`但没有素材时，CMake会给出明确提示。

Raylib默认从固定URL下载并校验SHA256；也可以把自己保存的原版Raylib 6.2源码放到 `third_party/raylib-6.2`，该目录同样被Git忽略。完整离线构建时给CMake传入`-DFARM_OFFLINE=ON`，源码缺失就报错，不会偷偷联网。

游戏输出在 `out/build/game/bin/Release/farm_preview.exe`，旁边的assets需要一起保留。资源按exe位置读取，不依赖启动时的工作目录。Windows程序入口使用宽字符参数，再转换为UTF-8，支持中文和空格路径。

## 手动配置游戏

```powershell
cmake --preset game
cmake --build --preset game-release
ctest --preset game-release
```

完整模式增加资源和渲染检查，共8组。默认的核心模式有6组，二者的区别见[测试说明](TESTING.md)。
