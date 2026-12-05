#include "LevelLoader.hpp"
#include "Config/ParkingGenerator.hpp"
#include <iostream>
#include <fstream>
#include <chrono>
#include <nlohmann/json.hpp>

namespace {
    int checks = 0;
    void Check(bool value, const char* message) {
        ++checks;
        if (!value) throw std::runtime_error(message);
    }
    //真正延迟完成通知，覆盖动画未结束时的模型锁和控制器完成队列
    class TimedView final : public farm::GameView {
    public:
        struct Task { double remaining; std::function<void()> done; };
        mutable std::vector<Task> tasks;
        mutable int results = 0;
        mutable farm::SendResult lastSend = farm::SendResult::Invalid;
        mutable const farm::LevelModel* model = nullptr;
        mutable std::vector<farm::Fruit> carOrigins;
        bool paused = false;
        void ShowState(const farm::LevelModel& state) const override { model = &state; }
        void ShowResult(farm::GameResult) const override { ++results; }
        void ShowSend(farm::SendResult value) const override { lastSend = value; }
        void PlayPick(int carId, const std::vector<farm::Fruit>& fruits, std::function<void()> done) const override {
            if(carId>=0) {
                for(const auto& fruit:fruits) Check(fruit.cellId>=0 && fruit.cellId<16 && fruit.color==model->cars()[carId].color(),"every car pick is inner-ring and color-matched");
                carOrigins.insert(carOrigins.end(),fruits.begin(),fruits.end());
            }
            tasks.push_back({0.32, std::move(done)});
        }
        void PlayRefill(const farm::RefillBatch& batch, std::function<void(int)> done) const override {
            int wave = 1;
            for (const auto& move : batch.moves) {Check(move.wave==1,"ring batches commit and unlock exactly one adjacent wave");wave = std::max(wave, move.wave);}
            tasks.push_back({wave*0.18, [done,batch]() { done(batch.refillId); }});
        }
        void SetPaused(bool value) override { paused = value; }
        void CancelAnimations() override { tasks.clear(); }
        void Advance(double dt) {
            if (paused) return;
            auto current = std::move(tasks); tasks.clear();
            for (auto& task : current) {
                task.remaining -= dt;
                if (task.remaining <= 0) task.done();
                else tasks.push_back(std::move(task));
            }
        }
    };
    struct Runner {
        std::shared_ptr<farm::LevelModel> model;
        std::shared_ptr<TimedView> view = std::make_shared<TimedView>();
        std::shared_ptr<farm::GameController> game;
        explicit Runner(std::shared_ptr<farm::LevelModel> value) : model(std::move(value)) {
            game = farm::GameController::Create(model, view);
        }
        void Tick(int count = 1) {
            for (int i = 0; i < count; ++i) { game->Step(0.025); view->Advance(0.025); }
        }
    };
    void FinishEffects(farm::LevelModel& model, const farm::StepResult& effects) {
        for (const auto& pick : effects.picks) model.OnPickFinished(pick.pickId);
        std::vector<farm::RefillBatch> batches = effects.batches;
        while (!batches.empty()) {
            auto batch = batches.back(); batches.pop_back();
            auto follow = model.OnRefillFinished(batch.refillId);
            batches.insert(batches.end(),follow.begin(),follow.end());
        }
    }
    void PlayLoop(const farm::RingLevelDefinition& level) {
        using namespace farm;
        Runner run(level.MakeModel());
        Check(run.model->board().fruits().size() == 64 && run.model->cars().size() == 24, "formal counts");
        Check(std::all_of(run.model->slots().begin(),run.model->slots().end(), [](auto slot) { return !slot; }), "empty opening 0/5");
        Check(std::all_of(run.model->cars().begin(),run.model->cars().end(), [](const auto& car) { return car.state()==CarState::Parked; }), "no preset road car");
        int blocked = 0;
        for (int id = 0; id < 24; ++id) if (!run.model->parking().CanExit(id)) ++blocked;
        Check(blocked >= 16, "dense parking keeps layered blocking and legal distracting exits");
        int horizontal=0,vertical=0,occupied=0;
        for(const auto& car:level.parkingCars) {
            if(car.direction==Direction::Left || car.direction==Direction::Right) ++horizontal; else ++vertical;
            occupied+=car.width*car.height;
        }
        Check(horizontal>0 && vertical>0 && occupied==128,"dense mixed-axis parking footprints");
        Check(occupied*100>=98*level.geometry.columns*level.geometry.rows,
              "parking is at least 98 percent filled, without the old wide empty columns");
        double curbBottom=std::max(level.geometry.leftCurb[0].y,level.geometry.leftCurb[1].y)+28;
        Check(level.geometry.WaitingPosition(0).y-35-curbBottom>=9,
              "waiting bay frame clears the slanted curb and its shadow");
        Check(Distance(level.geometry.leftCurb[0],level.geometry.leftCurb[1])>=208 &&
              Distance(level.geometry.rightCurb[0],level.geometry.rightCurb[1])>=208,"both curbs are extended by more than 55 percent");
        Check(level.geometry.WaitingPosition(0).y-35-(std::max(level.geometry.leftCurb[0].y,level.geometry.leftCurb[1].y)+17+27.0/2)>0,
              "actual outer round shadow also clears the waiting bay frame");
        Check(level.geometry.WaitingPosition(0).y+35<level.geometry.parkingY-35,
              "lowered waiting bays keep a clear gap above main parking");
        for(int ring=0;ring<4;++ring) for(int slot=0;slot<16;++slot) {
            auto p=level.geometry.FruitPosition(ring*16+slot);
            Check(Distance(p,level.geometry.center)>=242.0*level.geometry.RoadScale()+6+level.geometry.sizes[ring]*0.55,"fruit geometry separated from scaled road band");
        }
        Check(std::abs(level.config.roadSpeed-420*1.15)<1e-6,"authored cars run at 1.15x original road speed");
        Check(level.geometry.radii[3]-level.geometry.radii[2]>level.geometry.radii[2]-level.geometry.radii[1] &&
              level.geometry.radii[2]-level.geometry.radii[1]>level.geometry.radii[1]-level.geometry.radii[0],
              "outward tiers become progressively thicker instead of equally narrow strips");
        for(int ring=1;ring<4;++ring) for(int slot=0;slot<16;++slot) {
            Check(std::abs(level.geometry.FruitAngle(ring*16+slot)-level.geometry.FruitAngle(slot))<1e-9,
                  "all rings share the exact same angular columns");
            double dFrom=Distance(level.geometry.FruitPosition(ring*16+slot),level.geometry.center);
            double dTo=Distance(level.geometry.FruitPosition((ring-1)*16+slot),level.geometry.center);
            for(int i=0;i<=20;++i) {
                double t=i/20.0;
                auto p=level.geometry.RefillPosition(ring*16+slot,(ring-1)*16+slot,t);
                Check(std::abs(Distance(p,level.geometry.center)-(dFrom*(1-t)+dTo*t))<1e-6,
                      "refill follows the same radial column without lateral travel");
            }
        }
        bool refused=false;
        try { level.geometry.RefillPosition(31,0,0.5); } catch(const std::logic_error&) { refused=true; }
        Check(refused,"view refuses cross-column refill instead of animating an illegal shortcut");
        auto wallDistance=[](Point2 p,const std::array<Point2,2>& wall) {
            Point2 d{wall[1].x-wall[0].x,wall[1].y-wall[0].y};
            double t=std::clamp(((p.x-wall[0].x)*d.x+(p.y-wall[0].y)*d.y)/(d.x*d.x+d.y*d.y),0.0,1.0);
            return Distance(p,Lerp(wall[0],wall[1],t));
        };
        DistancePath merge;level.geometry.AppendMergeTail(merge);
        for(const auto& p:merge.points)
            Check(wallDistance(p,level.geometry.rightCurb)>level.geometry.RoadStroke()/2+14 && p.x+43<900,
                  "right curb leaves the actual merge corridor unobstructed and car bodies stay inside the canvas");
        auto roadStart=level.geometry.road.At(0),joinEnd=merge.At(merge.length());
        Check(Distance(roadStart.position,joinEnd.position)<1e-6 &&
              std::abs(LerpAngle(roadStart.angle,joinEnd.angle,1)-roadStart.angle)<0.06,
              "merge and road positions and headings are continuous");
        const auto& lot=static_cast<const ParkingLot&>(run.model->parking());
        for(int id=0;id<24;++id) {
            auto path=level.geometry.JoinPath(level.geometry.ParkingCenter(level.parkingCars[id],lot.ExitDistance(id)),false);
            double previous=0;
            for(int i=0;i<=100;++i) {
                double distance=ApproachDistance(path.length(),level.config.joinDuration*i/100.0,
                    level.config.joinDuration,level.config.exitSpeed*level.geometry.cellSize,level.config.roadSpeed);
                Check(distance+1e-6>=previous && distance<=path.length()+1e-6,"entry easing never reverses or overshoots");
                previous=distance;
            }
            Check(std::none_of(path.points.begin(),path.points.end(),[](Point2 p) { return p.y>1450; }),
                  "authored parking exits join directly without detouring below the parking lot");
            double epsilon=1e-5;
            double first=ApproachDistance(path.length(),epsilon,level.config.joinDuration,
                level.config.exitSpeed*level.geometry.cellSize,level.config.roadSpeed);
            Check(std::abs(first/epsilon-level.config.exitSpeed*level.geometry.cellSize)<0.1,
                  "entry starts at parking-exit speed instead of stopping then launching abruptly");
            double last=ApproachDistance(path.length(),level.config.joinDuration-epsilon,level.config.joinDuration,
                level.config.exitSpeed*level.geometry.cellSize,level.config.roadSpeed);
            Check(std::abs((path.length()-last)/epsilon-level.config.roadSpeed)<0.1,
                  "entry speed matches the analytic constant-speed road at merge");
        }
        for(int slot=0;slot<5;++slot) {
            auto path=level.geometry.ReturnPath(slot);auto end=path.At(path.length());
            auto start=path.At(0),roadEnd=level.geometry.road.At(level.geometry.road.length());
            Check(Distance(start.position,roadEnd.position)<1e-6 &&
                  std::abs(LerpAngle(start.angle,roadEnd.angle,1)-start.angle)<0.06,
                  "return path joins the scaled official road endpoint with continuous tangent");
            Check(Distance(end.position,level.geometry.WaitingPosition(slot))<1e-6 && std::abs(end.angle)<0.06,
                  "returning car arrives facing the waiting bay without snapping sideways");
        }
        int resumed=0,peakWaiting=0;std::set<int> wrongWaiting;
        for (auto action : level.winningPlan) {
            int id=action.carId;
            bool offColor=std::any_of(run.model->board().fruits().begin(),run.model->board().fruits().end(),[&](const Fruit& f) {return FruitStage(f.color)<FruitStage(run.model->cars()[id].color());});
            if(action.type==PlanActionType::Resume) {Check(run.model->canResume(id),"certified waiting car becomes resumable");if(wrongWaiting.count(id)) ++resumed;}
            run.game->OnCarClicked(id);
            Check(run.view->lastSend == SendResult::Sent, "authored winning sequence dispatch succeeds");
            int ticks = 0;
            while ((!run.view->tasks.empty() || (run.model->cars()[id].state()!=CarState::Exited && run.model->cars()[id].state()!=CarState::Waiting)) && !run.model->finalReport() && ticks++<1600) run.Tick();
            auto state=run.model->cars()[id].state();
            Check(state==CarState::Exited || state==CarState::Waiting,"winning action finishes a real trip or a real waiting return");
            if(state==CarState::Exited) Check(run.model->cars()[id].available()==0,"exited car reached exact capacity");
            if(state==CarState::Waiting && action.type==PlanActionType::Dispatch && offColor) wrongWaiting.insert(id);
            int waiting=0;for(const auto& car:run.model->cars()) waiting+=car.state()==CarState::Waiting;
            peakWaiting=std::max(peakWaiting,waiting);
            Check(run.model->slots().size()==5 && run.model->slotExpandUses()==1,"winning plan never uses expansion");
        }
        Check(resumed>0 && peakWaiting>=1 && peakWaiting<=4,"wrong-color blocking cars really wait and later resume in the five-bay solution");
        run.Tick(50);
        Check(run.model->finalReport() && run.model->finalReport()->result == GameResult::Win, "no-prop full level win");
        Check(run.model->finalReport()->loaded == 64 && run.model->finalReport()->removedByProps == 0, "64 collected without props");
        Check(run.view->carOrigins.size()==64,"all real vehicle pickup origins recorded");
        for(std::size_t i=0;i<run.view->carOrigins.size();++i)
            Check(run.view->carOrigins[i].cellId>=0 && run.view->carOrigins[i].cellId<16,"vehicles only collect inner ring through actual cross-color progression");
        Check(run.model->finalReport()->occupiedSlots == 0 && run.view->results == 1, "slots released and one terminal event");
        const double endTime = run.model->time();
        run.Tick(20);
        Check(run.model->time() == endTime && run.model->SendCar(0) == SendResult::Invalid, "terminal is frozen");
        auto saved = run.game->ExportSnapshot();
        auto restored = level.MakeModel();
        Check(saved && restored->Restore(*saved), "terminal snapshot restores");

        //一趟只碰到2颗，段末补出另外2颗；Waiting续跑仍沿用原名额
        LevelConfig config; config.levelId="waiting-test"; config.slotCount=1; config.allowWaitingReuse=true;
        config.roadLength=4; config.roadSpeed=2; config.exitSpeed=8;
        config.joinDuration=0.2; config.mergeHeadway=0.1; config.returnDuration=0.1;
        config.roadPoints={{0.5,0},{1.2,0},{2,0},{3,0}};
        auto waiting = std::make_shared<LevelModel>(std::vector<Car>{Car(Color::Green,CarSize::Large,{2,3,4})},
            std::make_unique<ParkingLot>(1,1,std::vector<ParkingCar>{{0,0,1,1,Direction::Right}}),
            std::make_unique<RingBoard>(2,4,std::vector<int>{0,1,2,3},std::vector<Fruit>{{1,Color::Green,0},{2,Color::Green,1},{3,Color::Green,6},{4,Color::Green,7}}), config);
        Runner wait(waiting); wait.game->OnCarClicked(0);
        for (int i=0;i<500 && !wait.model->canResume(0);++i) wait.Tick();
        Check(wait.model->cars()[0].state()==CarState::Waiting && wait.model->cars()[0].loaded()==2, "underfilled waiting car keeps load");
        Check(wait.model->canResume(0) && wait.model->slots()[0]==0, "waiting highlight uses a valid next pass");
        wait.game->OnCarClicked(0);
        Check(wait.view->lastSend==SendResult::Sent && wait.model->slots().size()==1 && wait.model->slots()[0]==0, "resume at full slots uses same slot");
        for(int i=0;i<500 && !wait.model->finalReport();++i) wait.Tick();
        Check(wait.model->finalReport() && wait.model->finalReport()->result==GameResult::Win, "waiting resume loop wins");
    }
    void GeometryGuards(const farm::RingLevelDefinition& level,const std::filesystem::path& path) {
        using namespace farm;
        RingGeometry defaults;
        Check(level.geometry.roadRenderWidth==900 && level.geometry.radialAspectY==.96 &&
            level.geometry.radii==std::array<double,4>{215,267,329,400} && level.geometry.sizes==std::array<double,4>{57,68,81,97} &&
            level.geometry.endAngles==std::array<double,4>{14,14,14,14} && level.geometry.columns==13 && level.geometry.rows==10 &&
            level.geometry.parkingX==112 && level.geometry.parkingY==1000 && level.geometry.cellSize==44,
            "revision13 freezes the exact upper geometry and parking grid contract");
        Check(defaults.radii==level.geometry.radii && defaults.sizes==level.geometry.sizes &&
              defaults.roadRenderWidth==level.geometry.roadRenderWidth &&
              defaults.radialAspectY==level.geometry.radialAspectY,"default and JSON geometry stay synchronized");
        Check(Distance(level.geometry.road.points.front(),level.geometry.RoadPixel(1273,579))<1e-6 &&
              Distance(level.geometry.road.points.back(),level.geometry.RoadPixel(123,579))<1e-6,
              "scaled road endpoints coincide with official image arm centers");
        Check(level.geometry.CounterScale()*180>=120 && level.geometry.CounterScale()*180<=136,"counter fits cleanly inside upper U opening");
        auto scaled=level.geometry;scaled.roadRenderWidth=820;scaled.BuildRoad();
        Check(Distance(scaled.road.points.front(),scaled.RoadPixel(1273,579))<1e-6 &&
              std::abs(scaled.road.length()-level.geometry.road.length()*820/level.geometry.roadRenderWidth)<1e-6,
              "road path and drawing scale from one width without old hardcoded endpoints");
        std::ifstream input(path);nlohmann::json original;input>>original;
        auto invalidPath=std::filesystem::temp_directory_path()/
            ("farm_geometry_"+std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count())+".json");
        auto reject=[&](const std::function<void(RingGeometry&)>& change,const char* message) {
            auto candidate=level;change(candidate.geometry);bool refused=false;
            try { candidate.Validate(); } catch(const std::exception&) { refused=true; }
            Check(refused,message);
            auto json=original;
            json["geometry"]["roadWidth"]=candidate.geometry.roadRenderWidth;
            json["geometry"]["radialAspectY"]=candidate.geometry.radialAspectY;
            json["geometry"]["radii"]=candidate.geometry.radii;json["geometry"]["fruitSizes"]=candidate.geometry.sizes;
            json["geometry"]["endAngles"]=candidate.geometry.endAngles;
            { std::ofstream output(invalidPath);output<<json.dump(); }
            refused=false;try { (void)LoadRingLevel(invalidPath); } catch(const std::exception&) { refused=true; }
            Check(refused,message);
        };
        reject([](RingGeometry& g) { g.sizes={64,64.1,64.2,64.3}; },"reject nearly equal fruit sizes through model and JSON");
        reject([](RingGeometry& g) { g.sizes[1]=g.sizes[0]*1.17; },"reject per-ring growth below 18 percent");
        reject([](RingGeometry& g) { for(int k=1;k<4;++k) g.sizes[k]=g.sizes[k-1]*1.18; },"reject total outer growth below 65 percent");
        reject([](RingGeometry& g) { g.sizes[2]=2*g.radii[2]*std::sin((g.FruitAngle(1)-g.FruitAngle(0))/2)*1.15; },"reject same-ring crowding");
        reject([](RingGeometry& g) { g.sizes[2]=2*g.radii[2]*std::sin((g.FruitAngle(1)-g.FruitAngle(0))/2)*0.89; },"reject excessive same-ring gaps");
        reject([](RingGeometry& g) { g.radii[2]=g.radii[1]+0.64*0.5*1.15*(g.sizes[1]+g.sizes[2])/g.radialAspectY; },"reject radial burial");
        reject([](RingGeometry& g) { g.radii[1]=288;g.radii[2]=359; },"reject non-growing tier thickness");
        reject([](RingGeometry& g) { g.radii[3]=420; },"reject clipped fruit rectangles");
        reject([](RingGeometry& g) { g.roadRenderWidth=1000; },"reject road intruding into inner fruit");
        reject([](RingGeometry& g) { g.radialAspectY=0.90; },"reject out-of-range vertical ellipse compression");
        reject([](RingGeometry& g) { g.roadRenderWidth=-1; },"reject invalid road width");
        reject([](RingGeometry& g) { g.endAngles[2]=13; },"reject non-radial ring alignment");
        for(const char* key : {"roadWidth","radialAspectY"}) {
            auto missing=original;missing["geometry"].erase(key);
            { std::ofstream output(invalidPath);output<<missing.dump(); }
            bool refused=false;try { (void)LoadRingLevel(invalidPath); } catch(const std::exception&) { refused=true; }
            Check(refused,"missing required geometry key must not silently fall back");
        }
        std::filesystem::remove(invalidPath);
        std::cout<<"GEOMETRY_GUARDS_PASS\n";
    }
    void SegmentCadenceChecks(const farm::RingLevelDefinition& level) {
        using namespace farm;
        for(int point=0;point<16;++point) Check(level.config.roadPoints[point].segmentId==point/2,"formal road closes a segment every two contacts");
        auto config=level.config;config.propUses={0,0,0};
        auto fruits=level.fruits;for(auto& f:fruits) if(f.cellId<16) f.color=f.cellId<2?Color::Green:Color::Red;
        auto model=std::make_shared<LevelModel>(std::vector<Car>{Car(Color::Green,CarSize::Large,{2,3,4}),Car(Color::Yellow,CarSize::Large,{2,3,4})},
            std::make_unique<ParkingLot>(2,2,std::vector<ParkingCar>{{0,0,1,1,Direction::Right},{0,1,1,1,Direction::Right}}),
            std::make_unique<RingBoard>(4,16,std::vector<int>{15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0},fruits),config,BasicPropStrategies());
        Runner run(model);run.game->OnCarClicked(0);run.game->OnCarClicked(1);
        bool tail=false;double last=0,delay=0;
        for(int frame=0;frame<8000 && model->cars()[1].loaded()<2;++frame) {
            run.game->Step(.002);run.view->Advance(.002);
            if(model->cars()[0].loaded()==2 && last==0) last=model->time();
            if(!tail && std::any_of(model->board().fruits().begin(),model->board().fruits().end(),[](const Fruit& f) {return f.cellId==0 && f.color==Color::Yellow;})) {
                delay=model->time()-last;tail=true;
                Check(model->cars()[0].state()==CarState::Driving && delay<.09,"unfilled lead car starts last-column refill within one slot gap, before TripEnd");
            }
        }
        Check(tail && model->cars()[1].loaded()==2,"real 16-contact 0.40s follower collects both newly exposed last-segment yellow fruits");
        std::cout<<"SEGMENT_CADENCE_PASS contacts=16 segments=8 tail_delay="<<delay<<" headway=.40 collected=2\n";
        LevelConfig single;single.roadLength=1;single.roadPoints={{.1,0}};single.exitSpeed=100;
        auto micro=std::make_shared<LevelModel>(std::vector<Car>{Car(Color::Green,CarSize::Small,{2,3,4})},
            std::make_unique<ParkingLot>(1,1,std::vector<ParkingCar>{{0,0,1,1,Direction::Right}}),
            std::make_unique<RingBoard>(2,1,std::vector<int>{0},std::vector<Fruit>{{0,Color::Green,0},{1,Color::Yellow,1}}),single);
        Check(micro->SendCar(0)==SendResult::Sent,"single-contact stub dispatches");int batches=0;double picked=0;
        for(int tick=0;tick<300;++tick) {
            auto effects=micro->Step(.001);if(!effects.picks.empty()) picked=micro->time();
            if(!effects.batches.empty()) {batches+=static_cast<int>(effects.batches.size());Check(picked>0 && micro->time()-picked<.052 && micro->cars()[0].state()==CarState::Driving,"single-contact .1 stub closes at adjacent .05 gap before TripEnd");}
            FinishEffects(*micro,effects);
        }
        Check(batches==1,"tail segment event fires exactly once after its last collected hole");
        std::cout<<"SINGLE_POINT_TAIL_PASS point=.1 gap=.05 batches=1\n";
        auto join=level.geometry.JoinPath({180,934},false);int samples=0;double clearance=1e9;
        for(int slots:{5,6}) for(int slot=0;slot<slots;++slot) {
            auto returning=level.geometry.ReturnPath(slot,slots);
            for(double d=0;d<join.length();d+=3) {
                auto up=join.At(d);if(up.position.x<240 || up.position.x>700 || std::abs(std::sin(up.angle))>.01) continue;
                for(double r=0;r<returning.length();r+=3) {
                    auto back=returning.At(r);if(std::abs(up.position.x-back.position.x)>2 || std::abs(std::sin(back.angle))>.3) continue;
                    double halfUp=(84*std::abs(std::sin(up.angle))+43*std::abs(std::cos(up.angle)))/2;
                    double halfBack=(98*std::abs(std::sin(back.angle))+56*std::abs(std::cos(back.angle)))/2;
                    clearance=std::min(clearance,up.position.y-back.position.y-halfUp-halfBack);++samples;
                }
            }
        }
        Check(samples>20 && clearance>0,"Up entry and returning horizontal lanes clear even the largest projected body envelopes for five/six bays");
        std::cout<<"UP_RETURN_LANES_PASS samples="<<samples<<" min_body_clearance="<<clearance<<'\n';
    }
    void Merge(const farm::RingLevelDefinition& level) {
        SegmentCadenceChecks(level);
        using namespace farm;
        auto mergeLevel=level;mergeLevel.config.exitSpeed=100; //隔离名额/合并检查，车尾先清场，首车仍在有限入轨阶段
        Runner run(mergeLevel.MakeModel());
        const std::vector<int> firstFive(level.winningSequence.begin(),level.winningSequence.begin()+5);
        for (int id:firstFive) {
            int ticks=0;while(!run.model->parking().CanExit(id) && ticks++<300) run.Tick();
            run.game->OnCarClicked(id);Check(run.view->lastSend==SendResult::Sent,"vertical exit unlocks after real tail clearance");
        }
        int sixth=level.winningSequence[5];
        int clearTicks=0;while(!run.model->parking().CanExit(sixth) && clearTicks++<300) run.Tick();
        Check(std::count_if(run.model->slots().begin(),run.model->slots().end(),[](auto slot) { return slot.has_value(); })==5,
              "vertical car tails clear before any road slot is released");
        run.game->OnCarClicked(sixth); Check(run.view->lastSend==SendResult::NoSlot,"sixth eligible car refused while all slots reserved");
        for (int frame=0;frame<300;++frame) {
            std::vector<std::pair<int,double>> distances;
            for(int id:firstFive) {
                const auto state=run.model->cars()[id].state();
                if ((state==CarState::Driving || state==CarState::Leaving) &&
                    run.model->time()<run.model->motion(id).roadStart+level.config.roadLength/level.config.roadSpeed-0.025)
                    distances.push_back({id,run.model->RoadDistance(id)});
            }
            run.Tick();
            for (auto item:distances)
                Check(std::abs(run.model->RoadDistance(item.first)-item.second-0.025*level.config.roadSpeed)<0.00001,"road speed constant through pickups and fullness");
            std::vector<double> starts;
            for(int id:firstFive) {
                const auto state=run.model->cars()[id].state();
                if (state==CarState::Joining || state==CarState::Driving || state==CarState::Leaving) starts.push_back(run.model->motion(id).roadStart);
            }
            std::sort(starts.begin(),starts.end());
            for(std::size_t i=1;i<starts.size();++i)
                Check(starts[i]-starts[i-1]+0.000001>=level.config.mergeHeadway,"global merge reservation headway");
            if(frame==60) {
                auto snapshot=run.game->ExportSnapshot();
                Check(snapshot.has_value(),"snapshot can settle animations while joining");
                Runner copy(level.MakeModel());
                Check(copy.game->Restore(*snapshot),"restore merge queue and analytic road times");
                //两边恢复后的首帧丢弃策略保持一致
                Check(run.game->Restore(*snapshot),"restore original onto same baseline");
                for(int tick=0;tick<20;++tick) {
                    run.Tick(); copy.Tick();
                    for(int id:firstFive)
                        Check(std::abs(run.model->RoadDistance(id)-copy.model->RoadDistance(id))<0.000001 &&
                              run.model->cars()[id].state()==copy.model->cars()[id].state(),"restored motion matches original");
                }
                auto invalid=*snapshot;
                std::vector<int> parked;for(int id=0;id<24;++id) if(run.model->cars()[id].state()==CarState::Parked) parked.push_back(id);
                invalid.dispatch.positions[parked[1]].x=invalid.dispatch.positions[parked[0]].x;
                invalid.dispatch.positions[parked[1]].y=invalid.dispatch.positions[parked[0]].y;
                Check(!copy.model->Restore(invalid),"overlapping saved parking positions rejected");
                invalid=*snapshot; invalid.nextMergeTime=1e9;
                Check(!copy.model->Restore(invalid),"unbounded merge wait rejected");
            }
        }
        run.game->Pause();
        double time=run.model->time(); run.Tick(20);
        Check(run.model->time()==time,"pause freezes both logical and visual clocks");
        run.game->Resume(); run.Tick(2);
        Check(run.model->time()>time,"resume continues after discarding accumulated first dt");
    }
    class RescueProbe final : public farm::IPropStrategy {
    public:
        mutable int queries=0;
        farm::PropType type() const override { return farm::PropType::CarSwap; }
        bool HasValidTarget(const farm::PropContext&) const override { ++queries; return true; }
        std::vector<int> SelectTargets(const farm::PropContext&,const std::vector<int>&) const override { return {}; }
    };
    void SwapFullBayChecks() {
        using namespace farm;
        for(int bays:{5,6}) for(int opportunity=0;opportunity<3;++opportunity) {
            LevelConfig config;config.levelId="swap-full-bays";config.slotCount=5;
            config.maxSlotExpansions=(bays==6 || opportunity==2)?1:0;config.propUses={0,0,1};config.allowWaitingReuse=true;
            config.roadLength=1;config.roadSpeed=2;config.exitSpeed=100;config.joinDuration=.1;config.mergeHeadway=.1;
            config.returnDuration=.1;config.roadPoints={{.5,0}};
            std::vector<Car> cars;std::vector<ParkingCar> positions;
            for(int id=0;id<bays+2;++id) {cars.emplace_back(Color::Red,CarSize::Small,CarCapacities{2,3,4});positions.push_back({0,id,1,1,Direction::Right});}
            auto make=[&]() {return std::make_shared<LevelModel>(cars,std::make_unique<ParkingLot>(2,bays+2,positions),
                std::make_unique<RingBoard>(1,1,std::vector<int>{0},std::vector<Fruit>{{0,Color::Green,0}}),config,BasicPropStrategies());};
            auto model=make();if(bays==6) Check(model->ExpandWaitingSlot(),"six-bay softlock fixture consumes its one expansion");
            int filled=bays-(opportunity==1?1:0);
            for(int id=0;id<filled;++id) {
                Check(model->SendCar(id)==SendResult::Sent,"softlock fixture dispatches real cars");
                for(int step=0;step<100;++step) {auto effects=model->Step(.025);FinishEffects(*model,effects);}
                Check(model->cars()[id].state()==CarState::Waiting && !model->canResume(id),"fixture reaches unready waiting naturally");
            }
            Check(model->PropTargets(PropType::CarSwap,{bays,bays+1})==std::vector<int>({bays,bays+1}),"same-color same-direction parked small cars remain swappable");
            if(opportunity==0 || (opportunity==2 && bays==6)) {
                Check(model->CheckResult()==GameResult::Lose,"full waiting bays with no expansion cannot be rescued by parking-only swap");
                auto saved=model->ExportSnapshot();auto restored=make();
                Check(saved && restored->Restore(*saved) && restored->CheckResult()==GameResult::Lose,"new legitimate loss snapshot restores under the same decision rule");
            } else {
                model->SetPaused(true);Check(model->CheckResult()==GameResult::Playing,"paused expansion opportunity cannot be converted into a loss");model->SetPaused(false);
                Check(model->CheckResult()==GameResult::Playing,"a free bay or unused expansion preserves swap opportunity");
                Check(model->UseProp(PropType::CarSwap,{bays,bays+1}).has_value(),"swap remains usable with a future dispatch opportunity");
            }
        }
        LevelConfig rescue;rescue.levelId="swap-only-rescue";rescue.slotCount=1;rescue.propUses={0,0,1};rescue.roadLength=1;rescue.roadPoints={{.5,0}};
        auto makeRescue=[&]() {return std::make_shared<LevelModel>(std::vector<Car>{Car(Color::Red,CarSize::Small,{2,3,4}),Car(Color::Red,CarSize::Small,{2,3,4})},
            std::make_unique<ParkingLot>(2,1,std::vector<ParkingCar>{{0,0,1,1,Direction::Right},{1,0,1,1,Direction::Left}}),
            std::make_unique<RingBoard>(1,1,std::vector<int>{0},std::vector<Fruit>{{0,Color::Green,0}}),rescue,BasicPropStrategies());};
        auto swapOnly=makeRescue();Check(!swapOnly->parking().CanExit(0) && !swapOnly->parking().CanExit(1) && swapOnly->CheckResult()==GameResult::Playing,
            "with free room, a geometric swap is a genuine rescue even when neither car can currently exit");
        auto forged=*swapOnly->ExportSnapshot();ResultReport fake{};fake.result=GameResult::Lose;fake.remaining=1;fake.boardVersion=forged.board.version;forged.finalReport=fake;
        Check(!makeRescue()->Restore(forged),"restore rejects a forged loss while the parking strategy can still rescue with free room");
        Check(swapOnly->UseProp(PropType::CarSwap,{0,1}).has_value() && swapOnly->parking().CanExit(0) && swapOnly->parking().CanExit(1),"rescue swap keeps each direction and opens both exits");
        std::cout<<"CAR_SWAP_FULL_BAYS_PASS bays=5/6 loss_restore=1 free_or_expand=1 same_color_allowed=1\n";
    }
    void CascadeUnlockChecks() {
        using namespace farm;
        LevelConfig config;config.levelId="cascade-headway";config.slotCount=2;config.propUses={1,1,0};config.allowWaitingReuse=true;
        config.roadLength=1;config.roadSpeed=1;config.exitSpeed=100;config.joinDuration=.1;config.mergeHeadway=.4;
        config.returnDuration=.1;config.roadPoints={{.1,0}};
        auto model=std::make_shared<LevelModel>(std::vector<Car>{Car(Color::Green,CarSize::Small,{1,2,3}),Car(Color::Yellow,CarSize::Small,{1,2,3})},
            std::make_unique<ParkingLot>(1,2,std::vector<ParkingCar>{{0,0,1,1,Direction::Right},{0,1,1,1,Direction::Right}}),
            std::make_unique<RingBoard>(4,1,std::vector<int>{0},std::vector<Fruit>{{0,Color::Green,0},{1,Color::Yellow,1},{2,Color::Orange,2},{3,Color::Red,3}}),config,BasicPropStrategies());
        Runner run(model);Check(model->SendCar(0)==SendResult::Sent && model->SendCar(1)==SendResult::Sent,"headway fixture dispatches two real cars");
        run.Tick(17);
        Check(model->cars()[0].loaded()==1 && model->board().IsPendingRefill(),"front car collected and outer cascade is still animating");
        auto reachable=model->board().FindReachable(0);
        Check(reachable.size()==1 && reachable.front().id==1 && !model->board().IsCellLocked(0),"first wave landing unlocks inner yellow while outer waves continue");
        Check(model->PropTargets(PropType::Ufo,{static_cast<int>(Color::Yellow),1})==std::vector<int>({1}) &&
            model->PropTargets(PropType::Claw,{1})==std::vector<int>({1}),"just-landed inner fruit is immediately available to both fruit tools");
        auto boardSnapshot=model->board().Save();auto clone=model->board().Clone();
        Check(!boardSnapshot.cascadeHoles.empty() && clone->Save().cascadeHoles==boardSnapshot.cascadeHoles && clone->Restore(boardSnapshot),"clone and restore preserve the pending cascade and clear old animation locks");
        for(int guard=0;guard<8;++guard) {auto follow=clone->RetryRefill({});if(follow.empty())break;clone->FinishAllRefills();}
        Check(clone->Save().cascadeHoles.empty() && clone->FindReachable(0).front().id==1,"restored queue converges without relocking the settled inner fruit");
        auto invalid=boardSnapshot;invalid.cascadeHoles.push_back(0);
        Check(!clone->Restore(invalid),"cascade restore rejects an occupied hole atomically");
        run.Tick(8);
        Check(std::abs(model->motion(1).roadStart-model->motion(0).roadStart-.4)<1e-8 && model->cars()[1].loaded()==1 && model->board().IsPendingRefill(),
            "yellow follower at .40s headway collects while outer cascade is still running");
        RingBoard independent(4,2,{0,1},{{0,Color::Green,0},{1,Color::Green,1},{2,Color::Yellow,2},{3,Color::Yellow,3},
            {4,Color::Orange,4},{5,Color::Orange,5},{6,Color::Red,6},{7,Color::Red,7}});
        independent.TakeFruit(0);auto first=independent.EndPass({});independent.TakeFruit(1);auto parallel=independent.EndPass({});
        Check(first.size()==1 && parallel.size()==1 && first.front().refillId!=parallel.front().refillId,"an independent column starts without waiting for an unrelated pending batch");
        RingBoard outerOnly(4,2,{0,1},{{0,Color::Green,0},{1,Color::Green,1},{2,Color::Yellow,2},{3,Color::Yellow,3},
            {4,Color::Orange,4},{5,Color::Orange,5},{6,Color::Red,6},{7,Color::Red,7}});
        outerOnly.TakeFruit(2);Check(outerOnly.EndPass({}).empty(),"outer-only claw hole never starts a cascade");
        outerOnly.TakeFruit(1);auto batch=outerOnly.EndPass({});
        for(int guard=0;guard<8 && !batch.empty();++guard) {outerOnly.FinishAllRefills();batch=outerOnly.RetryRefill({});}
        Check(std::any_of(outerOnly.fruits().begin(),outerOnly.fruits().end(),[](const Fruit& fruit) {return fruit.id==4 && fruit.cellId==4;}),"a different column's inner cascade does not collapse the claw hole");
        std::cout<<"CASCADE_UNLOCK_PASS inner=.18 headway=.40 followup_collected=1 clone_restore=1 independent_columns=1\n";
    }
    void ParkingExitRescueChecks() {
        using namespace farm;
        for(bool unlock:{false,true}) {
            LevelConfig config;config.levelId="parking-exit-rescue";config.slotCount=5;config.maxSlotExpansions=1;config.propUses={0,0,1};
            config.allowWaitingReuse=true;config.exitSpeed=100;config.roadSpeed=2;config.roadLength=1;config.roadPoints={{.1,0}};
            std::vector<ParkingCar> positions;for(int y=0;y<5;++y) positions.push_back({0,y,1,1,Direction::Left});
            positions.insert(positions.end(),{{1,0,4,1,Direction::Right},{5,0,1,4,Direction::Up},{3,4,3,1,Direction::Left},
                {2,unlock?1:2,1,unlock?4:3,Direction::Down},{3,2,1,1,Direction::Right},{3,3,1,1,Direction::Right}});
            std::vector<Car> cars;for(std::size_t i=0;i<positions.size();++i) cars.emplace_back(Color::Red,CarSize::Small,CarCapacities{2,3,4});
            auto make=[&]() {return std::make_shared<LevelModel>(cars,std::make_unique<ParkingLot>(6,5,positions),
                std::make_unique<RingBoard>(1,1,std::vector<int>{0},std::vector<Fruit>{{0,Color::Green,0}}),config,BasicPropStrategies());};
            auto model=make();for(int id=0;id<5;++id) {
                Check(model->SendCar(id)==SendResult::Sent,"full-five fixture dispatches a real red waiter");
                for(int tick=0;tick<100;++tick) {auto effects=model->Step(.025);FinishEffects(*model,effects);}
                Check(model->cars()[id].state()==CarState::Waiting && !model->canResume(id),"full-five fixture reaches unready waiting");
            }
            Check(model->CanExpandSlot() && model->HasValidPropTarget(PropType::CarSwap),"both fixtures retain expansion and geometric swap targets");
            int legal=0,effective=0;for(int a=5;a<11;++a) for(int b=a+1;b<11;++b) {
                Check(!model->parking().CanExit(a),"all remaining parked cars are currently blocked");
                if(model->PropTargets(PropType::CarSwap,{a,b}).empty()) continue;
                ++legal;auto copy=model->parking().Clone();Check(copy->SwapCars(a,b),"legal target applies on a cloned lot");
                for(int id=5;id<11;++id) if(copy->CanExit(id)) {++effective;break;}
            }
            Check(legal>0 && (effective>0)==unlock,"fixture distinguishes harmless geometric swaps from swaps that open an actual exit");
            Check(model->CheckResult()==(unlock?GameResult::Playing:GameResult::Lose),"unused plus and geometric swaps cannot keep a completely blocked parking deadlock alive");
            auto saved=model->ExportSnapshot();Check(saved && make()->Restore(*saved),"parking-opportunity result and snapshot validation use the same rule");
        }
        std::cout<<"PARKING_EXIT_RESCUE_PASS full5_expand=1 inert_swap_lose=1 unlocking_swap_playing=1 restore=1\n";
    }
    void Props(const farm::RingLevelDefinition& level) {
        ParkingExitRescueChecks();
        SwapFullBayChecks();
        //旧{color}请求仍取左端6颗，新实机协议必须以实际内圈锚点为中心。
        for(int anchor:{0,8,15}) {
            auto anchored=level.MakeModel();int color=static_cast<int>(farm::Color::Green);
            std::vector<int> expected;int start=anchor==0?0:anchor==8?5:10;
            for(int id=start;id<start+6;++id) expected.push_back(id);
            Check(anchored->PropTargets(farm::PropType::Ufo,{color,anchor})==expected,"UFO anchor selects left, balanced center, or right six exactly");
            Check(anchored->PropTargets(farm::PropType::Ufo,{color,16}).empty() && anchored->propUses(farm::PropType::Ufo)==1,"outer anchor rejected without spending even if matching inner color exists");
            Check(anchored->PropTargets(farm::PropType::Ufo,{static_cast<int>(farm::Color::Red),anchor}).empty() &&
                anchored->PropTargets(farm::PropType::Ufo,{color,999}).empty(),"anchor color and existence are checked by the strategy");
            auto effects=anchored->UseProp(farm::PropType::Ufo,{color,anchor});std::vector<int> picked;
            if(effects) for(const auto& fruit:effects->picks.front().fruits) picked.push_back(fruit.id);
            Check(picked==expected && anchored->propUses(farm::PropType::Ufo)==0,"actual anchored commit matches selection and spends once");
        }
        auto outerGreen=level;outerGreen.fruits[16].color=farm::Color::Green;auto outerModel=outerGreen.MakeModel();
        Check(!outerModel->UseProp(farm::PropType::Ufo,{static_cast<int>(farm::Color::Green),16}) && outerModel->propUses(farm::PropType::Ufo)==1,"matching-color outer anchor cannot bypass the core reachable guard");
        auto sparseFruits=level;std::vector<int> cluster{0,3,4,8,9,14,15};
        for(auto& fruit:sparseFruits.fruits) if(fruit.cellId<16) fruit.color=std::find(cluster.begin(),cluster.end(),fruit.cellId)!=cluster.end()?farm::Color::Green:farm::Color::Red;
        Check(sparseFruits.MakeModel()->PropTargets(farm::PropType::Ufo,{static_cast<int>(farm::Color::Green),8})==std::vector<int>({3,4,8,9,14,15}),"sparse anchor chooses closer cells before distant clusters");
        sparseFruits.fruits[0].color=farm::Color::Red;sparseFruits.fruits[3].color=farm::Color::Red;
        Check(sparseFruits.MakeModel()->PropTargets(farm::PropType::Ufo,{static_cast<int>(farm::Color::Green),8})==std::vector<int>({4,8,9,14,15}),"at most six candidates are all returned in cell order");
        auto lockedAnchor=level.MakeModel();auto removed=lockedAnchor->UseProp(farm::PropType::Claw,{0});
        Check(removed && lockedAnchor->board().IsCellLocked(0) && lockedAnchor->PropTargets(farm::PropType::Ufo,{static_cast<int>(farm::Color::Yellow),16}).empty(),"an actual unsettled refill cannot be used as a UFO anchor");
        std::cout<<"UFO_ANCHOR_BALANCE_PASS core left=0..5 center=5..10 right=10..15 outer_rejected=1\n";
        using namespace farm;
        auto model=level.MakeModel();
        Check(model->propUses(PropType::Ufo)==1 && model->propUses(PropType::Claw)==1 &&
              model->propUses(PropType::CarSwap)==1 && model->HasValidPropTarget(PropType::CarSwap),
              "all three props start with one use and car swap has real legal targets");
        const auto parkedBefore=model->parking().Save();
        std::vector<int> legal,illegal;
        for(int first=0;first<24;++first) for(int second=first+1;second<24;++second) {
            auto pair=std::vector<int>{first,second};
            if(model->PropTargets(PropType::CarSwap,pair).empty()) {if(illegal.empty()) illegal=pair;}
            else if(legal.empty()) legal=pair;
        }
        Check(legal.size()==2 && illegal.size()==2,"baseline contains both legal and illegal real swap pairs");
        int first=legal[0],second=legal[1];
        Check(!model->UseProp(PropType::CarSwap,illegal) && model->propUses(PropType::CarSwap)==1,
              "out-of-bounds swap fails without spending the single use");
        Check(model->parking().Save().cells==parkedBefore.cells,"invalid swap leaves occupancy intact");
        auto swapped=model->UseProp(PropType::CarSwap,legal);
        Check(swapped && swapped->picks.empty() && swapped->batches.empty() && model->propUses(PropType::CarSwap)==0,
              "valid swap applies once without pretending to remove fruit");
        const auto moved=model->parking().Save();
        Check(moved.positions[first].x==parkedBefore.positions[second].x && moved.positions[first].y==parkedBefore.positions[second].y &&
              moved.positions[second].x==parkedBefore.positions[first].x && moved.positions[second].y==parkedBefore.positions[first].y &&
              model->cars()[first].color()==level.carColors[first] && model->cars()[second].color()==level.carColors[second],
              "car identities and colors stay intact while parking grid positions swap");
        Check(model->board().RemainingTargets()==64 && std::all_of(model->slots().begin(),model->slots().end(),[](auto id){return !id;}),
              "swap preserves all fruit and does not reserve a waiting slot");
        Check(!model->UseProp(PropType::CarSwap,legal),"used swap cannot be spent twice");

        //任选车型，只按完整车身和当前占格判断，不把规则写成同车型专用
        std::vector<ParkingCar> sparsePositions{{0,0,4,2,Direction::Right},{4,3,2,2,Direction::Up}};
        ParkingLot sparse(8,5,sparsePositions);
        RingBoard probeBoard(1,1,{0},{{1,Color::Green,0}});
        std::vector<Car> differentSizes{Car(Color::Green,CarSize::Large,{2,3,4}),Car(Color::Yellow,CarSize::Small,{2,3,4})};
        CarSwapStrategy swapStrategy;
        Check(swapStrategy.SelectTargets({probeBoard,differentSizes,sparse},{0,1})==std::vector<int>({0,1}),
              "strategy allows different-size cars when both footprints fit");
        Check(sparse.SwapCars(0,1) && sparse.ExitDistance(0)==4 && sparse.ExitDistance(1)==5,
              "successful swap rebuilds straight exit paths and tail-clearance distances");
        ParkingLot sparseRestore(8,5,sparsePositions);
        Check(sparseRestore.Restore(sparse.Save()) && sparseRestore.CanExit(0)==sparse.CanExit(0),
              "swapped positions and regenerated exit geometry restore consistently");
        Check(!sparse.SwapCars(0,0) && !sparse.SwapCars(-1,1),"same-car and invalid-ID swaps are rejected");
        ParkingLot blocked(8,5,{{0,0,4,2,Direction::Right},{4,3,2,2,Direction::Up},{6,3,2,2,Direction::Right}});
        Check(!blocked.CanSwap(0,1) && !blocked.SwapCars(0,1),"new footprint cannot overlap a third parked car");
        Check(blocked.ReserveExit(2) && blocked.AdvanceExit(2,blocked.ExitDistance(2)) && blocked.SwapCars(0,1),
              "space vacated by a departed car can legally hold a larger swapped car");
        ParkingLot freedRestore(8,5,{{0,0,4,2,Direction::Right},{4,3,2,2,Direction::Up},{6,3,2,2,Direction::Right}});
        Check(freedRestore.Restore(blocked.Save()),"departed original footprints do not create ghost collisions during restore");
        ParkingLot reserved(8,5,{{0,0,4,2,Direction::Right},{4,3,2,2,Direction::Up},{6,1,1,1,Direction::Up}});
        Check(reserved.ReserveExit(2) && !reserved.CanSwap(0,1) && !reserved.SwapCars(0,1),
              "swap cannot place a car inside an active exit reservation");
        Check(!reserved.CanSwap(2,1),"an exiting vehicle cannot be selected for swap");
        Check(!model->UseProp(PropType::Ufo,{static_cast<int>(Color::Red)}),"UFO cannot reach outer red ring");
        Check(model->propUses(PropType::Ufo)==1,"invalid target does not spend use");
        auto ufo=model->UseProp(PropType::Ufo,{static_cast<int>(Color::Green)});
        Check(ufo && ufo->picks.front().fruits.size()==6 && model->board().RemainingTargets()==58,"UFO removes exactly six unlocked inner fruits");
        Check(model->propUses(PropType::Ufo)==0 && model->cars()[0].loaded()==0,"UFO removal is not vehicle load");
        Check(!model->UseProp(PropType::Claw,{0}) && model->propUses(PropType::Claw)==1,"invalid or locked claw selection does not spend");
        FinishEffects(*model,*ufo);
        auto claw=model->UseProp(PropType::Claw,{63});
        Check(claw && claw->picks.front().fruits.size()==1 && claw->picks.front().fruits.front().color==Color::Red,"claw can pick one outer-ring fruit");
        FinishEffects(*model,*claw);
        auto snapshot=model->ExportSnapshot(); auto restored=level.MakeModel();
        Check(snapshot && restored->Restore(*snapshot),"prop inventory and color conservation restore");
        Check(restored->propUses(PropType::Ufo)==0 && restored->propUses(PropType::Claw)==0 && restored->propUses(PropType::CarSwap)==0,
              "all three spent props remain spent after loading");
        Check(restored->parking().Save().positions[first].x==moved.positions[first].x,
              "level snapshot persists the swapped parking coordinates");

        LevelConfig config; config.levelId="rescue-probe"; config.slotCount=1; config.roadLength=1; config.roadPoints={{0.5,0}}; config.propUses={0,0,1};
        auto probe=std::make_shared<RescueProbe>();
        auto rescue=std::make_shared<LevelModel>(std::vector<Car>{Car(Color::Red,CarSize::Small,{2,3,4})},
            std::make_unique<ParkingLot>(1,1,std::vector<ParkingCar>{{0,0,1,1,Direction::Right}}),
            std::make_unique<RingBoard>(1,1,std::vector<int>{0},std::vector<Fruit>{{1,Color::Green,0}}),config,
            std::vector<std::shared_ptr<const IPropStrategy>>{probe});
        rescue->SendCar(0);
        for(int i=0;i<100;++i) { auto effects=rescue->Step(0.05); FinishEffects(*rescue,effects); }
        Check(rescue->CheckResult()==GameResult::Playing && probe->queries>0,"loss queries registered strategy without PropType branch");

        config.propUses={0,0,0};
        auto lose=std::make_shared<LevelModel>(std::vector<Car>{Car(Color::Red,CarSize::Small,{2,3,4})},
            std::make_unique<ParkingLot>(1,1,std::vector<ParkingCar>{{0,0,1,1,Direction::Right}}),
            std::make_unique<RingBoard>(1,1,std::vector<int>{0},std::vector<Fruit>{{1,Color::Green,0}}),config);
        Runner failure(lose); failure.game->OnCarClicked(0);
        for(int i=0;i<200 && !lose->finalReport();++i) failure.Tick();
        Check(lose->finalReport() && lose->finalReport()->result==GameResult::Lose,"wrong-color empty driving does not prevent loss");
        double frozen=lose->time(); failure.Tick(20);
        Check(lose->time()==frozen && failure.view->results==1,"loss freezes state and emits once");

        config.propUses={1,0,0};
        auto last=std::make_shared<LevelModel>(std::vector<Car>{Car(Color::Green,CarSize::Small,{2,3,4})},
            std::make_unique<ParkingLot>(1,1,std::vector<ParkingCar>{{0,0,1,1,Direction::Right}}),
            std::make_unique<RingBoard>(1,1,std::vector<int>{0},std::vector<Fruit>{{1,Color::Green,0}}),config,BasicPropStrategies());
        auto effect=last->UseProp(PropType::Ufo,{static_cast<int>(Color::Green)});
        Check(effect && last->CheckResult()==GameResult::Playing,"last flying fruit delays victory");
        FinishEffects(*last,*effect);
        Check(last->CheckResult()==GameResult::Win && last->finalReport()->removedByProps==1,"victory after prop animation is settled");
    }
    void Expansion(const farm::RingLevelDefinition& level) {
        using namespace farm;
        for(int count:{5,6}) for(int slot=0;slot<count;++slot) {
            auto p=level.geometry.WaitingPosition(slot,count);
            Check(p.x-51>=0 && p.x+51<=840-level.geometry.RoadStroke()/2-9,"waiting frames clear the merge corridor");
            Check(p.y-35-(std::max(level.geometry.leftCurb[0].y,level.geometry.leftCurb[1].y)+28)>=9,
                "waiting frame clears the finite curb endpoint and shadow, without extrapolating its line");
            auto returned=level.geometry.ReturnPath(slot,count);auto joined=level.geometry.JoinPath(p,true);
            Check(Distance(returned.points.back(),p)<1e-6 && Distance(joined.points.front(),p)<1e-6,"five/six-slot paths use actual bays");
            auto horizontal=std::find_if(returned.points.begin(),returned.points.end(),[](Point2 point) {return Distance(point,{80,918})<1e-6;});
            Check(horizontal!=returned.points.end(),"return path has its shared turn");
            for(auto it=horizontal+1;it!=returned.points.end();++it)
                Check(it->x+1e-6>=(it-1)->x,"six-slot return control points do not pull backward");
            for(std::size_t i=1;i<joined.points.size();++i)
                Check(joined.points[i].x+1e-6>=joined.points[i-1].x || joined.points[i].y<820,"resumed bay exit moves forward until common merge bend");
        }
        LevelConfig config;config.levelId="expand-test";config.slotCount=5;config.maxSlotExpansions=1;
        config.allowWaitingReuse=true;config.roadLength=1;config.roadSpeed=2;config.exitSpeed=20;
        config.joinDuration=.1;config.mergeHeadway=.1;config.returnDuration=.1;config.roadPoints={{.5,0}};
        auto make=[&](int count) {
            std::vector<Car> cars;std::vector<ParkingCar> positions;
            for(int i=0;i<count;++i) {cars.emplace_back(Color::Red,CarSize::Small,CarCapacities{2,3,4});positions.push_back({0,i,1,1,Direction::Right});}
            return std::make_shared<LevelModel>(cars,std::make_unique<ParkingLot>(1,count,positions),
                std::make_unique<RingBoard>(1,1,std::vector<int>{0},std::vector<Fruit>{{1,Color::Green,0}}),config);
        };
        Runner run(make(7));
        for(int i=0;i<5;++i) run.game->OnCarClicked(i);
        run.Tick(120);
        Check(run.model->CheckResult()==GameResult::Playing && run.model->slotExpandUses()==1,"five full slots retain the expansion rescue opportunity");
        auto before=run.game->ExportSnapshot();Check(before && before->slots.size()==5 && before->slotExpandUses==1,"five-slot snapshot conserves the expansion");
        Check(run.game->OnExpandSlotClicked() && run.model->slots().size()==6 && run.model->slotExpandUses()==0,"expansion creates one empty slot and spends once");
        Check(!run.game->OnExpandSlotClicked(),"expansion cannot be spent twice");
        auto after=run.game->ExportSnapshot();Check(after && after->schemaVersion==3,"expanded state uses snapshot schema three");
        Check(run.game->Restore(*before) && run.model->slots().size()==5 && run.model->slotExpandUses()==1,"restore shrinks back to unexpanded state");
        Check(run.game->Restore(*after) && run.model->slots().size()==6 && run.model->slotExpandUses()==0,"restore reinstates expanded state atomically");
        auto fakeLoss=*before;fakeLoss.finalReport=ResultReport{GameResult::Lose,1,0,5,before->board.version,0};
        Check(!run.game->Restore(fakeLoss),"snapshot cannot forge a loss while expansion and a legal exit remain");
        for(int kind=0;kind<5;++kind) {
            auto bad=*after;
            if(kind==0) bad.slotExpandUses=1;
            if(kind==1) bad.slotExpandUses=-1;
            if(kind==2) bad.slots.emplace_back();
            if(kind==3) bad.slots.resize(4);
            if(kind==4) bad.schemaVersion=2;
            Check(!run.game->Restore(bad) && run.model->slots()==after->slots && run.model->slotExpandUses()==0,
                "invalid expansion snapshot is rejected without partially replacing live state");
        }
        run.game->OnCarClicked(5);run.Tick(120);
        Check(run.model->finalReport() && run.model->finalReport()->result==GameResult::Lose && run.model->finalReport()->occupiedSlots==6,
            "six full slots with no remaining rescue naturally lose");
        Check(!run.model->ExpandWaitingSlot(),"terminal expansion is rejected");
        Runner noExit(make(5));for(int i=0;i<5;++i) noExit.game->OnCarClicked(i);noExit.Tick(120);
        Check(noExit.model->finalReport() && noExit.model->finalReport()->result==GameResult::Lose,"unused expansion cannot rescue when no car can exit");
        auto fresh=level.MakeModel();fresh->SetPaused(true);
        Check(!fresh->ExpandWaitingSlot() && fresh->slots().size()==5 && fresh->slotExpandUses()==1,"pause does not consume expansion");
        fresh->SetPaused(false);Check(fresh->CanExpandSlot() && fresh->ExpandWaitingSlot(),"initial level permits the authorized single expansion");
        fresh=level.MakeModel();Check(fresh->slots().size()==5 && fresh->slotExpandUses()==1,"new session resets five bays and one expansion");
        std::cout<<"SLOT_EXPANSION_TESTS_PASS\n";
    }
    void Generator(const farm::RingLevelDefinition& base,const std::filesystem::path& path) {
        using namespace farm;
        auto root=path.parent_path().parent_path().parent_path()/"out/stage_a/generator";
        std::filesystem::create_directories(root);
        nlohmann::json evidence=nlohmann::json::array();int maxWaiting=0,budgetProbe=0;
        std::uint64_t previousSignature=0;
        for(std::uint64_t seed=1;seed<=100;++seed) {
            auto started=std::chrono::steady_clock::now();auto level=GenerateRingLevel(base,seed);
            double milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
            Check(IsCrossParking(level),"every generated level has real mixed colors and critical blockers");
            int greenExits=0;auto opening=level.MakeParking();for(int id=0;id<24;++id) if(level.carColors[id]==Color::Green && opening->CanExit(id)) ++greenExits;
            Check(greenExits>=2 && greenExits<=3,"every generated opening offers at least two real green exits");
            if(!budgetProbe) for(int budget:{50,100,200}) {
                ParkingSolver probe(level);auto tight=probe.Solve(2,budget),wide=probe.Solve(3,budget);
                if(!tight.exhausted || !wide.solved) continue;
                auto copy=level;Check(CertifyParking(copy,2,budget) && copy.minimumWaiting==3,"exhausted two-bay search proceeds to a genuine certified three-bay solution");++budgetProbe;break;
            }
            //第二条独立链路使用真实控制器、延迟视图回调；不把生成器自己的认证bool当测试结果。
            Check(level.seed>=10000000 && level.seed<=99999999 && level.generationAttempts<512,"readable actual seed and zero fallback");
            Runner run(level.MakeModel());int resumes=0,peak=0;std::set<int> wrongWaiting,blockingResumed;
            for(auto action:level.winningPlan) {
                auto lot=run.model->parking().Save();auto front=lot.positions[action.carId];bool blocksEarlier=false;
                for(int other=0;other<24;++other) if(run.model->cars()[other].state()==CarState::Parked && FruitStage(run.model->cars()[other].color())<FruitStage(run.model->cars()[action.carId].color())) {
                    auto rear=lot.positions[other];bool overlaps=rear.direction==Direction::Right?
                        front.x+front.width>rear.x+rear.width && std::max(front.y,rear.y)<std::min(front.y+front.height,rear.y+rear.height):
                        front.y+front.height>rear.y+rear.height && std::max(front.x,rear.x)<std::min(front.x+front.width,rear.x+rear.width);
                    if(overlaps) blocksEarlier=true;
                }
                bool offColor=blocksEarlier && std::any_of(run.model->board().fruits().begin(),run.model->board().fruits().end(),[&](const Fruit& f) {return FruitStage(f.color)<FruitStage(run.model->cars()[action.carId].color());});
                if(action.type==PlanActionType::Resume) {Check(run.model->canResume(action.carId),"multi-seed resume has a real target");++resumes;}
                if(action.type==PlanActionType::Resume && wrongWaiting.count(action.carId)) blockingResumed.insert(action.carId);
                run.game->OnCarClicked(action.carId);Check(run.view->lastSend==SendResult::Sent,"multi-seed planned input is accepted");
                int frames=0;
                while((!run.view->tasks.empty() || (run.model->cars()[action.carId].state()!=CarState::Waiting && run.model->cars()[action.carId].state()!=CarState::Exited)) && !run.model->finalReport() && frames++<1600) run.Tick();
                Check(frames<1600,"multi-seed action settles within its finite trip");
                if(action.type==PlanActionType::Dispatch && offColor && run.model->cars()[action.carId].state()==CarState::Waiting) wrongWaiting.insert(action.carId);
                int waiting=0;for(const auto& car:run.model->cars()) waiting+=car.state()==CarState::Waiting;peak=std::max(peak,waiting);
            }
            run.Tick(50);
            Check(run.model->finalReport() && run.model->finalReport()->result==GameResult::Win && run.model->finalReport()->loaded==64 &&
                run.model->finalReport()->removedByProps==0 && run.model->finalReport()->occupiedSlots==0 && run.view->carOrigins.size()==64 &&
                run.model->slots().size()==5 && run.model->slotExpandUses()==1 && resumes>0 && peak>=1 && peak<=4,
                "every seed independently wins with all 64 real pickups, five bays and no props/expansion");
            Check(level.minimumWaiting>=2 && peak>=2 && peak<=3 && resumes>=2 && blockingResumed.size()>=2,
                "all seeds require at least two bays and independently resume two distinct cross-color blockers");
            int occupied=0,up=0,right=0;for(const auto& car:level.parkingCars) {occupied+=car.width*car.height;up+=car.direction==Direction::Up;right+=car.direction==Direction::Right;}
            Check(occupied==128 && up>0 && right>0 && up+right==24,"generated footprints stay dense, mixed-axis and never Down");
            auto cells=level.MakeParking()->Save().cells;std::vector<int> empty;
            for(int cell=0;cell<130;++cell) if(cells[cell]<0) empty.push_back(cell);
            Check(empty.size()==2 && empty[0]/13!=empty[1]/13 && empty[0]%13!=empty[1]%13,"two free cells are dispersed across rows and columns");
            auto signature=ParkingSignature(level);
            Check(seed==1 || signature!=previousSignature,"adjacent seeds change actual colored footprints, not just car IDs");
            previousSignature=signature;maxWaiting=std::max(maxWaiting,peak);
            if(seed<=3 || seed==100) {
                auto repeated=GenerateRingLevel(base,seed),actual=GenerateRingLevel(base,level.seed);
                Check(repeated.seed==level.seed && ParkingSignature(repeated)==signature && ParkingSignature(actual)==signature,
                    "both requested and actual seed deterministically reproduce the exact physical puzzle");
            }
            auto snapshot=run.game->ExportSnapshot();Check(snapshot.has_value(),"multi-seed finished state exports a real snapshot");
            auto invalid=*snapshot;invalid.seed^=1;
            Check(!run.game->Restore(invalid) && run.model->finalReport()->result==GameResult::Win,"different-seed snapshot is rejected atomically");
            nlohmann::json item{{"requestedSeed",seed},{"actualSeed",level.seed},{"signature",signature},{"milliseconds",milliseconds},{"attempts",level.generationAttempts},{"peakWaiting",peak},{"minimumWaiting",level.minimumWaiting},{"resumes",resumes},{"blockingCars",blockingResumed.size()},{"greenExits",greenExits}};
            evidence.push_back(item);
            if(seed<=2) {
                //留下完整可读的认证盘面，交付基准与备用盘可直接据此复核。
                nlohmann::json layout;layout["seed"]=level.seed;layout["winningSequence"]=level.winningSequence;
                for(int id=0;id<24;++id) {
                    auto p=level.parkingCars[id];const char* colors[]{"red","green","yellow","orange"};
                    const char* sizes[]{"Small","Medium","Large"};
                    layout["cars"].push_back({{"id",id},{"color",colors[static_cast<int>(level.carColors[id])]},{"size",sizes[static_cast<int>(level.carSizes[id])]},{"x",p.x},{"y",p.y},{"width",p.width},{"height",p.height},{"direction",p.direction==Direction::Right?"Right":"Up"}});
                }
                std::ofstream(root/("seed_"+std::to_string(seed)+".json"))<<layout.dump(2)<<'\n';
            }
            std::cout<<"SEED "<<seed<<" actual="<<level.seed<<" ms="<<milliseconds<<" attempts="<<level.generationAttempts<<" peak="<<peak<<'\n';
        }
        std::ofstream(root/"results.json")<<evidence.dump(2)<<'\n';
        std::cout<<"MULTI_SEED_SOLVER_PASS seeds=100 peak_waiting="<<maxWaiting<<'\n';
        Check(budgetProbe==1,"generator regression must exercise exhausted limit2 followed by solved limit3");
        std::cout<<"GENERATOR_BUDGET_PASS exhausted2_solved3=1 green_exits=2..3 zero_fallback=100\n";
    }
}

int StageATests(const std::string& selection, const std::filesystem::path& path) {
    checks=0;
    const auto level=farm::LoadRingLevel(path);
    if(selection=="playloop") { GeometryGuards(level,path);PlayLoop(level); }
    if(selection=="merge") {CascadeUnlockChecks();Merge(level);}
    if(selection=="props") { Props(level);Expansion(level); }
    if(selection=="generator") Generator(level,path);
    return checks;
}
