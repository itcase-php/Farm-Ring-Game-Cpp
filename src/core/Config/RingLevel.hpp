#pragma once
#include "FarmGame.hpp"
#include "Props/BasicProps.hpp"

namespace farm {
    enum class PlanActionType { Dispatch, Resume };
    struct PlanAction { PlanActionType type; int carId; };
    struct Point2 { double x = 0, y = 0; };
    inline Point2 Lerp(Point2 a, Point2 b, double t) { return {a.x+(b.x-a.x)*t, a.y+(b.y-a.y)*t}; }
    inline double Distance(Point2 a, Point2 b) { return std::hypot(a.x-b.x, a.y-b.y); }
    inline Point2 Bezier(Point2 a, Point2 b, Point2 c, Point2 d, double t) {
        return Lerp(Lerp(Lerp(a,b,t), Lerp(b,c,t),t), Lerp(Lerp(b,c,t), Lerp(c,d,t),t), t);
    }
    struct PathPose { Point2 position; double angle = 0; };
    inline double LerpAngle(double a, double b, double t) {
        return a+std::atan2(std::sin(b-a),std::cos(b-a))*t;
    }
    //入口/返程只平滑表现，不改上轨后的匀速模型；单调距离避免插值倒车
    inline double ApproachDistance(double length,double elapsed,double duration,double startSpeed,double endSpeed) {
        double t=std::clamp(elapsed/duration,0.0,1.0),average=length/duration;
        endSpeed=std::min(endSpeed,3*average);
        startSpeed=std::min(startSpeed,3*average);
        return (t*t*t-2*t*t+t)*duration*startSpeed+(-2*t*t*t+3*t*t)*length+
               (t*t*t-t*t)*duration*endSpeed;
    }
    //一次生成累计弧长；模型和视图都使用同一距离，不用每帧靠插值速度追赶逻辑
    struct DistancePath {
        std::vector<Point2> points;
        std::vector<double> lengths;
        void Add(Point2 p) {
            double before = lengths.empty() ? 0 : lengths.back();
            lengths.push_back(before + (points.empty() ? 0 : Distance(points.back(), p)));
            points.push_back(p);
        }
        double length() const { return lengths.empty() ? 0 : lengths.back(); }
        PathPose At(double distance) const {
            if (points.size() < 2) return {};
            distance = std::clamp(distance, 0.0, length());
            auto found = std::upper_bound(lengths.begin(), lengths.end(), distance);
            std::size_t right = std::min(std::max<std::size_t>(1, found-lengths.begin()), points.size()-1);
            double span = lengths[right]-lengths[right-1];
            double t = span > 0 ? (distance-lengths[right-1])/span : 0;
            auto direction=[&](std::size_t i) { return std::atan2(points[i].y-points[i-1].y,points[i].x-points[i-1].x); };
            double angle=direction(right);
            //取相邻切线的平分方向，跨采样点时车头不再一节一节跳转
            double begin=right>1?LerpAngle(direction(right-1),angle,0.5):angle;
            double end=right+1<points.size()?LerpAngle(angle,direction(right+1),0.5):angle;
            return {Lerp(points[right-1], points[right], t),LerpAngle(begin,end,t)};
        }
        void Curve(Point2 a, Point2 b, Point2 c, Point2 d, int samples = 36) {
            if (points.empty()) Add(a);
            for (int i = 1; i <= samples; ++i) Add(Bezier(a,b,c,d,static_cast<double>(i)/samples));
        }
    };

    struct RingGeometry {
        Point2 center{450, 520};
        double roadRenderWidth = 900.0, radialAspectY = 0.96;
        std::array<double,4> radii{215,267,329,400}, sizes{57,68,81,97};
        int slots = 16;
        std::array<double,4> endAngles{14,14,14,14}; //四圈共用方位；补位只改半径，不改变角度
        double parkingX = 112, parkingY = 1000, cellSize = 44;
        double waitingY = 842; //候车位与路沿保持留白，车辆/高亮/命中共用这一坐标
        int columns = 13, rows = 10;
        //给定加长轮廓整体向中心各让5px，保留长度/高度并满足Merge入口54.10px既有净空。
        std::array<Point2,2> leftCurb{{{321,692},{127,768}}}, rightCurb{{{579,692},{773,768}}};
        DistancePath road;
        std::vector<double> contacts;
        double RoadScale() const { return roadRenderWidth/1414.0; }
        double RoadOuterRadius() const { return 270.5*RoadScale(); }
        double RoadStroke() const { return 126.0*RoadScale(); }
        Point2 RoadDrawOrigin() const { return {center.x-697.5*RoadScale(),center.y-243.0*RoadScale()}; }
        Point2 RoadPixel(double x,double y) const {
            auto origin=RoadDrawOrigin();return {origin.x+x*RoadScale(),origin.y+y*RoadScale()};
        }
        double CounterScale() const { return roadRenderWidth*0.14/180; }
        Point2 CounterPosition(double x,double y) const {
            //蓝牌按0.70比例落在U形上环内居中位置，与四周路沿保持干净留白。
            return {center.x+(x-450)*CounterScale(),center.y+12.0*roadRenderWidth/900.0+(y-570)*CounterScale()};
        }
        void Validate() const {
            if(!std::isfinite(roadRenderWidth) || roadRenderWidth<=0 || roadRenderWidth>920 ||
               !std::isfinite(radialAspectY) || radialAspectY<0.92 || radialAspectY>1.0 ||
               slots!=16 || center.x!=450 || center.y!=520)
                throw std::invalid_argument("invalid road geometry");
            constexpr double pi=3.14159265358979323846;
            double delta=(pi+28*pi/180)/(slots-1),previousGap=0;
            for(int ring=0;ring<4;++ring) {
                if(!std::isfinite(radii[ring]) || !std::isfinite(sizes[ring]) || radii[ring]<=0 || sizes[ring]<=0 || endAngles[ring]!=14)
                    throw std::invalid_argument("invalid ring geometry");
                double chord=2*radii[ring]*std::sin(delta/2);
                if(sizes[ring]<0.90*chord || sizes[ring]>1.14*chord)
                    throw std::invalid_argument("fruit crowding or excessive same-ring gaps");
                if(ring>0) {
                    double gap=radii[ring]-radii[ring-1], gapY=gap*radialAspectY;
                    if(sizes[ring]<1.18*sizes[ring-1] || gapY<0.65*0.5*1.15*(sizes[ring-1]+sizes[ring]) || gap<=previousGap)
                        throw std::invalid_argument("fruit growth, exposure or tier thickness regression");
                    previousGap=gap;
                }
                for(int slot=0;slot<slots;++slot) {
                    auto p=FruitPosition(ring*slots+slot);
                    if(p.x-sizes[ring]/2<0 || p.x+sizes[ring]/2>900 || p.y-0.6*sizes[ring]<0 || p.y+0.6*sizes[ring]>1600)
                        throw std::invalid_argument("fruit rectangle clipped by canvas");
                }
            }
            if(sizes[3]<1.65*sizes[0] || radii[0]-0.5*sizes[0]<RoadOuterRadius()+6 ||
               radii[0]*radialAspectY-0.57*sizes[0]<242.0*RoadScale()+6)
                throw std::invalid_argument("outer fruit growth or road clearance regression");
        }
        double FruitAngle(int cell) const {
            constexpr double pi = 3.14159265358979323846;
            int ring = cell/slots, slot = cell%slots;
            double end = endAngles.at(ring)*pi/180;
            return pi-end + slot*(pi+2*end)/(slots-1);
        }
        Point2 FruitPosition(int cell) const {
            double angle=FruitAngle(cell),radius=radii.at(cell/slots);
            return {center.x+std::cos(angle)*radius,center.y+std::sin(angle)*radius*radialAspectY};
        }
        Point2 RefillPosition(int from,int to,double t) const {
            //模型只允许同槽相邻圈；表现沿同一条径向线下落，禁止横跨位置
            if (from-to!=slots || from%slots!=to%slots) throw std::logic_error("non-radial refill");
            return Lerp(FruitPosition(from),FruitPosition(to),t);
        }
        void BuildRoad() {
            constexpr double pi = 3.14159265358979323846;
            road = {}; contacts.clear();
            double a = 40*pi/180, radius = 208.0*RoadScale();
            Point2 start=RoadPixel(1273,579),end=RoadPixel(123,579);
            Point2 arcStart{center.x+radius*std::cos(a), center.y+radius*std::sin(a)};
            Point2 arcEnd{center.x-radius*std::cos(a), center.y+radius*std::sin(a)};
            road.Curve(start,RoadPixel(1090,482),{arcStart.x-56*RoadScale(),arcStart.y+68*RoadScale()},arcStart);
            std::vector<std::pair<double,int>> angles;
            for(int i=1;i<=128;++i) angles.push_back({a-(pi+2*a)*i/128,-1});
            for(int slot=slots-1;slot>=0;--slot) angles.push_back({FruitAngle(slot)-2*pi,slot});
            std::sort(angles.begin(),angles.end(),[](auto x,auto y) { return x.first>y.first; });
            for(auto item:angles) {
                Point2 p{center.x+radius*std::cos(item.first),center.y+radius*std::sin(item.first)};
                if(Distance(road.points.back(),p)>1e-8) road.Add(p);
                if(item.second>=0) contacts.push_back(road.length());
            }
            road.Curve(arcEnd,{arcEnd.x+56*RoadScale(),arcEnd.y+68*RoadScale()},RoadPixel(306,482),end);
        }
        Point2 ParkingCenter(const ParkingCar& car, double distance = 0) const {
            Point2 p{parkingX+(car.x+car.width/2.0)*cellSize,
                     parkingY+(rows-car.y-car.height/2.0)*cellSize};
            if (car.direction == Direction::Right) p.x += distance*cellSize;
            if (car.direction == Direction::Left) p.x -= distance*cellSize;
            if (car.direction == Direction::Up) p.y -= distance*cellSize;
            if (car.direction == Direction::Down) p.y += distance*cellSize;
            return p;
        }
        Point2 WaitingPosition(int slot,int totalSlots=5) const {
            return {totalSlots==6?136.0+slot*120:180.0+slot*135,waitingY};
        }
        DistancePath JoinPath(Point2 source, bool resumed) const {
            DistancePath path;
            if (resumed) {
                //先在自己的空隙内向前转出，再走候车排下方的通道，不穿过邻车
                Point2 turn{source.x+24,906};
                path.Curve(source,{source.x+24,source.y},{source.x+24,880},turn);
                path.Curve(turn,{turn.x,930},{840,980},{840,930});
            } else if (source.y<parkingY) {
                //竖向出库后沿上方空通道右转，直接接入卡口，不再绕到底部折返
                //出库车沿下层974通道右转，返程横段沿上层908通道，避免原916/918迎面贴行。
                Point2 turn{source.x+48,974};
                path.Curve(source,{source.x,source.y-18},{source.x+28,974},turn);
                path.Curve(turn,{turn.x+48,974},{720,974},{760,974});
                path.Curve({760,974},{800,974},{840,970},{840,930});
            }
            else if (source.x < center.x) {
                path.Curve(source, {40,source.y+100}, {45,1428}, {130,1428});
                path.Curve({130,1428},{650,1430},{840,1220},{840,930});
            } else path.Curve(source,{source.x+55,source.y},{840,source.y-45},{840,930});
            AppendMergeTail(path);
            return path;
        }
        void AppendMergeTail(DistancePath& path) const {
            path.Curve({840,930},{840,875},{840,850},{840,820});
            //最后一段切线对齐环形路入口，避免接入瞬间车头反向跳动
            auto entry=road.At(0);
            path.Curve({840,820},{840,790},
                {entry.position.x-std::cos(entry.angle)*40,entry.position.y-std::sin(entry.angle)*40},entry.position);
        }
        double MergeTailLength() const { DistancePath path;AppendMergeTail(path);return path.length(); }
        DistancePath ReturnPath(int slot,int totalSlots=5) const {
            DistancePath path;auto start=road.At(road.length());auto end=WaitingPosition(slot,totalSlots);
            //先绕开左侧短路沿，再从候车排下方返回自己的车位，不能横穿已有等待车
            path.Curve(start.position,{start.position.x+std::cos(start.angle)*50,start.position.y+std::sin(start.angle)*50},
                       {20,918},{80,918},72); //缩小道路后曲率更大，加密首段以保持入口切线精度
            path.Curve({80,918},{end.x-50,908},{end.x-24,908},{end.x-24,890});
            path.Curve({end.x-24,890},{end.x-24,866},{end.x-24,end.y},end);
            return path;
        }
    };

    struct RingLevelDefinition {
        std::uint64_t seed=48291037,requestedSeed=48291037,alternateSeed=48291038;
        bool generated=false;
        int roundIndex=1,minimumWaiting=0,peakWaiting=0,generationAttempts=0;
        LevelConfig config;
        RingGeometry geometry;
        CarCapacities capacities{2,3,4};
        std::vector<Color> carColors;
        std::vector<CarSize> carSizes;
        std::vector<ParkingCar> parkingCars;
        std::vector<Fruit> fruits;
        std::vector<int> winningSequence;
        std::vector<PlanAction> winningPlan;
        std::vector<Car> MakeCars() const {
            std::vector<Car> cars;
            for (std::size_t i = 0; i < carColors.size(); ++i) cars.emplace_back(carColors[i], carSizes[i], capacities);
            return cars;
        }
        std::unique_ptr<Board> MakeBoard() const {
            std::vector<int> slots;
            for (int i = geometry.slots-1; i >= 0; --i) slots.push_back(i);
            return std::make_unique<RingBoard>(4, geometry.slots, slots, fruits);
        }
        std::unique_ptr<DispatchSource> MakeParking() const {
            return std::make_unique<ParkingLot>(geometry.columns, geometry.rows, parkingCars);
        }
        std::shared_ptr<LevelModel> MakeModel() const {
            return std::make_shared<LevelModel>(MakeCars(), MakeParking(), MakeBoard(), config, BasicPropStrategies());
        }
        void Validate() const {
            geometry.Validate(); //JSON入口与内存构造共用同一组几何守卫，不能绕开视觉约束
            if (geometry.slots != 16 || fruits.size() != 64 || carColors.size() != 24 ||
                carColors.size() != carSizes.size() || carColors.size() != parkingCars.size() ||
                winningSequence.size() != carColors.size()) throw std::invalid_argument("level counts");
            auto model = MakeModel();
            auto required = model->board().RemainingByColor();
            std::array<int,7> actual{}, counts{};
            std::array<std::array<int,3>,7> sizes{};
            for (const auto& car : model->cars()) {
                actual[static_cast<int>(car.color())] += car.available();
                ++counts[static_cast<int>(car.color())];
                ++sizes[static_cast<int>(car.color())][static_cast<int>(car.Save().size)];
            }
            if (required != actual) throw std::invalid_argument("per-color capacity balance");
            for (Color color : {Color::Green,Color::Yellow,Color::Orange,Color::Red})
                if (required[static_cast<int>(color)] != 16 || counts[static_cast<int>(color)] != 6 ||
                    sizes[static_cast<int>(color)] != std::array<int,3>{3,2,1})
                    throw std::invalid_argument("per-color counts");
            if(capacities.small!=2 || capacities.medium!=3 || capacities.large!=4)
                throw std::invalid_argument("formal capacities must be 2/3/4");
            for(std::size_t id=0;id<parkingCars.size();++id) {
                const auto& car=parkingCars[id];
                bool horizontal=car.direction==Direction::Left || car.direction==Direction::Right;
                if((car.direction!=Direction::Right && car.direction!=Direction::Up) ||
                    (horizontal?car.height:car.width)!=2 ||
                    (horizontal?car.width:car.height)!=model->cars()[id].Save().capacity)
                    throw std::invalid_argument("car footprint differs from authored grid");
            }
            std::set<int> ids(winningSequence.begin(),winningSequence.end());
            if (ids.size() != 24 || *ids.begin() != 0 || *ids.rbegin() != 23)
                throw std::invalid_argument("winning sequence IDs");
            if (config.mergeHeadway*config.roadSpeed < 100)
                throw std::invalid_argument("merge headway below longest car clearance");
        }
    };
    inline std::uint64_t ParkingSignature(const RingLevelDefinition& level) {
        std::array<unsigned char,130> cells{};
        for(int id=0;id<24;++id) {
            const auto& car=level.parkingCars[id];
            auto code=static_cast<unsigned char>(1+static_cast<int>(level.carColors[id])+8*static_cast<int>(level.carSizes[id])+32*static_cast<int>(car.direction));
            for(int y=car.y;y<car.y+car.height;++y) for(int x=car.x;x<car.x+car.width;++x) cells[y*13+x]=code;
        }
        std::uint64_t hash=1469598103934665603ULL;for(auto code:cells) {hash^=code;hash*=1099511628211ULL;}return hash;
    }
}
