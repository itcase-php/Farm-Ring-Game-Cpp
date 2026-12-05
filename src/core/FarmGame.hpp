#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

//采用命名空间farm
namespace farm {
    //根据图片信息枚举果蔬颜色、车型和状态，以及关卡结果与操作提示
    enum class Color {Red, Green, Yellow, Orange, Blue, Purple, Pink};
    enum class CarSize {Small, Medium, Large};
    //出库、道路行驶、未满等候、满载离场分别记录，不能在刚发车时就按完全离场处理
    enum class CarState {Parked, ExitingParking, Joining, Driving, Returning, Waiting, Leaving, Exited};
    enum class GameResult {Playing, Win, Lose};
    enum class SendResult {Sent, Blocked, NoSlot, Invalid}; //发车结果，用于提示成功、被挡、无名额或无效操作
    enum class PropType {Ufo, Claw, CarSwap}; //对应底部飞碟、爪子和车辆置换三个道具入口
    enum class Direction {Right, Left, Up, Down};

    //由关卡提供大、中、小三档实际容量，两种布局共用这份数值
    struct CarCapacities {
        int small, medium, large;
    };

    //保存一辆车的状态和载量，读档时还要核对颜色、车型和容量是否属于当前关卡
    struct CarSnapshot {
        Color color; //车辆颜色
        CarSize size; //车辆大小
        int capacity, loaded; //容量上限和当前已装数量
        CarState state; //保存时车辆所处的状态
    };

    //一辆车自己保存颜色、容量、载量和状态，状态迁移由这些函数统一检查
    class Car {
    public:
        //按车型从三档配置中取出本车容量，非法容量或枚举不能创建车辆
        Car(Color color, CarSize size, const CarCapacities& capacities)
            : c_color(color), c_size(size),
              c_capacity(size == CarSize::Small ? capacities.small :
                         size == CarSize::Medium ? capacities.medium : capacities.large) {
            if (c_capacity <= 0 || color < Color::Red || color > Color::Pink ||
                size < CarSize::Small || size > CarSize::Large) throw std::invalid_argument("car capacity");
        }
        //返回车辆颜色，两种关卡都用它匹配果蔬
        Color color() const { return c_color; }
        //返回车辆当前状态，外部不能直接改写状态成员
        CarState state() const { return c_state; }
        //返回当前装载的数量
        int loaded() const { return c_loaded; }
        //返回剩余可用容量
        int available() const { return c_capacity - c_loaded; }
        //实际增加量限制在0到剩余容量之间，避免超载或负数扣减
        void load(int count) { c_loaded += std::clamp(count, 0, available()); }

        //合法迁移返回true，失败不改变状态，先从Parked进入出库阶段
        bool StartExit() { return ChangeState(CarState::Parked, CarState::ExitingParking); }
        //只有完全离开停车场的车才能从ExitingParking进入Driving
        bool StartDriving() {
            return ChangeState(CarState::Joining, CarState::Driving) ||
                   ChangeState(CarState::ExitingParking, CarState::Driving);
        }
        //出库车和续跑车都先经过合并入口，不能直接插到正在行驶的车辆前面
        bool StartJoining() {
            return available() > 0 && (ChangeState(CarState::ExitingParking, CarState::Joining) ||
                                       ChangeState(CarState::Waiting, CarState::Joining));
        }
        bool StartReturning() { return available() > 0 && ChangeState(CarState::Driving, CarState::Returning); }
        bool FinishReturning() { return ChangeState(CarState::Returning, CarState::Waiting); }
        bool ResumeDriving() { //等待车续跑时保留原载量，车位由关卡沿用
            return available() > 0 && ChangeState(CarState::Waiting, CarState::Driving);
        }
        //未满载行程结束时进入Waiting，保留载量和车位
        bool EnterWaiting() {
            return available() > 0 && ChangeState(CarState::Driving, CarState::Waiting);
        }
        //仅满载行驶车辆可以从Driving进入Leaving
        bool StartLeaving() {
            return available() == 0 && ChangeState(CarState::Driving, CarState::Leaving);
        }
        //Leaving转为Exited成功后，由关卡释放它的候车名额
        bool MarkExited() { return ChangeState(CarState::Leaving, CarState::Exited); }
        //导出本车需要保存的数据
        CarSnapshot Save() const { return {c_color, c_size, c_capacity, c_loaded, c_state}; }
        //先核对固定配置和载量范围，通过后才恢复这辆车
        bool Restore(const CarSnapshot& data) {
            if (data.color != c_color || data.size != c_size || data.capacity != c_capacity ||
                data.loaded < 0 || data.loaded > c_capacity ||
                data.state < CarState::Parked || data.state > CarState::Exited) return false;
            c_loaded = data.loaded;
            c_state = data.state;
            return true;
        }
    private:
        //所有状态切换共用这一处检查，当前状态不符就返回false
        bool ChangeState(CarState from, CarState to) {
            if (c_state != from) return false;
            c_state = to;
            return true;
        }
        Color c_color; //车辆颜色，收集时用于匹配同色果蔬
        CarSize c_size; //车辆大小，用来核对读档的车型
        CarState c_state = CarState::Parked; //默认车辆初始状态为停车场内等待发车
        int c_capacity; //这辆车最多可以装多少颗果蔬
        int c_loaded = 0; //已经装入的数量，续跑时保留
    };

    struct ParkingCar { //x、y为车身左下角，车号就是数组下标
        int x, y, width, height; //左下角格坐标和车身占格宽高，大车可能占多个格子
        Direction direction; //车头朝向，车辆沿这个方向直线出库
    };

    //记录直线出库路径经过的一个格子，距离以停车场格子的边长为单位
    struct ExitCell {
        int cellId; //路径中的格号，按y乘列数再加x计算
        double headAt, tailAt; //车头进入、车尾离开这一格时，车身已向前移动的距离
    };

    //保存发车区的当前占格、通道预约和出库进度，用来恢复尚未出完库的车辆
    struct DispatchSnapshot {
        std::vector<int> cells, reservations; //每格当前车身所属车号和预约车号，-1表示无人占用
        std::vector<double> progress; //每辆车从初始位置向前移动的距离
        std::vector<bool> active, departed; //分别表示正在出库和已经完全离库
        std::vector<ParkingCar> positions; //当前停车位置，后续置换与读档均据此重建出库几何
    };

    class DispatchSource { //下方发车区可以单独使用，不需要知道收集区是什么布局
    public:
        virtual ~DispatchSource() = default;
        //只查询当前能否出场，不改变占格
        virtual bool CanExit(int carId) const = 0;
        //发车成功前预约本车要经过的通道
        virtual bool ReserveExit(int carId) = 0;
        //按向前移动的距离更新车身，车尾通过后释放格子
        virtual bool AdvanceExit(int carId, double distance) = 0;
        //返回这辆车完全离开发车区所需的距离
        virtual double ExitDistance(int carId) const = 0;
        //返回发车区支持的车号数量，与关卡车队对应
        virtual int CarCount() const = 0;
        //独立导出发车区状态，其他玩法也可以单独使用
        virtual DispatchSnapshot Save() const = 0;
        //核对并恢复发车区数据，失败返回false
        virtual bool Restore(const DispatchSnapshot& data) = 0;
        //复制当前发车区，整关读档时先在副本上核对
        virtual std::unique_ptr<DispatchSource> Clone() const = 0;
        //可选的停车操作；其他发车区没有车位时自然不支持，不影响原有发车接口
        virtual bool CanSwap(int, int) const { return false; }
        virtual bool SwapCars(int, int) { return false; }
    };

    //管理下方停车场的车身占格、直线出场路径和通道预约，两种关卡共用
    class ParkingLot : public DispatchSource {
    public:
        //按初始车身位置生成占格和完整直线扫掠路径，大车的宽度也计入
        ParkingLot(int columns, int rows, std::vector<ParkingCar> cars)
            : p_columns(columns), p_rows(rows), p_cars(std::move(cars)) {
            if (columns <= 0 || rows <= 0) throw std::invalid_argument("parking size");
            p_cells.assign(columns * rows, -1);
            p_reservedPath.assign(p_cells.size(), -1);
            p_progress.assign(p_cars.size(), 0);
            p_active.assign(p_cars.size(), false);
            p_departed.assign(p_cars.size(), false);
            p_exitCells.resize(p_cars.size());
            p_exitDistance.resize(p_cars.size());
            for (int id = 0; id < CarCount(); ++id) BuildExitPath(id);
        }
        int CarCount() const override { return static_cast<int>(p_cars.size()); }
        //沿本车全部出库格子检查，遇到别的车身或已预约通道就被挡住
        bool CanExit(int carId) const override {
            if (!ValidCar(carId) || p_active[carId] || p_departed[carId]) return false;
            for (const auto& cell : p_exitCells[carId]) {
                if (p_cells[cell.cellId] != -1 && p_cells[cell.cellId] != carId) return false;
                if (p_reservedPath[cell.cellId] != -1) return false;
            }
            return true;
        }
        //再次检查能否出场，通过后登记通道预约，此时不能清空车身占格
        bool ReserveExit(int carId) override {
            if (!CanExit(carId)) return false;
            for (const auto& cell : p_exitCells[carId]) p_reservedPath[cell.cellId] = carId;
            p_active[carId] = true; //派车成功先预约，原车身占格此时仍然保留
            return true;
        }
        //distance是从初始位置累计向前移动的距离，不能倒退
        bool AdvanceExit(int carId, double distance) override {
            if (!ValidCar(carId) || !p_active[carId] || !std::isfinite(distance) ||
                distance < p_progress[carId]) return false;
            p_progress[carId] = std::min(distance, p_exitDistance[carId]);
            for (const auto& cell : p_exitCells[carId]) {
                int id = cell.cellId;
                if (cell.tailAt <= p_progress[carId]) {
                    if (p_cells[id] == carId) p_cells[id] = -1;
                    if (p_reservedPath[id] == carId) p_reservedPath[id] = -1;
                } else if (cell.headAt < p_progress[carId]) {
                    p_cells[id] = carId; //记录车身在出库过程中的当前位置
                }
            }
            if (p_progress[carId] == p_exitDistance[carId]) {
                p_active[carId] = false;
                p_departed[carId] = true;
            }
            return true;
        }
        double ExitDistance(int carId) const override {
            return ValidCar(carId) ? p_exitDistance[carId] : 0;
        }
        const std::vector<ParkingCar>& positions() const { return p_cars; }
        double progress(int carId) const { return ValidCar(carId) ? p_progress[carId] : 0; }
        bool CanSwap(int first, int second) const override {
            auto candidate = *this;
            return candidate.TrySwap(first, second);
        }
        bool SwapCars(int first, int second) override {
            auto candidate = *this;
            if (!candidate.TrySwap(first, second)) return false;
            *this = std::move(candidate); //整份核验后提交，放不下时不能留下半次换位
            return true;
        }
        //保存当前位置和预约，出库尚未结束时也能导出进度
        DispatchSnapshot Save() const override {
            return {p_cells, p_reservedPath, p_progress, p_active, p_departed, p_cars};
        }
        //先重建一份停车场核对出库状态，避免错误存档造成两车重叠
        bool Restore(const DispatchSnapshot& data) override {
            if (data.progress.size() != p_cars.size() || data.active.size() != p_cars.size() ||
                data.departed.size() != p_cars.size()) return false;
            if (!data.positions.empty() && data.positions.size() != p_cars.size()) return false;
            for (std::size_t id = 0; id < data.positions.size(); ++id)
                if (data.positions[id].width != p_cars[id].width || data.positions[id].height != p_cars[id].height ||
                    data.positions[id].direction != p_cars[id].direction) return false;
            ParkingLot candidate = *this;
            candidate.p_cars = data.positions.empty() ? p_cars : data.positions;
            try {
                for (int id = 0; id < CarCount(); ++id) {
                    candidate.p_exitCells[id].clear();
                    //只重建几何，车身按下方的实际进度恢复；已离库旧车位不能形成幽灵阻挡
                    candidate.BuildExitPath(id, false);
                }
            }
            catch (const std::invalid_argument&) { return false; }
            for (int id = 0; id < CarCount(); ++id) {
                double distance = data.progress[id];
                if (!std::isfinite(distance) || distance < 0 || distance > candidate.p_exitDistance[id] ||
                    (data.active[id] && (data.departed[id] || distance == candidate.p_exitDistance[id]))) return false;
                if (!data.active[id] && !data.departed[id] && distance != 0) return false;
                if (data.departed[id] && distance != candidate.p_exitDistance[id]) return false;
            }
            //按保存的进度重建占格和预约，不能直接相信存档中的占格数组
            candidate.p_cells.assign(p_cells.size(), -1);
            candidate.p_reservedPath.assign(p_cells.size(), -1);
            for (int id = 0; id < CarCount(); ++id) {
                if (data.departed[id]) continue;
                for (const auto& cell : candidate.p_exitCells[id]) {
                    bool body = cell.headAt < data.progress[id] && cell.tailAt > data.progress[id];
                    bool reserve = data.active[id] && cell.tailAt > data.progress[id];
                    if (body && candidate.p_cells[cell.cellId] != -1) return false;
                    if (reserve && candidate.p_reservedPath[cell.cellId] != -1) return false;
                    if (body) candidate.p_cells[cell.cellId] = id;
                    if (reserve) candidate.p_reservedPath[cell.cellId] = id;
                }
            }
            for (int cell = 0; cell < static_cast<int>(p_cells.size()); ++cell) {
                int body = candidate.p_cells[cell], reserved = candidate.p_reservedPath[cell];
                if (body != -1 && reserved != -1 && body != reserved) return false;
            }
            if (candidate.p_cells != data.cells || candidate.p_reservedPath != data.reservations) return false;
            p_cells = data.cells;
            p_reservedPath = data.reservations;
            p_progress = data.progress;
            p_active = data.active;
            p_departed = data.departed;
            p_cars = candidate.p_cars;
            p_exitCells = candidate.p_exitCells;
            p_exitDistance = candidate.p_exitDistance;
            return true;
        }
        //保留当前模块的独立副本，核对失败时不影响原局
        std::unique_ptr<DispatchSource> Clone() const override {
            return std::make_unique<ParkingLot>(*this);
        }
    private:
        bool ValidCar(int carId) const { return carId >= 0 && carId < CarCount(); }
        //在副本上互换网格原点；保留各车尺寸与方向，完整车身和预约通道都必须能放下
        bool TrySwap(int first, int second) {
            if (!ValidCar(first) || !ValidCar(second) || first == second ||
                p_active[first] || p_active[second] || p_departed[first] || p_departed[second]) return false;
            std::swap(p_cars[first].x, p_cars[second].x);
            std::swap(p_cars[first].y, p_cars[second].y);
            for (auto& owner : p_cells) if (owner == first || owner == second) owner = -1;
            try {
                for (int id : {first, second}) {
                    p_exitCells[id].clear();
                    BuildExitPath(id);
                }
            } catch (const std::invalid_argument&) { return false; }
            for (std::size_t cell = 0; cell < p_cells.size(); ++cell)
                if ((p_cells[cell] == first || p_cells[cell] == second) && p_reservedPath[cell] != -1) return false;
            return true;
        }
        //根据朝向计算每格的车头进入距离和车尾离开距离，覆盖整个车身宽度
        void BuildExitPath(int carId, bool placeBody = true) {
            const auto& car = p_cars[carId];
            if (car.width <= 0 || car.height <= 0 || car.x < 0 || car.y < 0 ||
                car.x + car.width > p_columns || car.y + car.height > p_rows ||
                car.direction < Direction::Right || car.direction > Direction::Down)
                throw std::invalid_argument("parking car");
            bool horizontal = car.direction == Direction::Right || car.direction == Direction::Left;
            bool positive = car.direction == Direction::Right || car.direction == Direction::Up;
            int start = horizontal ? car.x : car.y;
            int length = horizontal ? car.width : car.height;
            int limit = horizontal ? p_columns : p_rows;
            p_exitDistance[carId] = positive ? limit - start : start + length;
            for (int y = 0; y < p_rows; ++y) {
                for (int x = 0; x < p_columns; ++x) {
                    bool body = x >= car.x && x < car.x + car.width &&
                                y >= car.y && y < car.y + car.height;
                    int cell = y * p_columns + x;
                    if (body && placeBody) {
                        if (p_cells[cell] != -1) throw std::invalid_argument("overlapping cars");
                        p_cells[cell] = carId;
                    }
                    if ((horizontal && (y < car.y || y >= car.y + car.height)) ||
                        (!horizontal && (x < car.x || x >= car.x + car.width))) continue;
                    int coordinate = horizontal ? x : y;
                    double head = positive ? coordinate - start - length : start - coordinate - 1;
                    double tail = positive ? coordinate + 1 - start : start + length - coordinate;
                    if (tail > 0) p_exitCells[carId].push_back({cell, head, tail});
                }
            }
        }
        int p_columns, p_rows; //停车场的列数和行数
        std::vector<ParkingCar> p_cars; //各车的初始位置、车身尺寸和方向
        std::vector<int> p_cells, p_reservedPath; //当前车身占格和预约通道，格内保存车号，-1表示空格
        std::vector<std::vector<ExitCell>> p_exitCells; //每辆车出库时整个车身会扫过的格子
        std::vector<double> p_exitDistance, p_progress; //各车完全离库所需距离和当前已前进距离
        std::vector<bool> p_active, p_departed; //各车是否正在出库、是否已经离库
    };

    //id用来认出同一颗果蔬，cellId用来找它现在的位置，移动时果蔬编号不变
    struct Fruit {
        int id; //果蔬移动时保留此编号
        Color color; //与车辆颜色比较，只有同色才装载
        int cellId; //当前所在格子，供补位和同刻取舍使用
    };
    //记录一颗果蔬的一步移动，圆形跨两圈时分成相邻的两步
    struct RefillMove {
        int fruitId; //这一步要移动的果蔬编号
        int fromCell, toCell; //移动前、后的格号
        int wave = 0; //播放波次，圆形同一波一起向内移动一圈，提交时波次从正数开始
    };
    //已经提交的补位记成一批，视图播完后凭这一批的编号解锁
    struct RefillBatch {
        int refillId = 0; //提交前为0，提交后取得本关唯一批次号
        std::vector<RefillMove> moves; //依次记录每一步移动
        std::vector<Fruit> spawned; //入口新投放的果蔬及最终格位，圆形关卡为空
    };
    //记录一次经过实际收走的果蔬和补位信息，当前整步流程使用下面的StepResult汇总
    struct PassResult {
        std::vector<Fruit> picked; //实际收走的果蔬，保留收集前的格号
        std::vector<RefillBatch> batches; //本次需要播放的补位批次
    };
    //一个箭头入口对应一条通道，保存格子顺序和本关后续要补的颜色
    struct ArrowLane {
        std::vector<int> cells; //从临路格到箭头入口排列，已有果蔬按这个顺序向前补
        std::vector<Color> supply; //本关该入口预先确定的有限颜色序列
        std::size_t cursor = 0; //只在整批提交成功后推进
    };
    //记录这一批准备从哪个入口取出哪些新果蔬，提交时核对入口顺序
    struct SupplyUse {
        int laneId; //箭头通道在数组中的下标
        std::size_t cursor; //规划时该入口下一颗颜色的下标
        std::vector<int> fruitIds; //与这次从入口取出的颜色逐一对应
    };
    //待提交的补位方案，先核对版本、供体和目标，成功后才改变原棋盘
    struct RefillPlan {
        std::uint64_t baseBoardVersion = 0; //规划时的棋盘版本，提交前棋盘有变化就要重新规划
        int nextFruitId = 0; //规划时的新果蔬编号起点，失败不能消耗正式编号
        std::vector<RefillMove> moves; //准备执行的移动步骤，按波次排列
        std::vector<Fruit> spawned; //本次准备从入口补入的新果蔬
        std::vector<SupplyUse> supplyUses; //新果蔬对应的入口与原游标，用于核对库存和颜色顺序
    };
    //保存棋盘的逻辑最终格位和入口进度，读档后按这些格位重建静态画面
    struct BoardSnapshot {
        std::vector<Fruit> fruits; //在场果蔬及它们当前的逻辑格位
        std::vector<std::size_t> laneCursors; //各入口下一颗待投放颜色的下标
        std::uint64_t version; //保存时的棋盘版本
        int nextFruitId, nextRefillId; //下一个果蔬编号和补位批次编号，读档后继续递增
        std::vector<int> cascadeHoles; //圆形单波接力尚待补入的空格；矩形布局保持空
    };

    //模型Model中的收集区基类，回答哪些果蔬可接触，车辆颜色和装载容量由LevelModel检查
    class Board {
    public:
        virtual ~Board() = default;
        //获取当前所有在场果蔬信息，只提供只读访问
        const std::vector<Fruit>& fruits() const { return b_fruits; }
        //具体布局提供路点数量，载入关卡时与道路配置核对
        virtual int RoadPointCount() const = 0;
        //只返回该路点直接可接触且未锁定的果蔬，颜色与容量稍后统一筛选
        virtual std::vector<Fruit> FindReachable(int roadPoint) const = 0;
        //同一路点两侧选中的果蔬全移走后通知一次，基类默认不补位
        virtual std::vector<RefillBatch> AfterPass(const std::vector<int>&) { return {}; }
        //段末通知，集合里是其他车未结束路段留下的空位，圆形补位时先跳过
        virtual std::vector<RefillBatch> EndPass(const std::set<int>&) { return {}; }
        //动画解锁后重新处理延后的请求，具体重试规则由布局实现
        virtual std::vector<RefillBatch> RetryRefill(const std::set<int>&) { return {}; }
        //复制收集区，用于整关读档前的核对
        virtual std::unique_ptr<Board> Clone() const = 0;

        //已取走或仍在补位时返回空，成功返回原格号，关卡此时才装车
        std::optional<int> TakeFruit(int fruitId) {
            auto fruit = std::find_if(b_fruits.begin(), b_fruits.end(),
                [fruitId](const Fruit& item) { return item.id == fruitId; });
            if (fruit == b_fruits.end() || IsCellLocked(fruit->cellId)) return {};
            int cell = fruit->cellId;
            b_fruits.erase(fruit);
            //收走或移动果蔬后棋盘已变化，先前按旧格位算出的补位方案不能直接提交
            ++b_version;
            return cell;
        }
        //逻辑格子的总数，包含当前没有果蔬的空格
        int CellCount() const { return static_cast<int>(b_cellLockCount.size()); }
        //格号越界也按不可收集处理
        bool IsCellLocked(int cell) const {
            return cell < 0 || cell >= static_cast<int>(b_cellLockCount.size()) || b_cellLockCount[cell] > 0;
        }
        //判断是否还有未完成的补位批次，供胜负结算使用
        bool IsPendingRefill() const { return !b_refillCells.empty(); }
        //按颜色统计场上果蔬和入口库存，便于核对车辆剩余容量
        std::array<int, 7> RemainingByColor() const {
            std::array<int, 7> counts{};
            for (const auto& fruit : b_fruits) ++counts[static_cast<int>(fruit.color)];
            for (const auto& lane : b_lanes)
                for (std::size_t i = lane.cursor; i < lane.supply.size(); ++i)
                    ++counts[static_cast<int>(lane.supply[i])];
            return counts;
        }
        //矩形入口尚未投放的目标也计入，避免场上暂时清空就提前判胜
        int RemainingTargets() const {
            int count = static_cast<int>(b_fruits.size());
            for (const auto& lane : b_lanes) count += static_cast<int>(lane.supply.size() - lane.cursor);
            return count;
        }
        //动画播完后只解除这个批次登记的格锁，不在这里自行开始新补位
        void FinishRefill(int refillId) {
            auto batch = b_refillCells.find(refillId);
            if (batch == b_refillCells.end()) return; //重复或旧批次通知没有影响
            for (int cell : batch->second) --b_cellLockCount[cell];
            b_refillCells.erase(batch);
        }
        //取消或快进动画时直接采用已经提交的最终格位，统一清理表现等待
        void FinishAllRefills() {
            b_refillCells.clear();
            std::fill(b_cellLockCount.begin(), b_cellLockCount.end(), 0);
        }
        //导出逻辑状态，正常存档前由关卡先完成未结束的动画批次
        virtual BoardSnapshot Save() const {
            BoardSnapshot data{b_fruits, {}, b_version, b_nextFruitId, b_nextRefillId};
            for (const auto& lane : b_lanes) data.laneCursors.push_back(lane.cursor);
            return data;
        }
        //先检查果蔬编号、占格和游标，再恢复最终格位，旧动画格锁不带到读档后
        virtual bool Restore(const BoardSnapshot& data) {
            if (data.laneCursors.size() != b_lanes.size() || data.nextRefillId < 1 ||
                !ValidFruits(data.fruits, data.nextFruitId)) return false;
            for (std::size_t i = 0; i < b_lanes.size(); ++i)
                if (data.laneCursors[i] > b_lanes[i].supply.size()) return false;
            b_fruits = data.fruits;
            b_version = data.version;
            b_nextFruitId = data.nextFruitId;
            b_nextRefillId = data.nextRefillId;
            for (std::size_t i = 0; i < b_lanes.size(); ++i) b_lanes[i].cursor = data.laneCursors[i];
            //读档以保存的逻辑格位为准，显示层按最终位置重新建立节点
            FinishAllRefills();
            return true;
        }
        //先验证整份方案，全部通过才正式提交，任一检查失败返回空
        std::optional<RefillBatch> CommitRefill(const RefillPlan& plan) {
            if (plan.baseBoardVersion != b_version || plan.nextFruitId != b_nextFruitId ||
                (plan.moves.empty() && plan.spawned.empty())) return {};
            std::vector<Fruit> fruits = b_fruits; //先在副本上核对，失败时原棋盘、游标和编号都不改
            std::set<int> lockedCells;
            int previousWave = 0;
            for (std::size_t begin = 0; begin < plan.moves.size();) {
                int wave = plan.moves[begin].wave;
                if (wave <= previousWave) return {};
                std::size_t end = begin;
                while (end < plan.moves.size() && plan.moves[end].wave == wave) ++end;
                //本波已选中的供体编号和目标格号，同一颗果蔬或目标都只能选一次
                std::set<int> donors, targets;
                for (std::size_t i = begin; i < end; ++i) {
                    const auto& move = plan.moves[i];
                    if (move.fromCell == move.toCell || IsCellLocked(move.fromCell) ||
                        IsCellLocked(move.toCell) || !donors.insert(move.fruitId).second ||
                        !targets.insert(move.toCell).second) return {};
                    auto fruit = std::find_if(fruits.begin(), fruits.end(),
                        [&](const Fruit& item) { return item.id == move.fruitId; });
                    if (fruit == fruits.end() || fruit->cellId != move.fromCell) return {};
                }
                //同一波先统一移走供体，再检查目标格，允许整排保序前移
                for (auto& fruit : fruits) if (donors.count(fruit.id)) fruit.cellId = -1;
                for (std::size_t i = begin; i < end; ++i) {
                    const auto& move = plan.moves[i];
                    if (std::any_of(fruits.begin(), fruits.end(),
                        [&](const Fruit& item) { return item.cellId == move.toCell; })) return {};
                    auto fruit = std::find_if(fruits.begin(), fruits.end(),
                        [&](const Fruit& item) { return item.id == move.fruitId; });
                    fruit->cellId = move.toCell;
                    lockedCells.insert({move.fromCell, move.toCell});
                }
                previousWave = wave;
                begin = end;
            }
            //新编号先使用局部副本，检查失败时不能推进正式编号
            int nextId = b_nextFruitId;
            if (plan.spawned.size() > static_cast<std::size_t>(std::numeric_limits<int>::max() - nextId)) return {};
            for (const auto& fruit : plan.spawned) {
                if (fruit.id != nextId++ || IsCellLocked(fruit.cellId) ||
                    std::any_of(fruits.begin(), fruits.end(),
                        [&](const Fruit& item) { return item.cellId == fruit.cellId; })) return {};
                fruits.push_back(fruit);
                lockedCells.insert(fruit.cellId);
            }
            //逐入口核对原游标、库存和新果蔬颜色，防止同一入口或新果蔬重复登记
            std::set<int> usedLanes, suppliedIds;
            for (const auto& use : plan.supplyUses) {
                if (use.laneId < 0 || use.laneId >= static_cast<int>(b_lanes.size()) ||
                    !usedLanes.insert(use.laneId).second) return {};
                const auto& lane = b_lanes[use.laneId];
                if (use.cursor != lane.cursor || use.fruitIds.size() > lane.supply.size() - lane.cursor) return {};
                for (std::size_t i = 0; i < use.fruitIds.size(); ++i) {
                    auto fruit = std::find_if(plan.spawned.begin(), plan.spawned.end(),
                        [&](const Fruit& item) { return item.id == use.fruitIds[i]; });
                    if (fruit == plan.spawned.end() || !suppliedIds.insert(fruit->id).second ||
                        fruit->color != lane.supply[lane.cursor + i] ||
                        std::find(lane.cells.begin(), lane.cells.end(), fruit->cellId) == lane.cells.end()) return {};
                }
            }
            //每颗新果蔬都核对过入口来源后，才开始修改正式棋盘
            if (suppliedIds.size() != plan.spawned.size()) return {};
            RefillBatch batch{b_nextRefillId, plan.moves, plan.spawned};
            //记录本批涉及的全部起止格，同一格在同一批内只登记一次
            b_refillCells.emplace(batch.refillId, lockedCells);
            for (int cell : lockedCells) ++b_cellLockCount[cell];
            //所有校验已经通过，将验证好的果蔬位置一次换回原棋盘
            b_fruits.swap(fruits);
            for (const auto& use : plan.supplyUses) b_lanes[use.laneId].cursor += use.fruitIds.size();
            b_nextFruitId = nextId;
            ++b_nextRefillId;
            //收走或移动果蔬后棋盘已变化，先前按旧格位算出的补位方案不能直接提交
            ++b_version;
            return batch;
        }
    protected:
        //格号连续，cellCount包含初始空格，具体布局负责给出格数
        Board(std::vector<Fruit> fruits, int cellCount, std::vector<ArrowLane> lanes = {})
            : b_fruits(std::move(fruits)), b_lanes(std::move(lanes)) {
            if (cellCount <= 0) throw std::invalid_argument("board size");
            b_cellLockCount.assign(cellCount, 0);
            for (const auto& fruit : b_fruits) {
                if (fruit.id == std::numeric_limits<int>::max()) throw std::invalid_argument("fruit id");
                b_nextFruitId = std::max(b_nextFruitId, fruit.id + 1);
            }
            if (!ValidFruits(b_fruits, b_nextFruitId)) throw std::invalid_argument("board fruits");
            for (const auto& lane : b_lanes) {
                for (Color color : lane.supply)
                    if (color < Color::Red || color > Color::Pink) throw std::invalid_argument("supply color");
                std::set<int> cells;
                if (lane.cells.empty() || lane.cursor != 0) throw std::invalid_argument("lane");
                for (int cell : lane.cells)
                    if (IsCellLocked(cell) || !cells.insert(cell).second) throw std::invalid_argument("lane cells");
            }
        }
        //记下当前棋盘版本和新果蔬编号起点，作为本次规划的核对依据
        RefillPlan NewPlan() const { return {b_version, b_nextFruitId, {}, {}, {}}; }
        //格号对应果蔬在数组中的下标，-1表示这里没有果蔬
        std::vector<int> FruitAt() const {
            std::vector<int> cells(b_cellLockCount.size(), -1);
            for (int i = 0; i < static_cast<int>(b_fruits.size()); ++i) cells[b_fruits[i].cellId] = i;
            return cells;
        }
        //从给定格子里筛出在场且已解锁的果蔬，两种布局共用
        std::vector<Fruit> AtCells(const std::vector<int>& cells) const {
            std::vector<Fruit> result;
            for (const auto& fruit : b_fruits)
                if (!IsCellLocked(fruit.cellId) &&
                    std::find(cells.begin(), cells.end(), fruit.cellId) != cells.end()) result.push_back(fruit);
            return result;
        }
        //检查编号和格号是否合法，一颗果蔬一个编号，一个格子最多放一颗
        bool ValidFruits(const std::vector<Fruit>& fruits, int nextId) const {
            std::set<int> ids, cells;
            for (const auto& fruit : fruits) {
                if (fruit.id < 0 || fruit.id >= nextId || fruit.cellId < 0 ||
                    fruit.cellId >= static_cast<int>(b_cellLockCount.size()) ||
                    fruit.color < Color::Red || fruit.color > Color::Pink ||
                    !ids.insert(fruit.id).second || !cells.insert(fruit.cellId).second) return false;
            }
            return nextId >= 0;
        }
        std::vector<Fruit> b_fruits; //在果蔬收集区上存储果蔬的容器
        std::vector<ArrowLane> b_lanes; //矩形箭头入口的通道和库存，圆形布局为空
    private:
        std::vector<int> b_cellLockCount; //每格被多少个尚未结束的补位批次占用
        std::uint64_t b_version = 0; //收走果蔬或提交补位后递增，用来识别过期方案
        int b_nextFruitId = 0, b_nextRefillId = 1; //分别用于生成新果蔬编号和本关补位批次号
        std::map<int, std::set<int>> b_refillCells; //批次号对应的锁定格号，同一批内的格号去重
    };


    //圆形关卡，最内圈紧贴道路，只有补到最内圈且动画结束的果蔬才可以被收集
    class RingBoard : public Board {
    public:
        //0圈紧贴道路，格号等于圈号乘每圈槽数再加槽号，路点对应角度槽
        RingBoard(int rings, int slotsPerRing, std::vector<int> slotAtRoadPoint,
                  std::vector<Fruit> fruits)
            : Board(std::move(fruits), rings * slotsPerRing), ri_rings(rings),
              ri_slotsPerRing(slotsPerRing), ri_slotAtRoadPoint(std::move(slotAtRoadPoint)) {
            if (rings <= 0 || slotsPerRing <= 0 || ri_slotAtRoadPoint.empty())
                throw std::invalid_argument("ring layout");
            for (int slot : ri_slotAtRoadPoint)
                if (slot < 0 || slot >= slotsPerRing) throw std::invalid_argument("ring slot");
        }
        int RoadPointCount() const override { return static_cast<int>(ri_slotAtRoadPoint.size()); }
        //只查第0圈当前槽，外圈果蔬补到内圈并解除格锁后才能收
        std::vector<Fruit> FindReachable(int roadPoint) const override {
            if (roadPoint < 0 || roadPoint >= RoadPointCount()) return {};
            return AtCells({ri_slotAtRoadPoint[roadPoint]});
        }
        //有车结束收集路段时请求补位，其他车的openCells仍然保留
        std::vector<RefillBatch> EndPass(const std::set<int>& openCells) override {
            auto cells=FruitAt();
            for(int cell=0;cell<ri_slotsPerRing;++cell)
                if(cells[cell]==-1 && !openCells.count(cell)) ri_cascadeHoles.insert(cell);
            ri_needRefill = !ri_cascadeHoles.empty();
            return RetryRefill(openCells);
        }
        //只锁本拍实际涉及的相邻格；不相交的列可以接力，内圈落定无需等外圈尾批。
        std::vector<RefillBatch> RetryRefill(const std::set<int>& openCells) override {
            if (!ri_needRefill) return {};
            auto holes=ri_cascadeHoles;
            auto plan=RefillInnerRing(openCells,holes);
            auto batch = CommitRefill(plan);
            if(batch) for(const auto& move:batch->moves) {
                holes.erase(move.toCell);
                if(move.fromCell<(ri_rings-1)*ri_slotsPerRing) holes.insert(move.fromCell);
            }
            ri_cascadeHoles=std::move(holes);ri_needRefill=!ri_cascadeHoles.empty();
            return batch ? std::vector<RefillBatch>{*batch} : std::vector<RefillBatch>{};
        }
        BoardSnapshot Save() const override {
            auto data=Board::Save();data.cascadeHoles.assign(ri_cascadeHoles.begin(),ri_cascadeHoles.end());return data;
        }
        //逻辑格位及接力空格一起恢复，旧动画锁仍由基类清理，不能继承旧局待补状态。
        bool Restore(const BoardSnapshot& data) override {
            std::set<int> holes;
            for(int cell:data.cascadeHoles)
                if(cell<0 || cell>=(ri_rings-1)*ri_slotsPerRing || !holes.insert(cell).second ||
                   std::any_of(data.fruits.begin(),data.fruits.end(),[&](const Fruit& fruit) {return fruit.cellId==cell;})) return false;
            if (!Board::Restore(data)) return false;
            ri_cascadeHoles=std::move(holes);ri_needRefill=!ri_cascadeHoles.empty();
            return true;
        }
        std::unique_ptr<Board> Clone() const override { return std::make_unique<RingBoard>(*this); }
    private:
        //仅由内圈缺口发起接力；中间层本来就空时沿本列登记空位，先落相邻一格。
        RefillPlan RefillInnerRing(const std::set<int>& openCells,std::set<int>& holes) const {
            auto plan = NewPlan();
            auto cells = FruitAt();
            std::set<int> donors;
            for(int cell=0;cell<(ri_rings-1)*ri_slotsPerRing;++cell) {
                if(!holes.count(cell)) continue;
                if(cells[cell]!=-1) {holes.erase(cell);continue;}
                if(openCells.count(cell) || IsCellLocked(cell)) continue;
                int next=cell+ri_slotsPerRing;
                if(IsCellLocked(next)) continue;
                if(cells[next]==-1) {
                    bool supply=false;
                    for(int outer=next+ri_slotsPerRing;outer<ri_rings*ri_slotsPerRing;outer+=ri_slotsPerRing)
                        if(cells[outer]!=-1) {supply=true;break;}
                    if(supply) holes.insert(next);
                    else holes.erase(cell); //本列外侧已经耗尽，空位保留但不再空转请求。
                    continue;
                }
                auto source=FindFillSource(cell/ri_slotsPerRing+1,cell,cells,donors);
                if(source) {donors.insert(*source);plan.moves.push_back({b_fruits[cells[*source]].id,*source,cell,1});}
            }
            return plan;
        }
        //只从相邻外圈的同方位取果；该格缺果时留给后续波次，不能向旁边借位
        std::optional<int> FindFillSource(int sourceRing, int targetCell,
                const std::vector<int>& fruitAt, const std::set<int>& donors) const {
            int source = sourceRing * ri_slotsPerRing + targetCell % ri_slotsPerRing;
            if (fruitAt[source] != -1 && !donors.count(source) && !IsCellLocked(source)) return source;
            return {};
        }
        int ri_rings, ri_slotsPerRing; //圈数和每圈槽位数，0圈为最内圈
        std::vector<int> ri_slotAtRoadPoint; //保存每个道路位置对应的角度槽位
        std::set<int> ri_cascadeHoles; //只沿发生内圈缺口的同一方位接力，不整理无关外圈空洞。
        bool ri_needRefill = false; //仍有被锁或被车辆段保留的接力空格，回调后继续重试
    };

    //使用同一套整数逻辑坐标，两个端点确定一条边，供矩形关卡判断直接共边
    struct Edge {
        int x1, y1, x2, y2; //边的起点和终点坐标
    };

    //矩形关卡，分别处理路点共边关系和箭头通道的保序补位
    class RectBoard : public Board {
    public:
        //cells下标就是格号，roadEdges只给出每个路点两侧实际能接触的道路边
        RectBoard(const std::vector<std::array<Edge, 4>>& cells,
                  const std::vector<std::vector<Edge>>& roadEdges,
                  std::vector<ArrowLane> lanes, std::vector<Fruit> fruits)
            : Board(std::move(fruits), static_cast<int>(cells.size()), std::move(lanes)),
              rb_touchingCells(roadEdges.size()) {
            if (roadEdges.empty()) throw std::invalid_argument("rectangle road");
            for (std::size_t point = 0; point < roadEdges.size(); ++point) {
                for (int cell = 0; cell < static_cast<int>(cells.size()); ++cell) {
                    bool touches = false;
                    for (const auto& side : cells[cell])
                        for (const auto& road : roadEdges[point])
                            touches = touches || SharesEdge(side, road);
                    if (touches) rb_touchingCells[point].push_back(cell);
                }
            }
        }
        int RoadPointCount() const override { return static_cast<int>(rb_touchingCells.size()); }
        //查该路点直接共边且补位已结束的果蔬，隔空或只碰角点的格子不在候选中
        std::vector<Fruit> FindReachable(int roadPoint) const override {
            if (roadPoint < 0 || roadPoint >= RoadPointCount()) return {};
            return AtCells(rb_touchingCells[roadPoint]);
        }
        //两侧都收完后，按本次空位登记受影响的箭头通道，无箭头的位置保留缺口
        std::vector<RefillBatch> AfterPass(const std::vector<int>& emptyCells) override {
            for (int lane = 0; lane < static_cast<int>(b_lanes.size()); ++lane)
                for (int cell : emptyCells)
                    if (std::find(b_lanes[lane].cells.begin(), b_lanes[lane].cells.end(), cell) !=
                        b_lanes[lane].cells.end()) rb_dirtyLanes.insert(lane);
            return RetryRefill({});
        }
        //按通道号处理待补请求，锁住的通道先等动画结束，再基于新状态重算
        std::vector<RefillBatch> RetryRefill(const std::set<int>&) override {
            std::vector<RefillBatch> batches;
            for (auto it = rb_dirtyLanes.begin(); it != rb_dirtyLanes.end();) {
                int laneId = *it;
                const auto& lane = b_lanes[laneId];
                if (std::any_of(lane.cells.begin(), lane.cells.end(),
                    [this](int cell) { return IsCellLocked(cell); })) {
                    ++it; //有格子仍在上一批动画中，这个通道先保留请求
                    continue;
                }
                auto plan = RefillLane(laneId);
                if (plan.moves.empty() && plan.spawned.empty()) {
                    it = rb_dirtyLanes.erase(it); //入口耗尽时保留空格，不凭空产生新果蔬
                    continue;
                }
                auto batch = CommitRefill(plan);
                if (!batch) { ++it; continue; }
                batches.push_back(*batch);
                it = rb_dirtyLanes.erase(it);
            }
            return batches;
        }
        //读档后清理当前运行中留下的旧通道请求
        bool Restore(const BoardSnapshot& data) override {
            if(!data.cascadeHoles.empty()) return false; //矩形快照不携带圆形接力队列。
            if (!Board::Restore(data)) return false;
            rb_dirtyLanes.clear();
            return true;
        }
        std::unique_ptr<Board> Clone() const override { return std::make_unique<RectBoard>(*this); }
    private:
        //两条边须共线且有正长度重合，只有端点相接不能算直接共边
        static bool SharesEdge(const Edge& cell, const Edge& road) {
            if (cell.x1 == cell.x2 && road.x1 == road.x2 && cell.x1 == road.x1)
                return std::max(std::min(cell.y1, cell.y2), std::min(road.y1, road.y2)) <
                       std::min(std::max(cell.y1, cell.y2), std::max(road.y1, road.y2));
            if (cell.y1 == cell.y2 && road.y1 == road.y2 && cell.y1 == road.y1)
                return std::max(std::min(cell.x1, cell.x2), std::min(road.x1, road.x2)) <
                       std::min(std::max(cell.x1, cell.x2), std::max(road.x1, road.x2));
            return false;
        }
        //已有果蔬保持前后顺序向临路端移动，剩余空格再按入口序列补新
        RefillPlan RefillLane(int laneId) const {
            auto plan = NewPlan();
            const auto& lane = b_lanes[laneId];
            auto cells = FruitAt();
            //下一个应该填入的位置，从通道临路端开始计数
            std::size_t target = 0;
            //从临路一端开始保序前移，不能越过排在前面的已有果蔬
            for (int cell : lane.cells) {
                if (cells[cell] == -1) continue;
                int destination = lane.cells[target++];
                if (destination != cell)
                    plan.moves.push_back({b_fruits[cells[cell]].id, cell, destination, 1});
            }
            //已有果蔬的位置排好后，再记录从入口需要补入的新果蔬
            SupplyUse use{laneId, lane.cursor, {}};
            int nextId = plan.nextFruitId;
            while (target < lane.cells.size() && lane.cursor + use.fruitIds.size() < lane.supply.size()) {
                int id = nextId++;
                plan.spawned.push_back({id, lane.supply[lane.cursor + use.fruitIds.size()], lane.cells[target++]});
                use.fruitIds.push_back(id);
            }
            if (!use.fruitIds.empty()) plan.supplyUses.push_back(std::move(use));
            return plan;
        }
        std::vector<std::vector<int>> rb_touchingCells; //每个道路位置实际直接共边的果蔬格子
        std::set<int> rb_dirtyLanes; //交叉通道按通道号处理，冲突的通道等解锁后重新规划
    };

    //道具只能查询只读上下文；选择与判负共用同一套合法目标规则
    struct PropContext {
        const Board& board;
        const std::vector<Car>& cars;
        const DispatchSource& parking;
    };
    class IPropStrategy {
    public:
        virtual ~IPropStrategy() = default;
        virtual PropType type() const = 0;
        virtual bool HasValidTarget(const PropContext& context) const = 0;
        //按策略返回果蔬或车辆编号；空集合表示无效选择，不能扣道具次数
        virtual std::vector<int> SelectTargets(const PropContext& context,
                                              const std::vector<int>& requested) const = 0;
        //停车类道具使用同一策略入口，不把CarSwap类型分支塞到关卡判负里
        virtual bool ChangesParking() const { return false; }
        //停车救场要由策略在副本上证明能打开出库口，几何可用不等于能推进残局。
        virtual bool HasParkingExit(const PropContext&) const { return false; }
        virtual bool ApplyParking(DispatchSource&, const std::vector<int>&) const { return false; }
    };

    //车辆沿路前进时需要处理的接触点，道路的具体画法由显示层决定
    struct RoadPoint {
        double distance; //从道路起点沿路线走到这里的距离
        int segmentId; //该接触点所属的路段编号
    };
    //集中保存关卡规则和速度、时长等数值，模型和显示层按同一份配置配合
    struct LevelConfig {
        std::string levelId = "farm"; //关卡标识，读档时先确认属于同一关
        int revision = 1; //配置版本，改动关卡规则或布局后需要同步更新
        std::uint64_t seed = 0; //同版本不同车阵的快照隔离，不能把旧盘位置写回新盘
        int slotCount = 5; //默认5个候车名额
        int maxSlotExpansions = 1; //本关允许一次扩位；不属于三种道具库存
        bool allowWaitingReuse = false; //允许等待车续收的关卡传true，默认关闭
        double roadLength = 1; //从道路起点到终点的总长度
        double roadSpeed = 1; //道路上每秒前进的距离，与roadLength使用同一单位
        double exitSpeed = 1; //出库时每秒前进多少个格子的边长
        double leaveDuration = 0.3; //满载车从开始离场到实际驶出所需秒数
        double pickDuration = 0.25; //供显示层播放整批收集动画时使用的时长
        double refillDuration = 0.25; //供显示层播放补位动画时使用的时长
        double joinDuration = 0, mergeHeadway = 0, returnDuration = 0; //仅合并入口排队，轨道内不减速
        std::array<int, 3> propUses{0, 0, 0}; //飞碟、机械爪、置换的初始次数，未注册策略不能使用
        std::vector<RoadPoint> roadPoints; //沿行驶方向按距离递增排列，数组下标就是路点号

        //确认路点数量与收集区一致，距离递增且位于道路内，速度和时长符合范围
        void Validate(int boardPoints) const {
            if (levelId.empty() || revision <= 0 || slotCount <= 0 || maxSlotExpansions<0 || maxSlotExpansions>1 ||
                !std::isfinite(roadLength) || roadLength <= 0 ||
                !std::isfinite(roadSpeed) || roadSpeed <= 0 ||
                !std::isfinite(exitSpeed) || exitSpeed <= 0 ||
                !std::isfinite(leaveDuration) || leaveDuration <= 0 ||
                !std::isfinite(pickDuration) || pickDuration < 0 ||
                !std::isfinite(refillDuration) || refillDuration < 0 ||
                !std::isfinite(joinDuration) || joinDuration < 0 ||
                !std::isfinite(mergeHeadway) || mergeHeadway < 0 ||
                !std::isfinite(returnDuration) || returnDuration < 0 ||
                std::any_of(propUses.begin(), propUses.end(), [](int count) { return count < 0; }) ||
                roadPoints.empty() || static_cast<int>(roadPoints.size()) != boardPoints)
                throw std::invalid_argument("level config");
            double before = -1;
            for (const auto& point : roadPoints) {
                if (!std::isfinite(point.distance) || point.distance < 0 || point.distance <= before ||
                    point.distance >= roadLength || point.segmentId < 0)
                    throw std::invalid_argument("road point");
                before = point.distance;
            }
        }
    };

    //每辆车单独记录行程和本段空位，甲车结束时不能把乙车尚未结束的空位一起补上
    struct CarMotion {
        double exitStart = 0, roadStart = 0, leaveStart = 0; //开始出库、开始本趟行驶和开始离场的逻辑时刻
        std::uint64_t dispatchSeq = 0; //发车序号，同刻争果时用来确定先后
        int nextPoint = 0; //本趟下一个尚未处理的路点下标
        std::optional<int> segmentId; //有值表示正在处理这一段，段末结算后清空
        std::vector<int> holes; //本车本段收走果蔬留下的空位
        double joinStart = 0, waitStart = 0; //连接引道开始、从轨道终点回候车位开始的时刻
        bool resumed = false; //续跑车从候车位上引道，新发车辆从停车场出口上引道
        int resumeSlotCount = 0; //续跑起步时的名额布局，之后扩位不能拖动已离位车辆的起点。
    };
    //同一触达时刻按下面的枚举顺序处理，先结束旧路段再经过新路点
    enum class StepEventType {ParkingEnd, JoinEnd, SegmentEnd, Pass, TripEnd, WaitReady, CarExited};
    //保存本步中一辆车到达某个时刻的事件，汇总后统一排序
    struct StepEvent {
        double hitTime; //实际触达时刻，使用本关逻辑时间
        StepEventType type; //经过、段末或离场等事件类型
        std::uint64_t dispatchSeq; //产生事件的车辆发车序号
        int carId, roadPoint; //车号和路点号，不涉及路点时使用-1
    };
    //同一次经过收走的果蔬作为一批，全部飞到车厢后才结束这批收集动画
    struct PickBatch {
        int carId, pickId; //收集车辆的车号，以及用第一颗果蔬编号登记的批次号
        std::vector<Fruit> fruits; //实际收走的果蔬，视图凭原格号播放飞入车厢的动画
    };
    //一次逻辑步进的实际结果，控制器把收集批次和补位批次分别交给视图
    struct StepResult {
        std::vector<PickBatch> picks; //本步各车实际产生的收集批次
        std::vector<RefillBatch> batches; //本步需要交给视图播放的补位批次
    };
    //首次判胜或判负时固定下来的结算统计，后续通知不能改写它
    struct ResultReport {
        GameResult result = GameResult::Playing; //本局最终结果
        int remaining = 0, loaded = 0, occupiedSlots = 0; //剩余目标、全部车辆已装数量和占用的候车名额
        std::uint64_t boardVersion = 0; //结算时的棋盘版本
        int removedByProps = 0; //被道具移除的目标单独计数，不能算成车辆装载
    };
    //一整关的存档数据，包含上下区域、车辆、路段和结算状态
    struct LevelSnapshot {
        int schemaVersion = 3; //加入可变候车槽与扩位次数守恒，旧格式不能冒充新存档
        int slotExpandUses = 0;
        double slotExpandTime = -1; //尚未扩位为-1，扩位时刻供续跑起点在读档后精确重建。
        std::uint64_t seed = 0;
        std::string levelId; //存档对应的关卡标识
        int configRevision = 0; //保存时使用的关卡配置版本
        double time = 0; //保存时的逻辑时间，不包含后台停留时间
        std::uint64_t nextDispatchSeq = 1; //恢复后分配给下一辆出发车辆的序号
        std::vector<CarSnapshot> cars; //每辆车的颜色、容量、载量和状态
        std::vector<std::optional<int>> slots; //每个候车位保存车号，空值表示该名额可用
        std::vector<CarMotion> motions; //各车的道路进度、阶段时刻和本段空位
        BoardSnapshot board; //收集区格位和入口进度
        DispatchSnapshot dispatch; //发车区占格、预约和出库进度
        std::optional<ResultReport> finalReport; //有值表示保存前已经判定终局
        bool resultDelivered = false; //宿主已经收到的结算，读档后不能再发一次
        double nextMergeTime = 0; //已预约的下一次最早可上轨时刻
        std::array<int, 3> propUses{};
        std::array<int, 7> removedByProps{};
    };

    //管理一整关，把派车、出库、收集、补位、名额和胜负连起来
    class LevelModel {
    public:
        //接收本关车队、发车区和收集区，载入时先核对车号数量及道路配置
        LevelModel(std::vector<Car> cars, std::unique_ptr<DispatchSource> parking,
                   std::unique_ptr<Board> board, LevelConfig config,
                   std::vector<std::shared_ptr<const IPropStrategy>> props = {})
            : l_cars(std::move(cars)), l_parking(std::move(parking)), l_board(std::move(board)),
              l_config(std::move(config)), l_slots(std::max(0, l_config.slotCount)), l_motions(l_cars.size()),
              l_propStrategies(std::move(props)), l_propUses(l_config.propUses), l_slotExpandUses(l_config.maxSlotExpansions) {
            if (!l_board || !l_parking || l_cars.empty() ||
                l_parking->CarCount() != static_cast<int>(l_cars.size())) throw std::invalid_argument("level objects");
            l_config.Validate(l_board->RoadPointCount());
            l_totalTargets = l_board->RemainingTargets();
            l_initialByColor = l_board->RemainingByColor();
            std::set<PropType> registered;
            for (const auto& prop : l_propStrategies)
                if (!prop || !registered.insert(prop->type()).second)
                    throw std::invalid_argument("duplicate prop strategy");
        }
        //获取关卡内全部车辆，只读显示载量和状态
        const std::vector<Car>& cars() const { return l_cars; }
        //获取候车名额占用情况，空值表示可用
        const std::vector<std::optional<int>>& slots() const { return l_slots; }
        int slotExpandUses() const { return l_slotExpandUses; }
        double slotExpandTime() const { return l_slotExpandTime; }
        bool CanExpandSlot() const { return !l_paused && !l_finalReport && l_slotExpandUses>0; }
        bool ExpandWaitingSlot() {
            if(!CanExpandSlot()) return false;
            l_slots.emplace_back();--l_slotExpandUses;
            l_slotExpandTime=l_time;
            return true;
        }
        //取得本关收集区的只读信息
        const Board& board() const { return *l_board; }
        //取得发车区只读信息，视图可据此显示出库过程中的占格
        const DispatchSource& parking() const { return *l_parking; }
        //显示层读取同一份数值，配合逻辑时长播放动画
        const LevelConfig& config() const { return l_config; }
        //没有值表示尚未结算，有值时只读既定结果
        const std::optional<ResultReport>& finalReport() const { return l_finalReport; }
        double time() const { return l_time; }
        const CarMotion& motion(int id) const { return l_motions.at(id); }
        bool canResume(int id) const { return ValidCar(id) && CanResume(id); }
        int propUses(PropType type) const {
            int index = static_cast<int>(type);
            return index >= 0 && index < 3 ? l_propUses[index] : 0;
        }
        bool HasValidPropTarget(PropType type) const {
            auto found = std::find_if(l_propStrategies.begin(), l_propStrategies.end(),
                [type](const auto& strategy) { return strategy->type() == type; });
            return propUses(type) > 0 && found != l_propStrategies.end() &&
                   (*found)->HasValidTarget({*l_board, l_cars, *l_parking});
        }
        std::vector<int> PropTargets(PropType type, const std::vector<int>& requested) const {
            if (!HasValidPropTarget(type)) return {};
            auto found = std::find_if(l_propStrategies.begin(), l_propStrategies.end(),
                [type](const auto& strategy) { return strategy->type() == type; });
            return (*found)->SelectTargets({*l_board, l_cars, *l_parking}, requested);
        }
        bool HasEnoughCapacity() const { //关卡调参时按颜色核对总容量，容量不足的配置不能作为正常关卡发布
            auto targets = l_board->RemainingByColor();
            std::array<int, 7> capacity{};
            for (const auto& car : l_cars)
                if (car.state() != CarState::Exited)
                    capacity[static_cast<int>(car.color())] += car.available();
            for (std::size_t color = 0; color < capacity.size(); ++color)
                if (capacity[color] < targets[color]) return false;
            return true;
        }
        bool paused() const { return l_paused; }
        void SetPaused(bool paused) { l_paused = paused; }

        //检查车能否出场、有没有候车名额，成功后才预约通道并进入出库阶段
        SendResult SendCar(int carId) {
            //暂停、终局、无效车号或目标已收清时，不接受新派车
            if (l_paused || l_finalReport || !ValidCar(carId) || l_board->RemainingTargets() == 0)
                return SendResult::Invalid;
            Car& car = l_cars[carId];
            //等待车只检查续跑条件，不能重新占一个候车名额
            if (car.state() == CarState::Waiting) {
                if (!CanResume(carId)) return SendResult::Invalid;
                l_motions[carId].dispatchSeq = l_nextDispatchSeq++;
                l_motions[carId].resumeSlotCount = static_cast<int>(l_slots.size());
                QueueJoin(carId, l_time, true);
                return SendResult::Sent; //保留原车位，不再检查停车场
            }
            if (car.state() != CarState::Parked) return SendResult::Invalid;
            if (!l_parking->CanExit(carId)) return SendResult::Blocked;
            auto slot = std::find(l_slots.begin(), l_slots.end(), std::nullopt);
            if (slot == l_slots.end()) return SendResult::NoSlot;
            if (!l_parking->ReserveExit(carId)) return SendResult::Blocked;
            car.StartExit();
            //先把候车名额记给本车，出库过程中也保留这个名额
            *slot = carId;
            l_motions[carId].exitStart = l_time;
            l_motions[carId].dispatchSeq = l_nextDispatchSeq++;
            return SendResult::Sent;
        }
        //dt表示本次经过的秒数，模型在同一逻辑线程统一推进所有车辆
        StepResult Step(double dt) {
            StepResult result;
            if (l_paused || l_finalReport || !std::isfinite(dt) || dt <= 0) return result;
            double endTime = l_time + std::min(dt, 0.05); //逻辑单步最多推进0.05秒
            std::vector<StepEvent> events;
            for (int id = 0; id < static_cast<int>(l_cars.size()); ++id) CollectEvents(id, endTime, events);
            //同一步先汇总全部车跨过的点，再按触达时刻、事件类型、发车序号和车号处理
            auto earlier = [](const StepEvent& a, const StepEvent& b) {
                return std::tie(a.hitTime, a.type, a.dispatchSeq, a.carId, a.roadPoint) <
                       std::tie(b.hitTime, b.type, b.dispatchSeq, b.carId, b.roadPoint);
            };
            //每次取当前最早的事件，若中途新增离场事件，也放入同一顺序重新比较
            while (!events.empty()) {
                std::sort(events.begin(), events.end(), earlier);
                StepEvent event = events.front();
                events.erase(events.begin());
                ProcessEvent(event, result);
                //本步中途刚满载的车，也可能在本步结束前完成离场，需要补登记离场事件
                if (l_cars[event.carId].state() == CarState::Leaving) {
                    double time = ExitTime(event.carId);
                    if (time <= endTime && event.type != StepEventType::CarExited &&
                        std::none_of(events.begin(), events.end(), [&](const StepEvent& item) {
                            return item.carId == event.carId && item.type == StepEventType::CarExited;
                        })) events.push_back({time, StepEventType::CarExited,
                            l_motions[event.carId].dispatchSeq, event.carId, -1});
                }
                //新阶段的事件不能在旧阶段预估，完成出库/合并/整趟结束后才继续登记
                CarState now = l_cars[event.carId].state();
                if ((event.type == StepEventType::ParkingEnd && now == CarState::Joining) ||
                    (event.type == StepEventType::JoinEnd && now == CarState::Driving) ||
                    (event.type == StepEventType::TripEnd && now == CarState::Returning))
                    CollectEvents(event.carId, endTime, events);
            }
            l_time = endTime;
            for (int id = 0; id < static_cast<int>(l_cars.size()); ++id)
                if (l_cars[id].state() == CarState::ExitingParking)
                    l_parking->AdvanceExit(id, (l_time - l_motions[id].exitStart) * l_config.exitSpeed);
            return result;
        }
        //按本趟起步时刻算沿路距离，显示层结合车辆状态读取并映射到画面
        double RoadDistance(int carId) const {
            if (!ValidCar(carId)) return 0;
            return std::clamp((l_time - l_motions[carId].roadStart) * l_config.roadSpeed, 0.0, l_config.roadLength);
        }
        //只结束这一批果蔬飞入车厢的等待，重复通知不会结束另一批
        void OnPickFinished(int pickId) { l_pendingPicks.erase(pickId); }
        //先按批次解锁，再让收集区重算延后的请求，终局时只允许解锁收尾
        std::vector<RefillBatch> OnRefillFinished(int refillId) {
            l_board->FinishRefill(refillId);
            if (l_finalReport) return {}; //终局后只收尾已接受批次，不能再生成补位
            return l_board->RetryRefill(OpenCells());
        }
        std::optional<StepResult> UseProp(PropType type, const std::vector<int>& targets = {}) {
            if (l_paused || l_finalReport || !HasValidPropTarget(type)) return {};
            auto strategy = *std::find_if(l_propStrategies.begin(), l_propStrategies.end(),
                [type](const auto& value) { return value->type() == type; });
            auto ids = strategy->SelectTargets({*l_board, l_cars, *l_parking}, targets);
            if (ids.empty()) return {};
            if (strategy->ChangesParking()) {
                if (!strategy->ApplyParking(*l_parking, ids)) return {};
                --l_propUses[static_cast<int>(type)];
                return StepResult{}; //换位只改停车几何，不移除果蔬，也不占用候车名额
            }
            std::set<int> unique;
            PickBatch pick{-1-static_cast<int>(type), -1, {}};
            //整批先验证再移除，失败选择不能扣次数，也不能留下半份效果
            for (int id : ids) {
                auto fruit = std::find_if(l_board->fruits().begin(), l_board->fruits().end(),
                    [id](const Fruit& item) { return item.id == id; });
                if (fruit == l_board->fruits().end() || !unique.insert(id).second ||
                    l_board->IsCellLocked(fruit->cellId)) return {};
                pick.fruits.push_back(*fruit);
            }
            for (const auto& fruit : pick.fruits) {
                l_board->TakeFruit(fruit.id);
                ++l_removedByProps[static_cast<int>(fruit.color)];
            }
            --l_propUses[static_cast<int>(type)];
            pick.pickId = pick.fruits.front().id;
            l_pendingPicks.insert(pick.pickId);
            StepResult result;
            result.picks.push_back(std::move(pick));
            result.batches = l_board->EndPass(OpenCells());
            return result;
        }

        //先等确有结束时刻的动作，再检查持位车和可发车辆，首次得出结果时冻结统计
        GameResult CheckResult() {
            if (l_finalReport) return l_finalReport->result;
            if (l_paused) return GameResult::Playing; //规则/手动暂停冻结判定，不能因CanExpandSlot暂禁而误判。
            //最后一批果蔬还没飞完或补位还在播放时，暂不结算胜负
            if (!l_pendingPicks.empty() || l_board->IsPendingRefill()) return GameResult::Playing;
            for (const auto& car : l_cars)
                if (car.state() == CarState::ExitingParking || car.state() == CarState::Joining ||
                    car.state() == CarState::Returning || car.state() == CarState::Leaving ||
                    (l_board->RemainingTargets() == 0 && car.state() == CarState::Driving))
                    return GameResult::Playing;
            if (l_board->RemainingTargets() == 0) return Finish(GameResult::Win);
            for (int id = 0; id < static_cast<int>(l_cars.size()); ++id) {
                CarState state = l_cars[id].state();
                //本段已有空位但段末还没到，需要等这个有限的补位结算机会
                if (state == CarState::Driving && !l_motions[id].holes.empty()) return GameResult::Playing;
                if ((state == CarState::Driving && (HasFutureMatch(id, l_motions[id].nextPoint) ||
                        (l_config.allowWaitingReuse && HasFutureMatch(id, 0)))) ||
                    CanResume(id)) return GameResult::Playing;
            }
            //满位但尚可扩位，且有合法出库车时仍有救场机会；不能提前判负。
            bool canDispatchMore=std::find(l_slots.begin(),l_slots.end(),std::nullopt)!=l_slots.end() || CanExpandSlot();
            if (canDispatchMore)
                for (int id = 0; id < static_cast<int>(l_cars.size()); ++id)
                    if (l_cars[id].state() == CarState::Parked && l_parking->CanExit(id)) return GameResult::Playing;
            //道具是否还能救场统一查询策略，LevelModel不按PropType写死分支
            for (const auto& strategy : l_propStrategies)
                if (HasValidPropTarget(strategy->type()) && (!strategy->ChangesParking() ||
                    (canDispatchMore && strategy->HasParkingExit({*l_board,l_cars,*l_parking})))) return GameResult::Playing;
            //普通行驶本身不能拖延判负，只等确实有收集机会的后续路线或有限过渡
            return Finish(GameResult::Lose);
        }
        void FinishAnimations() { //后台存档或跳过动画时，按已提交的最终格位收尾
            l_pendingPicks.clear();
            l_board->FinishAllRefills();
            if (l_finalReport) return;
            while (!l_board->RetryRefill(OpenCells()).empty()) l_board->FinishAllRefills();
        }
        //仍有收集或补位动画时返回空，控制器可先快进到逻辑最终态再导出
        std::optional<LevelSnapshot> ExportSnapshot() const {
            //最后一批果蔬还没飞完或补位还在播放时，暂不结算胜负
            if (!l_pendingPicks.empty() || l_board->IsPendingRefill()) return {};
            LevelSnapshot data;
            data.levelId = l_config.levelId;
            data.configRevision = l_config.revision;
            data.seed = l_config.seed;
            data.time = l_time;
            data.nextDispatchSeq = l_nextDispatchSeq;
            for (const auto& car : l_cars) data.cars.push_back(car.Save());
            data.slots = l_slots;
            data.slotExpandUses = l_slotExpandUses;
            data.slotExpandTime = l_slotExpandTime;
            data.motions = l_motions;
            data.board = l_board->Save();
            data.dispatch = l_parking->Save();
            data.finalReport = l_finalReport;
            data.nextMergeTime = l_nextMergeTime;
            data.propUses = l_propUses;
            data.removedByProps = l_removedByProps;
            return data;
        }
        //先在车辆、收集区和发车区的副本上核对，成功后一次替换整关
        bool Restore(const LevelSnapshot& data) {
            if(!std::isfinite(data.slotExpandTime) || (data.slotExpandTime!=-1 && (data.slotExpandTime<0 || data.slotExpandTime>data.time)) ||
                (data.slots.size()>static_cast<std::size_t>(l_config.slotCount))!=(data.slotExpandTime>=0)) return false;
            if (data.schemaVersion != 3 || data.levelId != l_config.levelId ||
                data.configRevision != l_config.revision || data.seed!=l_config.seed || !std::isfinite(data.time) || data.time < 0 ||
                data.cars.size() != l_cars.size() || data.motions.size() != l_motions.size() ||
                data.slots.size()<static_cast<std::size_t>(l_config.slotCount) ||
                data.slots.size()>static_cast<std::size_t>(l_config.slotCount+l_config.maxSlotExpansions) ||
                data.slotExpandUses<0 || data.slotExpandUses>l_config.maxSlotExpansions ||
                data.slots.size()+data.slotExpandUses!=static_cast<std::size_t>(l_config.slotCount+l_config.maxSlotExpansions) || data.nextDispatchSeq == 0 ||
                data.dispatch.active.size() != l_cars.size() ||
                data.dispatch.departed.size() != l_cars.size() ||
                !std::isfinite(data.nextMergeTime) || data.nextMergeTime < 0 ||
                data.nextMergeTime > data.time + l_config.joinDuration + data.slots.size()*l_config.mergeHeadway + 0.000001 ||
                (data.resultDelivered && !data.finalReport)) return false;
            for (int i = 0; i < 3; ++i)
                if (data.propUses[i] < 0 || data.propUses[i] > l_config.propUses[i]) return false;
            for (int count : data.removedByProps) if (count < 0) return false;
            auto cars = l_cars;
            auto board = l_board->Clone();
            auto parking = l_parking->Clone();
            if (!board->Restore(data.board) || !parking->Restore(data.dispatch)) return false;
            //检查候车位里是否重复登记同一辆车，再核对车状态是否确实需要持位
            std::set<int> holders;
            std::set<std::uint64_t> sequences;
            int total = board->RemainingTargets();
            auto totalsByColor = board->RemainingByColor();
            for (auto id : data.slots)
                if (id && (!ValidCar(*id) || !holders.insert(*id).second)) return false;
            for (int id = 0; id < static_cast<int>(cars.size()); ++id) {
                if (!cars[id].Restore(data.cars[id])) return false;
                total += cars[id].loaded();
                totalsByColor[static_cast<int>(cars[id].color())] += cars[id].loaded();
                CarState state = cars[id].state();
                const auto& motion = data.motions[id];
                if(motion.resumed && (motion.resumeSlotCount<l_config.slotCount || motion.resumeSlotCount>static_cast<int>(data.slots.size()))) return false;
                if(motion.resumed && motion.resumeSlotCount>l_config.slotCount && (data.slotExpandTime<0 || motion.joinStart<data.slotExpandTime)) return false;
                bool needsSlot = state != CarState::Parked && state != CarState::Exited;
                if (needsSlot != (holders.count(id) != 0) || motion.nextPoint < 0 ||
                    motion.nextPoint > static_cast<int>(l_config.roadPoints.size()) ||
                    !std::isfinite(motion.exitStart) || !std::isfinite(motion.roadStart) ||
                    !std::isfinite(motion.leaveStart) || motion.dispatchSeq >= data.nextDispatchSeq ||
                    !std::isfinite(motion.joinStart) || !std::isfinite(motion.waitStart) ||
                    data.dispatch.active[id] != (state == CarState::ExitingParking) ||
                    data.dispatch.departed[id] != (state != CarState::Parked && state != CarState::ExitingParking))
                    return false;
                if ((state == CarState::Parked && cars[id].loaded() != 0) ||
                    ((state == CarState::Leaving || state == CarState::Exited) && cars[id].available() != 0) ||
                    ((state == CarState::Driving || state == CarState::Waiting || state == CarState::Joining ||
                        state == CarState::Returning) && cars[id].available() == 0) ||
                    (state != CarState::Parked && (motion.dispatchSeq == 0 ||
                        !sequences.insert(motion.dispatchSeq).second))) return false;
                if (state == CarState::Driving) {
                    if (motion.roadStart > data.time ||
                        motion.roadStart + l_config.roadLength / l_config.roadSpeed <= data.time) return false;
                    int passed = 0;
                    for (const auto& point : l_config.roadPoints)
                        if (motion.roadStart + point.distance / l_config.roadSpeed <= data.time) ++passed;
                    if (passed != motion.nextPoint) return false;
                }
                if (state == CarState::ExitingParking &&
                    (motion.exitStart > data.time || std::abs(data.dispatch.progress[id] -
                        (data.time - motion.exitStart) * l_config.exitSpeed) > 0.000001)) return false;
                if (state == CarState::Joining && (motion.joinStart > data.time || motion.roadStart <= data.time ||
                    motion.roadStart + 0.000001 < motion.joinStart + l_config.joinDuration || motion.nextPoint != 0)) return false;
                if (state == CarState::Returning && (motion.waitStart > data.time ||
                    motion.waitStart + l_config.returnDuration <= data.time)) return false;
                if (state == CarState::Waiting &&
                    motion.nextPoint != static_cast<int>(l_config.roadPoints.size())) return false;
                if (state == CarState::Leaving && motion.leaveStart > data.time) return false;
                for (int cell : motion.holes)
                    if (cell < 0 || cell >= board->CellCount())
                        return false;
            }
            //当前目标与已装果蔬总和要和开局一致，避免读档丢失或凭空增加果蔬
            int removed = 0;
            for (int color = 0; color < 7; ++color) {
                removed += data.removedByProps[color];
                if (totalsByColor[color] + data.removedByProps[color] != l_initialByColor[color]) return false;
            }
            if (total + removed != l_totalTargets) return false;
            //合并预约和已经上轨的车辆共同核对间隔，读档不能把两辆车塞进同一个位置
            std::vector<double> starts;
            for (int id = 0; id < static_cast<int>(cars.size()); ++id)
                if (cars[id].state() == CarState::Joining || cars[id].state() == CarState::Driving ||
                    cars[id].state() == CarState::Leaving) starts.push_back(data.motions[id].roadStart);
            std::sort(starts.begin(), starts.end());
            for (std::size_t i = 1; i < starts.size(); ++i)
                if (starts[i] - starts[i-1] + 0.000001 < l_config.mergeHeadway) return false;
            if (!starts.empty() && data.nextMergeTime + 0.000001 < starts.back() + l_config.mergeHeadway) return false;
            if (data.finalReport) {
                const auto& report = *data.finalReport;
                if ((report.result != GameResult::Win && report.result != GameResult::Lose) ||
                    report.loaded != total - board->RemainingTargets() ||
                    report.remaining != board->RemainingTargets() ||
                    report.occupiedSlots != static_cast<int>(holders.size()) ||
                    report.boardVersion != data.board.version ||
                    report.removedByProps != removed ||
                    ((report.result == GameResult::Win) != (report.remaining == 0))) return false;
                if(report.result==GameResult::Lose) {
                    //用待恢复副本走同一判定，避免存档校验和真实败局各维护一套道具条件。
                    LevelModel probe(cars,parking->Clone(),board->Clone(),l_config,l_propStrategies);
                    probe.l_slots=data.slots;probe.l_slotExpandUses=data.slotExpandUses;probe.l_propUses=data.propUses;
                    probe.l_slotExpandTime=data.slotExpandTime;
                    probe.l_motions=data.motions;probe.l_time=data.time;
                    if(probe.CheckResult()!=GameResult::Lose) return false;
                }
            }
            //所有模块核对通过才替换整关，失败时正在玩的关卡仍保持原状态
            l_cars.swap(cars);
            l_board.swap(board);
            l_parking.swap(parking);
            l_slots = data.slots;
            l_slotExpandUses = data.slotExpandUses;
            l_slotExpandTime = data.slotExpandTime;
            l_motions = data.motions;
            l_time = data.time;
            l_nextDispatchSeq = data.nextDispatchSeq;
            l_finalReport = data.finalReport;
            l_nextMergeTime = data.nextMergeTime;
            l_propUses = data.propUses;
            l_removedByProps = data.removedByProps;
            l_pendingPicks.clear();
            return true;
        }
    private:
        bool ValidCar(int id) const { return id >= 0 && id < static_cast<int>(l_cars.size()); }
        void QueueJoin(int id, double time, bool resumed) {
            if (!l_cars[id].StartJoining()) return;
            double start = std::max(time + l_config.joinDuration, l_nextMergeTime);
            l_nextMergeTime = start + l_config.mergeHeadway;
            StartTrip(id, start);
            l_motions[id].joinStart = time;
            l_motions[id].resumed = resumed;
        }
        double ExitTime(int id) const {
            //满载后仍按同一roadSpeed开到轨道出口，之后才开始最后的离场动画
            const auto& motion = l_motions[id];
            return std::max(motion.leaveStart, motion.roadStart + l_config.roadLength/l_config.roadSpeed)
                   + l_config.leaveDuration;
        }
        //只重置本趟路点和路段记录，等待车续跑时原载量与车位仍然保留
        void StartTrip(int id, double time) {
            auto& motion = l_motions[id];
            motion.roadStart = time;
            motion.nextPoint = 0;
            motion.segmentId.reset();
            motion.holes.clear();
        }
        //从指定路点开始查完整后续路线，找到已解锁的同色果蔬才算还有收集机会
        bool HasFutureMatch(int id, int firstPoint) const {
            const Car& car = l_cars[id];
            if (car.available() == 0) return false;
            for (int point = firstPoint; point < static_cast<int>(l_config.roadPoints.size()); ++point)
                for (const auto& fruit : l_board->FindReachable(point))
                    if (fruit.color == car.color()) return true;
            return false;
        }
        //派车和判负共用等待车续跑条件，开关开启且下一趟确有同色可收才允许
        bool CanResume(int id) const {
            return l_config.allowWaitingReuse && l_cars[id].state() == CarState::Waiting && HasFutureMatch(id, 0);
        }
        //合并各车尚未结束路段留下的空位，圆形补位时这些格子暂不填
        std::set<int> OpenCells() const {
            std::set<int> cells;
            for (const auto& motion : l_motions) cells.insert(motion.holes.begin(), motion.holes.end());
            return cells;
        }
        //把本车在步末前会到达的各个时刻收集起来，先不改变果蔬或装载量
        void CollectEvents(int id, double endTime, std::vector<StepEvent>& events) const {
            CarState state = l_cars[id].state();
            const auto& motion = l_motions[id];
            double roadStart = motion.roadStart;
            //只把本步结束前能触达的事件放入列表，真正执行时再统一排序
            auto add = [&](double time, StepEventType type, int point) {
                if (time <= endTime) events.push_back({time, type, motion.dispatchSeq, id, point});
            };
            if (state == CarState::Leaving) {
                add(ExitTime(id), StepEventType::CarExited, -1);
                return;
            }
            if (state == CarState::Joining) {
                add(motion.roadStart, StepEventType::JoinEnd, -1);
                return;
            }
            if (state == CarState::Returning) {
                add(motion.waitStart + l_config.returnDuration, StepEventType::WaitReady, -1);
                return;
            }
            if (state == CarState::ExitingParking) {
                add(motion.exitStart + l_parking->ExitDistance(id) / l_config.exitSpeed, StepEventType::ParkingEnd, -1);
                return;
            } else if (state != CarState::Driving) return;
            for (int point = motion.nextPoint; point < static_cast<int>(l_config.roadPoints.size()); ++point) {
                const auto& p = l_config.roadPoints[point];
                //使用路点距离除以速度计算触达时刻，一步跨多个点时逐个登记
                double time = roadStart + p.distance / l_config.roadSpeed;
                if (point > 0 && l_config.roadPoints[point - 1].segmentId != p.segmentId)
                    add(time, StepEventType::SegmentEnd, point - 1);
                add(time, StepEventType::Pass, point);
            }
            //最后一段没有下一路点替它收口；同一步预登记，短测试道路也不能等到TripEnd。
            //nextPoint到尾且segmentId已清空后不再重复提交；事件执行时再次核对阶段。
            if(motion.nextPoint<static_cast<int>(l_config.roadPoints.size()) || motion.segmentId) {
                const auto& points=l_config.roadPoints;
                double last=points.back().distance;
                double gap=points.size()>1?last-points[points.size()-2].distance:std::min(.05,(l_config.roadLength-last)*.5);
                double tail=std::min(l_config.roadLength-1e-6,last+gap);
                if(tail>last) add(roadStart+tail/l_config.roadSpeed,StepEventType::SegmentEnd,static_cast<int>(points.size())-1);
            }
            add(roadStart + l_config.roadLength / l_config.roadSpeed, StepEventType::TripEnd, -1);
        }
        //只结束这辆车的本段空位，再把其他车未结束的空位交给收集区保护
        void EndSegment(int id, StepResult& result) {
            auto& motion = l_motions[id];
            bool collected = !motion.holes.empty();
            motion.holes.clear();
            motion.segmentId.reset();
            if (!collected) return;
            auto batches = l_board->EndPass(OpenCells());
            result.batches.insert(result.batches.end(), batches.begin(), batches.end());
        }
        //先找可接触果蔬，再统一按本车颜色和容量挑选，实际取到后才装车
        void OnCarPass(int id, int point, double time, StepResult& result) {
            Car& car = l_cars[id];
            auto& motion = l_motions[id];
            if (car.state() != CarState::Driving || point != motion.nextPoint) return;
            motion.nextPoint = point + 1;
            motion.segmentId = l_config.roadPoints[point].segmentId;
            auto fruits = l_board->FindReachable(point);
            //两侧同时符合但容量不足时，暂按格号从小到大取
            std::sort(fruits.begin(), fruits.end(),
                [](const Fruit& a, const Fruit& b) { return a.cellId < b.cellId; });
            PickBatch pick{id, -1, {}};
            std::vector<int> emptyCells;
            for (const auto& fruit : fruits) {
                if (car.available() == 0) break;
                if (fruit.color != car.color()) continue;
                auto cell = l_board->TakeFruit(fruit.id);
                //这颗果蔬没有实际取到，就不增加本车载量
                if (!cell) continue;
                car.load(1);
                pick.fruits.push_back(fruit);
                emptyCells.push_back(*cell);
                //路点空位同时记到本车本段，段末结算时与其他车分别处理
                motion.holes.push_back(*cell);
            }
            auto batches = l_board->AfterPass(emptyCells); //两侧都处理完才补位
            result.batches.insert(result.batches.end(), batches.begin(), batches.end());
            if (!pick.fruits.empty()) {
                //用第一颗果蔬的唯一编号登记本批，重复回调只会删除同一个记录
                pick.pickId = pick.fruits.front().id;
                l_pendingPicks.insert(pick.pickId);
                result.picks.push_back(std::move(pick));
            }
            //中途满载也先结算自己的段末，再开始驶出，名额等真正离场才释放
            if (car.available() == 0) {
                EndSegment(id, result);
                car.StartLeaving();
                motion.leaveStart = time;
            }
        }
        //全局排序后逐条处理，经过、段末、整趟结束和实际驶出各自结算
        void ProcessEvent(const StepEvent& event, StepResult& result) {
            int id = event.carId;
            Car& car = l_cars[id];
            switch (event.type) {
            case StepEventType::ParkingEnd:
                if (car.state() != CarState::ExitingParking) break;
                l_parking->AdvanceExit(id, l_parking->ExitDistance(id));
                QueueJoin(id, event.hitTime, false);
                break;
            case StepEventType::JoinEnd:
                if (car.state() == CarState::Joining) car.StartDriving();
                break;
            case StepEventType::SegmentEnd:
                if (car.state() == CarState::Driving && l_motions[id].segmentId) EndSegment(id, result);
                break;
            case StepEventType::Pass:
                OnCarPass(id, event.roadPoint, event.hitTime, result);
                break;
            case StepEventType::TripEnd:
                if (car.state() != CarState::Driving) break;
                EndSegment(id, result);
                car.StartReturning();
                l_motions[id].waitStart = event.hitTime;
                break;
            case StepEventType::WaitReady:
                car.FinishReturning();
                break;
            case StepEventType::CarExited:
                if (!car.MarkExited()) break;
                //确认这辆满载车实际驶出后，只释放它自己的候车名额
                for (auto& slot : l_slots) if (slot == id) slot.reset();
                break;
            }
        }
        //固定最终剩余目标、装载量和占位统计，后续CheckResult重复返回这个结果
        GameResult Finish(GameResult result) {
            ResultReport report;
            report.result = result;
            report.remaining = l_board->RemainingTargets();
            report.boardVersion = l_board->Save().version;
            for (int count : l_removedByProps) report.removedByProps += count;
            for (const auto& car : l_cars) report.loaded += car.loaded();
            for (auto slot : l_slots) if (slot) ++report.occupiedSlots;
            l_finalReport = report; //结算统计固定下来，终局后的通知只完成表现收尾
            return result;
        }
        std::vector<Car> l_cars; //保存关卡中的全部车辆，车号是数组下标
        std::unique_ptr<DispatchSource> l_parking; //本关独占的发车区，与道路候车名额分别管理
        std::unique_ptr<Board> l_board; //本关独占的果蔬收集区，通过基类接口使用具体布局
        LevelConfig l_config; //本关正在使用的规则和数值配置
        std::vector<std::optional<int>> l_slots; //每个候车位存占用它的车号，实际驶出才清空
        std::vector<CarMotion> l_motions; //各车独立的行程和路段记录
        int l_totalTargets = 0; //开局目标总数，读档时核对在场目标与已装数量的总和
        double l_time = 0; //已推进的逻辑时间，暂停时不增加
        std::uint64_t l_nextDispatchSeq = 1; //给下一辆新发车分配的序号
        std::set<int> l_pendingPicks; //尚未飞进车厢的收集批次，重复回调不会提前结束其他批次
        bool l_paused = false; //本关逻辑是否暂停
        std::optional<ResultReport> l_finalReport; //首次结算后保存结果，存在时禁止继续改变玩法状态
        std::vector<std::shared_ptr<const IPropStrategy>> l_propStrategies;
        std::array<int, 3> l_propUses{};
        int l_slotExpandUses = 0;
        double l_slotExpandTime = -1;
        std::array<int, 7> l_removedByProps{}, l_initialByColor{};
        double l_nextMergeTime = 0; //只在入口预约时间，不改变已经上轨车辆的匀速解析式
    };


    //视图View，只读模型并播放动画，具体画在哪里和使用什么素材由显示层决定
    class GameView {
    public:
        virtual ~GameView() = default;
        //按果蔬编号托管运动中的节点，静态刷新不能重置它们的位置或车厢挂点
        //读取模型状态更新静态画面，正在动画托管中的果蔬保持原播放过程
        virtual void ShowState(const LevelModel& model) const = 0;
        //显示通关或失败结果，由控制器保证本次只派发一次
        virtual void ShowResult(GameResult result) const = 0;
        //提示出车成功、被挡或名额已满
        virtual void ShowSend(SendResult result) const = 0;
        //异步播放时保存所需果蔬数据，整批飞进车厢后回调，跳过动画也要通知
        virtual void PlayPick(int carId, const std::vector<Fruit>& picked,
                              std::function<void()> onFinished) const = 0;
        //按波次播放补位，保存所需批次数据，结束后回传同一个refillId
        virtual void PlayRefill(const RefillBatch& batch,
                                std::function<void(int)> onFinished) const = 0;
        virtual void SetPaused(bool paused) = 0; //由显示层暂停或恢复本关全部动画
        virtual void CancelAnimations() = 0; //取消后按模型最终格位重建画面
    };

    //宿主App传入的回调接口，玩法通过它交回结算和存档数据
    struct HostContext {
        std::function<void(const ResultReport&)> onLevelEnded; //宿主接收一次结算报告
        std::function<void(const LevelSnapshot&)> save; //具体写文件或存入宿主账号由外层处理
    };

    //控制器Controller，将点击交给模型，再把整步结算结果交给视图显示
    class GameController : public std::enable_shared_from_this<GameController> {
    public:
        //每关通过Create创建控制器，用shared_ptr管理生存时间，进入关卡时也检查一次
        static std::shared_ptr<GameController> Create(std::shared_ptr<LevelModel> model,
                std::shared_ptr<GameView> view, HostContext host = {}) {
            if (!model || !view) throw std::invalid_argument("controller objects");
            auto game = std::shared_ptr<GameController>(
                new GameController(std::move(model), std::move(view), std::move(host)));
            game->Refresh();
            return game;
        }
        //接收玩家点击发车，把具体能否执行交给模型
        void OnCarClicked(int carId) {
            if (g_closed || g_model->paused() || g_model->finalReport()) return;
            g_view->ShowSend(g_model->SendCar(carId));
            Refresh();
        }
        bool OnExpandSlotClicked() {
            if(g_closed || !g_model->ExpandWaitingSlot()) return false;
            Refresh();return true;
        }
        //三个道具共用一个入口，模型执行成功后才刷新画面
        void OnPropClicked(PropType type, const std::vector<int>& targets = {}) {
            if (g_closed || g_model->paused() || g_model->finalReport()) return;
            auto result = g_model->UseProp(type, targets);
            if (result) Present(*result);
        }
        //先让模型完整结算这一步，再把实际收集与补位批次逐个交给视图
        void Step(double dt) {
            if (g_closed || g_model->paused()) return;
            if (g_skipNextDt) { g_skipNextDt = false; return; } //恢复后丢弃跨后台积累的第一帧时间
            StepResult result = g_model->Step(dt);
            Present(result);
        }
        //车辆收集与道具效果共用动画派发，逻辑移除后不能漏掉飞果和补位回调
        void Present(const StepResult& result) {
            //这一步正在派发动画，零时长动画同步回调时也先入队，等全部派发完再处理
            g_presenting = true;
            //回调不持有控制器的强引用，旧局退出后lock失败就跳过
            auto game = weak_from_this();
            auto epoch = g_epoch;
            for (const auto& pick : result.picks) {
                if (g_closed) break;
                g_view->PlayPick(pick.carId, pick.fruits, [game, epoch, id = pick.pickId]() {
                    if (auto live = game.lock()) live->OnAnimationFinished(false, id, epoch);
                });
            }
            ShowBatches(result.batches);
            g_presenting = false;
            DrainCompletions();
        }
        //统一暂停逻辑与表现，点击和步进此时都不继续执行
        void Pause() {
            if (g_closed || g_model->paused()) return;
            g_model->SetPaused(true); //先停逻辑和输入，再暂停画面上的动作
            g_view->SetPaused(true);
        }
        //恢复画面动作与逻辑入口，再处理暂停期间留在队列里的完成通知
        void Resume() {
            if (g_closed || !g_model->paused()) return;
            g_view->SetPaused(false);
            g_model->SetPaused(false);
            g_skipNextDt = true;
            DrainCompletions();
        }
        //取消表现前让旧回调失效，完成已经提交的批次后再导出稳定快照
        std::optional<LevelSnapshot> ExportSnapshot() {
            if (g_closed) return {};
            ++g_epoch; //取消前先让旧动画的完成通知失效
            g_completions.clear();
            g_view->CancelAnimations();
            g_model->FinishAnimations();
            g_view->ShowState(*g_model);
            auto data = g_model->ExportSnapshot();
            if (data) data->resultDelivered = g_reported;
            return data;
        }
        //模型读档成功后取消旧动画并重建画面，失败时保持当前局面
        bool Restore(const LevelSnapshot& data) {
            if (g_closed || !g_model->Restore(data)) return false;
            ++g_epoch; //同一个控制器读档时，也不能接受读档前的同号回调
            g_completions.clear();
            g_view->CancelAnimations();
            g_over = false;
            g_reported = data.resultDelivered;
            g_skipNextDt = true;
            Refresh();
            return true;
        }
        //先关闭入口并使旧回调失效，再取消本关画面动作
        void Close() {
            if (g_closed) return;
            g_closed = true;
            ++g_epoch;
            g_model->SetPaused(true);
            g_completions.clear();
            g_view->CancelAnimations();
        }
    private:
        GameController(std::shared_ptr<LevelModel> model, std::shared_ptr<GameView> view, HostContext host)
            : g_model(std::move(model)), g_view(std::move(view)), g_host(std::move(host)) {}
        //避免复制控制器后出现两份入口同时操作同一关
        GameController(const GameController&) = delete;

        //把模型返回的补位批次交给PlayRefill，回调只保存控制器的弱引用
        void ShowBatches(const std::vector<RefillBatch>& batches) {
            //回调不持有控制器的强引用，旧局退出后lock失败就跳过
            auto game = weak_from_this();
            auto epoch = g_epoch;
            for (const auto& batch : batches) {
                if (g_closed) break;
                g_view->PlayRefill(batch, [game, epoch, expected = batch.refillId](int id) {
                    if (id != expected) return;
                    if (auto live = game.lock()) live->OnAnimationFinished(true, id, epoch);
                });
            }
        }
        //先核对是否仍是当前局次，合法通知入队，不能在派发动画中途重入结算
        void OnAnimationFinished(bool refill, int id, std::uint64_t epoch) {
            if (g_closed || epoch != g_epoch) return;
            //true记补位完成，false记收集完成，队列中只保留批次标识
            g_completions.push_back({refill, id});
            if (!g_presenting && !g_draining && !g_model->paused()) DrainCompletions();
        }
        //按顺序处理完成通知，同步完成的动画也通过这一处统一收尾
        void DrainCompletions() {
            if (g_closed || g_draining || g_model->paused()) return;
            g_draining = true;
            while (!g_completions.empty() && !g_closed && !g_model->paused()) {
                auto item = g_completions.front();
                g_completions.pop_front();
                if (item.first) ShowBatches(g_model->OnRefillFinished(item.second));
                else g_model->OnPickFinished(item.second);
            }
            g_draining = false;
            Refresh(); //同步完成的动画也在整批派发后统一刷新，不会中途重入结算
        }
        //先刷新关卡画面，再检查胜负，结算报告和结果界面各自避免重复派发
        void Refresh() {
            if (g_closed) return;
            g_view->ShowState(*g_model);
            if (g_closed || g_over || g_model->paused()) return;
            GameResult result = g_model->CheckResult();
            if (result == GameResult::Playing) return;
            //结果界面只派发一次，后续正常回调仍可请求刷新静态画面
            g_over = true;
            g_view->ShowResult(result);
            if (!g_reported && g_host.onLevelEnded) {
                //先记录已上报，再调用宿主，防止宿主回调中再次进入结算
                g_reported = true;
                g_host.onLevelEnded(*g_model->finalReport());
            }
        }
        bool g_over = false, g_closed = false, g_presenting = false, g_draining = false; //分别记录已显示结果、已退关、正在派发动画、正在处理完成队列
        bool g_reported = false; //本次结果是否已经交给宿主，避免读档后重复上报
        bool g_skipNextDt = false; //恢复或读档后的首帧只丢弃积累时间
        std::uint64_t g_epoch = 0; //回调所属的局次标记，取消、读档或退关后递增
        std::deque<std::pair<bool, int>> g_completions; //动画完成队列，true表示补位，false表示收集，后面保存批次号
        std::shared_ptr<LevelModel> g_model; //控制器仍有回调在执行时，模型与视图也保持存活
        std::shared_ptr<GameView> g_view; //持有本关视图，由它管理图片节点和动画
        HostContext g_host; //宿主传入的结算与存档回调
    };

    class LevelSession { //宿主只需创建一关、步进、暂停、存档和退出
    public:
        //宿主创建一关时传入模块、配置和显示层，由会话组织模型与控制器
        LevelSession(std::vector<Car> cars, std::unique_ptr<DispatchSource> parking,
                std::unique_ptr<Board> board, LevelConfig config,
                std::shared_ptr<GameView> view, HostContext host = {},
                std::vector<std::shared_ptr<const IPropStrategy>> props = {})
            : s_model(std::make_shared<LevelModel>(std::move(cars), std::move(parking),
                  std::move(board), std::move(config), std::move(props))), s_host(std::move(host)) {
            s_controller = GameController::Create(s_model, std::move(view), s_host);
        }
        //会话销毁时沿用统一退出流程
        ~LevelSession() { Exit(); }
        //会话不允许复制，避免两份对象重复管理同一关
        LevelSession(const LevelSession&) = delete;
        LevelSession& operator=(const LevelSession&) = delete;
        void Step(double dt) { auto game = s_controller; if (game) game->Step(dt); }
        void OnCarClicked(int id) { auto game = s_controller; if (game) game->OnCarClicked(id); }
        bool OnExpandSlotClicked() { auto game=s_controller;return game && game->OnExpandSlotClicked(); }
        void OnPropClicked(PropType type, const std::vector<int>& targets = {}) {
            auto game = s_controller; if (game) game->OnPropClicked(type, targets);
        }
        const LevelModel* model() const { return s_model.get(); }
        void Pause() { auto game = s_controller; if (game) game->Pause(); }
        void Resume() { auto game = s_controller; if (game) game->Resume(); }
        //把稳定存档交给宿主，关卡已经退出时返回空
        std::optional<LevelSnapshot> ExportSnapshot() {
            auto game = s_controller;
            return game ? game->ExportSnapshot() : std::optional<LevelSnapshot>{};
        }
        //先导出快照，再调用宿主保存接口，文件格式和存储位置由外层决定
        bool Save() {
            auto data = ExportSnapshot();
            if (!data || !s_host.save) return false;
            s_host.save(*data);
            return true;
        }
        //通过仍存活的控制器核对并恢复整关
        bool Restore(const LevelSnapshot& data) {
            auto game = s_controller;
            return game && game->Restore(data);
        }
        //先取走操作入口，Close后旧回调只能失效返回，最后释放本关模型
        void Exit() {
            auto game = std::move(s_controller);
            if (game) game->Close(); //先停止入口并取消本关动作，再释放控制器和模型
            s_model.reset();
        }
    private:
        std::shared_ptr<LevelModel> s_model; //本局模型，由会话和控制器共同保持其生存时间
        std::shared_ptr<GameController> s_controller; //本局操作入口，退出时先关闭它
        HostContext s_host; //宿主提供的回调，Save通过它把快照交给外层保存
    };
}
