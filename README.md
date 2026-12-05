# Farm Ring：C++ 环形收集小游戏

这是一个用 C++17 和 Raylib 做的休闲解谜小游戏。玩家从停车场发出车辆，在环形道路上收集同色水果。前方的车会挡住后车，没有装满的车会回到候车位，等同色水果露出来后可以继续出发。

仓库主要展示玩法代码、模块划分和测试。原题提供的美术、字体、音频及题面不上传。默认不需要这些资源，就能编译核心逻辑并运行测试；打开游戏窗口需要先导入自己的本地资源，步骤见[编译说明](docs/BUILD.md)。

## 技术栈

| 使用内容 | 在项目中的作用 |
| --- | --- |
| C++17、STL、智能指针 | 车辆、停车场、果盘、关卡流程和对象生命周期 |
| Raylib 6.2 | 窗口、输入、2D贴图绘制和音频播放 |
| CMake、MSVC、CTest | 构建Debug/Release、运行回归测试 |
| nlohmann/json 3.12.0 | 读取关卡配置；原版单头文件和许可随仓库保留 |

## 做了哪些内容

- 实现24辆车的紧密停车场、完整车身阻挡判断、出口预约和车尾离格后的放行。
- 用统一逻辑时间处理入轨、收集和返程。未满载车辆保留名额和载量，等出现目标后续跑；入口安排间隔，上轨后保持相同速度。
- 实现4圈共64颗水果的内圈收集和同列补位。补位逐层向内移动，落定后才允许下一辆车收取。
- 实现飞碟、机械爪和车辆置换三种道具，每种1次；另有1次候车扩位。非法选择和取消不会扣次数。
- 按种子生成停车布局，用有界搜索找通关步骤，再交给实际游戏模型回放检查。测试中覆盖100组种子。
- 实现暂停、重试、换盘和进程内快照。用弱引用和局次编号处理动画完成回调，防止重开后旧回调影响新局。

## 代码怎么分

核心逻辑在 `src/core`，不引用Raylib。窗口、输入、绘制和资源读取在 `src/app_raylib`。当前核心类集中在 `FarmGame.hpp`，通过类和接口划分职责。

```text
src/core/FarmGame.hpp              车辆、停车场、果盘、关卡、控制器和会话
src/core/Config/RingLevel.hpp      关卡定义、道路与停车位置
src/core/Config/ParkingGenerator.hpp  停车布局生成与求解
src/core/Props/BasicProps.hpp      三种道具策略
src/app_raylib/                    窗口、输入、绘制、音频和JSON读取
tests/                            核心与显示层检查
assets/levels/level_1.json         关卡配置，不含视听素材
```

## 先编译和测试

Windows安装CMake 3.25或以上，以及带C++桌面开发组件的Visual Studio 2022或2026。在仓库根目录执行：

```powershell
cmake --preset core
cmake --build --preset core-debug
ctest --preset core-debug
cmake --build --preset core-release
ctest --preset core-release
```

默认运行6组检查：基础逻辑、窗口坐标、主循环、合并与补位、道具、100种子生成回放。这里使用游戏模型和测试视图，不需要打开游戏窗口。Debug和Release都实际执行检查，不依赖会被关闭的assert。

本项目实际验证的环境是Windows x64和MSVC 2026。脚本提供VS2022检测，但没有另外安装2022工具链实测。

## 继续阅读

- [编译和本地资源导入](docs/BUILD.md)
- [模块与主流程](docs/ARCHITECTURE.md)
- [道具扩展示例](docs/EXTENDING.md)
- [测试范围](docs/TESTING.md)
- [第三方文件说明](NOTICE.md)
