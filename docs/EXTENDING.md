# 道具扩展示例

当前做好的道具有三种，每种1次。这里先说明现有流程，再举一个尚未接入游戏的新道具例子。

## 现有三种道具

接口`IPropStrategy`在 `src/core/FarmGame.hpp`，实现放在 `src/core/Props/BasicProps.hpp`。

| 策略 | 作用 | 主要检查 |
| --- | --- | --- |
| UfoStrategy | 从内圈合法锚点选择同色果，最多6颗 | 锚点和目标都必须能收取，锁定果不能选 |
| ClawStrategy | 移除任意圈1颗水果 | 水果存在，并且没有锁定 |
| CarSwapStrategy | 交换两辆未发车车辆的位置 | 保留车型朝向，完整车身放得下，不碰预约通道 |

`HasValidTarget`判断还有没有合法目标，`SelectTargets`再次检查玩家给出的选择。`LevelModel::UseProp`先验证，再提交，成功后才扣次数。车辆置换还要在停车场副本上检查能否打开真实出口，避免明明已经死局却一直不结算。

## 例子：增加“同色双消”道具

假设新道具一次移除两颗未锁定的内圈同色果。它可以复用现有的“按水果ID移除”流程，不需要重写补位系统。这个例子是接入步骤，当前程序仍然只有原来的三种道具。

1. 在 `FarmGame.hpp` 的 `PropType`中增加类型。同步修改`LevelConfig`、`LevelSnapshot`和`LevelModel`里按道具数量保存的库存数组，以及类型范围检查。
2. 在 `src/core/Props/`增加策略类。`HasValidTarget`遍历可达内圈果，判断是否存在同色的两颗；`SelectTargets`检查玩家传入恰好两个不同ID、同色、均可达且未锁定。
3. 在 `BasicPropStrategies()`中注册策略。继续通过`UseProp`提交，非法选择不扣次数，成功只扣一次；让已有收集和补位批次负责后续表现。
4. 在 `LevelLoader.cpp`与关卡JSON中加入新库存。快照库存格式变化时升级schema，旧格式明确拒绝，不能把错位的数组当作有效存档。
5. 在 `GameApp`增加目标选择和取消流程，在`RingGameView`增加按钮、命中和预览。在`AssetStore`登记图标和新增汉字，`UiText.hpp`同步规则。
6. 在 `stage_a_tests.cpp`检查同色、不同色、重复ID、外圈、锁定、零库存和读档等情况；在`view_motion_tests.cpp`检查预览、取消、暂停和重开后的旧回调。

新增道具应通过策略判断是否合法。普通消除类道具沿用现有策略查询；如果新道具会改停车场，还要实现`HasParkingExit`，在副本上证明操作确实能放出车。不要只加按钮和扣次数就当作完成。

## 直接看一个已经实现的完整例子

车辆置换的阅读顺序是：

```text
GameApp选两辆车
  → CarSwapStrategy::SelectTargets
  → ParkingLot::CanSwap验证副本
  → LevelModel::UseProp
  → CarSwapStrategy::ApplyParking
  → ParkingLot::SwapCars提交并重建路径
  → RingGameView显示新位置
```

对应回归在props与motion两组中，覆盖车型尺寸、碰撞、预约冲突、失败不扣次数和快照恢复。
