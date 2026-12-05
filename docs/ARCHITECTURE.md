# 模块与主流程

我把项目分成玩法逻辑和显示输入两部分。这样改动画时不需要修改停车规则，也能在没有游戏贴图的情况下检查玩法。

## 主要模块

| 模块 | 文件 | 做什么 |
| --- | --- | --- |
| Car | src/core/FarmGame.hpp | 保存颜色、车型、载量和车辆状态 |
| ParkingLot / DispatchSource | 同上 | 保存完整车身占格，判断前方是否受阻，管理出库预约和置换 |
| Board / RingBoard | 同上 | 保存水果，判断内圈目标，安排同列补位和格子锁定 |
| LevelModel | 同上 | 处理发车、续跑、时间推进、道具、胜负和快照 |
| GameController | 同上 | 接收操作，驱动模型与视图，接收动画完成通知 |
| LevelSession | 同上 | 管理一关的模型、控制器和退出流程 |
| IPropStrategy | 同上及Props/BasicProps.hpp | 定义道具目标是否合法、如何提交操作 |
| RingLevel / ParkingGenerator | src/core/Config/ | 保存配置、计算路径、生成与验证停车布局 |
| GameApp | src/app_raylib/GameApp.* | 处理点击、按键、暂停、重开和换盘 |
| RingGameView | src/app_raylib/RingGameView.* | 绘制场景、车辆、飞果、补位和操作提示 |
| AssetStore / GameAudio | src/app_raylib/ | 读取本地资源，管理纹理、字体、音乐和音效 |
| LevelLoader / RuntimePaths | src/app_raylib/ | 读取JSON；按程序位置找资源，处理Windows宽字符路径 |

## 从一次点击看主流程

```mermaid
flowchart TD
    A[GameApp接收点击] --> B[GameController转交操作]
    B --> C[LevelModel检查名额和出库条件]
    C --> D[ParkingLot预约通道并开始出库]
    D --> E[模型按时间推进入轨和收集]
    E --> F[RingGameView播放飞果和补位]
    F --> G[动画完成通知控制器]
    G --> H[模型解锁格子并继续判断]
```

入口是 `main.cpp`。每帧读取输入、调用 `GameApp::Tick`，然后绘制。`LevelModel::SendCar`负责发车和等待车续跑，`Step`推进模型时间，`CheckResult`检查胜负。

## 车辆状态

```text
Parked → ExitingParking → Joining → Driving → Leaving → Exited

未满载时：Driving → Returning → Waiting → Joining → Driving
```

停车位置不会在点击时立即清空，车尾离开占格后才放行。入口通过预约安排相邻车辆的合并时间；车上轨后统一速度。未满载车辆回到原候车名额，保留已经收集的水果。

## 水果收集和补位

普通车只收已经落定、没有锁定的内圈同色果。收集后，外层沿相同方位逐层向内补，不能从旁边列借果。每波补位0.18秒，落定即解锁；随后继续播放的轻微弹动只影响画面。

模型提交收集或补位批次，显示层按批次播放动画，再通过回调通知模型完成。这是跨帧通知，仍由主循环处理，不是后台线程任务。

## 为什么有弱引用和局次编号

`GameController`给动画的回调保存`weak_ptr`，避免回调一直持有已经退出的控制器。取消、读档或退关时增加`epoch`，旧通知即使回来，也不会再修改当前局。二者分别处理“对象还在不在”和“是否属于这次流程”。

## 快照怎么恢复

快照保存车位、车辆状态、载量、名额、库存和相关时刻，并绑定当前种子。恢复时先检查副本，确认位置合法、数量守恒、版本匹配，再提交。失败时保留原局。S/L目前只在进程内保存，不是磁盘存档。

## 关卡为什么先搜索再回放

生成器先生成紧密停车布局，再随机分配颜色。求解器用位掩码记录停车与阻挡关系，用有界搜索和已访问状态集合寻找通关步骤。找到的步骤还要用实际游戏模型逐步执行，检查是否真的能通关、是否出现跨色等待和续跑。

100种子检查会分别生成、回放和检查数量守恒。搜索有预算限制，因此某次较小名额搜索耗尽预算，不等于证明该名额一定无解。
