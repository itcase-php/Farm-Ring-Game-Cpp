#pragma once
#include "RingLevel.hpp"
#include <random>
#include <unordered_set>

namespace farm {
    inline std::uint64_t ReadableSeed(std::uint64_t seed) {
        if(seed>=10000000 && seed<=99999999) return seed;
        seed=(seed^(seed>>30))*0xbf58476d1ce4e5b9ULL;
        seed=(seed^(seed>>27))*0x94d049bb133111ebULL;seed^=seed>>31;
        return 10000000+seed%90000000;
    }
    inline int FruitStage(Color color) {return color==Color::Green?0:color==Color::Yellow?1:color==Color::Orange?2:3;}
    struct ParkingSolution {
        bool solved=false,exhausted=false;
        int nodes=0,peakWaiting=0,resumes=0;
        std::vector<PlanAction> actions;
    };

    //规划只在车辆均已停稳时运行。每个动作是一整趟；列内按真实15→0接触顺序收集，
    //列间不借果。数值搜索只负责筛候选，发布前还必须用真实模型和动画回调终验。
    class ParkingSolver {
    public:
        ParkingSolver(const RingLevelDefinition& level,const LevelModel* current=nullptr) {
            auto cars=current?current->cars():level.MakeCars();
            auto positions=current?current->parking().Save().positions:level.parkingCars;
            for(int id=0;id<24;++id) {
                p_colors[id]=cars[id].color();p_capacity[id]=cars[id].Save().capacity;
                p_initial.loaded[id]=static_cast<unsigned char>(cars[id].loaded());
                if(cars[id].state()==CarState::Parked) p_initial.parked|=1u<<id;
                else if(cars[id].state()!=CarState::Waiting && cars[id].state()!=CarState::Exited)
                    throw std::invalid_argument("solver requires settled cars");
                const auto& a=positions[id];
                for(int other=0;other<24;++other) {
                    if(id==other) continue;
                    const auto& b=positions[other];
                    bool blocked=a.direction==Direction::Right?
                        b.x+b.width>a.x+a.width && b.y<a.y+a.height && b.y+b.height>a.y:
                        b.y+b.height>a.y+a.height && b.x<a.x+a.width && b.x+b.width>a.x;
                    if(blocked) p_blockers[id]|=1u<<other;
                }
            }
            auto fruits=current?current->board().fruits():level.fruits;
            std::sort(fruits.begin(),fruits.end(),[](const Fruit& a,const Fruit& b) {return a.cellId<b.cellId;});
            for(const auto& fruit:fruits) p_columns[fruit.cellId%16].push_back(fruit.color);
        }
        const std::array<std::uint32_t,24>& blockers() const { return p_blockers; }
        ParkingSolution Solve(int waitingLimit=4,int nodeLimit=12000,bool preferLoss=false) {
            p_limit=waitingLimit;p_budget=nodeLimit;p_loss=preferLoss;p_seen.clear();p_path.clear();p_result={};
            Search(p_initial,0,0);return p_result;
        }
    private:
        struct State {
            std::uint32_t parked=0;
            std::array<unsigned char,24> loaded{};
            std::array<unsigned char,16> heads{};
        };
        int Waiting(const State& state) const {
            int count=0;
            for(int id=0;id<24;++id) if(!(state.parked&(1u<<id)) && state.loaded[id]<p_capacity[id]) ++count;
            return count;
        }
        int Matches(const State& state,int id) const {
            int count=0;
            for(int slot=15;slot>=0;--slot) if(state.heads[slot]<p_columns[slot].size() &&
                p_columns[slot][state.heads[slot]]==p_colors[id]) ++count;
            return std::min(count,p_capacity[id]-state.loaded[id]);
        }
        bool Search(const State& state,int peak,int resumes) {
            if(++p_result.nodes>p_budget) {p_result.exhausted=true;return false;}
            int waiting=Waiting(state),remaining=0;
            bool resumable=false;
            for(int id=0;id<24;++id) if(!(state.parked&(1u<<id)) && state.loaded[id]<p_capacity[id] && Matches(state,id)>0) resumable=true;
            for(int slot=0;slot<16;++slot) remaining+=static_cast<int>(p_columns[slot].size())-state.heads[slot];
            if((!p_loss && remaining==0) ||
               (p_loss && remaining>0 && waiting==6 && !resumable)) {
                p_result.solved=true;p_result.actions=p_path;p_result.peakWaiting=peak;p_result.resumes=resumes;return true;
            }
            std::string key(reinterpret_cast<const char*>(&state.parked),sizeof(state.parked));
            key.append(reinterpret_cast<const char*>(state.loaded.data()),state.loaded.size());
            key.append(reinterpret_cast<const char*>(state.heads.data()),state.heads.size());
            if(!p_seen.insert(key).second) return false;
            struct Move {int id,matches,score;bool parked;};
            std::vector<Move> moves;
            for(int id=0;id<24;++id) {
                bool parked=(state.parked&(1u<<id))!=0;
                if(state.loaded[id]==p_capacity[id] || (parked && ((p_blockers[id]&state.parked) || waiting>=5+(p_loss?1:0)))) continue;
                int matches=Matches(state,id);
                if(!parked && matches==0) continue;
                if(p_loss && parked && waiting==5 && resumable) continue; //真实加号诊断必须先形成满5槽、无续跑的局面
                int after=waiting+(parked?1:0)-(state.loaded[id]+matches==p_capacity[id]?1:0);
                if(after>p_limit) continue;
                //通关优先收集/释放名额；失败诊断反向优先错误色，仍只使用真实合法动作。
                int score=matches*30+(!parked?8:0);
                for(int other=0;other<24;++other) if((state.parked&(1u<<other)) && (p_blockers[other]&(1u<<id)))
                    score+=p_colors[other]==Color::Green?4:1;
                moves.push_back({id,matches,p_loss?-score:score,parked});
            }
            std::stable_sort(moves.begin(),moves.end(),[](const Move& a,const Move& b) {return a.score>b.score;});
            for(auto move:moves) {
                State next=state;next.parked&=~(1u<<move.id);
                for(int slot=15;slot>=0 && next.loaded[move.id]<p_capacity[move.id];--slot)
                    if(next.heads[slot]<p_columns[slot].size() && p_columns[slot][next.heads[slot]]==p_colors[move.id]) {
                        ++next.heads[slot];++next.loaded[move.id];
                    }
                p_path.push_back({move.parked?PlanActionType::Dispatch:PlanActionType::Resume,move.id});
                if(Search(next,std::max(peak,Waiting(next)),resumes+(move.parked?0:1))) return true;
                p_path.pop_back();if(p_result.exhausted) return false;
            }
            return false;
        }
        State p_initial;
        std::array<Color,24> p_colors{};
        std::array<int,24> p_capacity{};
        std::array<std::uint32_t,24> p_blockers{};
        std::array<std::vector<Color>,16> p_columns;
        int p_limit=4,p_budget=12000;
        bool p_loss=false;
        std::unordered_set<std::string> p_seen;
        std::vector<PlanAction> p_path;
        ParkingSolution p_result;
    };

    struct PlanReplay {bool won=false;int loaded=0,removed=0,occupied=0,peakWaiting=0,resumes=0,blockingResumes=0,blockingCars=0;};
    inline bool IsCrossColorBlocker(const LevelModel& model,int id) {
        const auto positions=model.parking().Save().positions;const auto& front=positions[id];
        for(int other=0;other<static_cast<int>(positions.size());++other) {
            if(model.cars()[other].state()!=CarState::Parked || FruitStage(model.cars()[other].color())>=FruitStage(model.cars()[id].color())) continue;
            const auto& rear=positions[other];
            bool blocks=rear.direction==Direction::Right?
                front.x+front.width>rear.x+rear.width && front.y<rear.y+rear.height && front.y+front.height>rear.y:
                front.y+front.height>rear.y+rear.height && front.x<rear.x+rear.width && front.x+front.width>rear.x;
            if(blocks) return true;
        }
        return false;
    }
    inline PlanReplay VerifyRingPlan(const RingLevelDefinition& level,const std::vector<PlanAction>& plan) {
        auto model=level.MakeModel();PlanReplay report;
        std::set<int> blockingWaits,resumedBlockers;
        struct Completion {double remaining;bool refill;int id;};
        std::vector<Completion> completions;
        auto enqueue=[&](const std::vector<RefillBatch>& batches) {
            for(const auto& batch:batches) {
                int wave=1;for(const auto& move:batch.moves) wave=std::max(wave,move.wave);
                completions.push_back({wave*level.config.refillDuration,true,batch.refillId});
            }
        };
        for(auto action:plan) {
            bool offColor=IsCrossColorBlocker(*model,action.carId) && std::any_of(model->board().fruits().begin(),model->board().fruits().end(),[&](const Fruit& f) {return FruitStage(f.color)<FruitStage(model->cars()[action.carId].color());});
            if((action.type==PlanActionType::Resume)!=model->canResume(action.carId) ||
               model->SendCar(action.carId)!=SendResult::Sent) return report;
            if(action.type==PlanActionType::Resume) {++report.resumes;if(blockingWaits.count(action.carId)) {++report.blockingResumes;resumedBlockers.insert(action.carId);}}
            for(int frame=0;frame<1600;++frame) {
                auto step=model->Step(.025);
                for(const auto& pick:step.picks) {
                    for(const auto& fruit:pick.fruits) if(fruit.cellId<0 || fruit.cellId>=16 || fruit.color!=model->cars()[pick.carId].color()) return report;
                    completions.push_back({level.config.pickDuration,false,pick.pickId});
                }
                enqueue(step.batches);
                auto previous=std::move(completions);completions.clear();
                for(auto completion:previous) {
                    completion.remaining-=.025;
                    if(completion.remaining>1e-8) completions.push_back(completion);
                    else if(completion.refill) enqueue(model->OnRefillFinished(completion.id));
                    else model->OnPickFinished(completion.id);
                }
                auto state=model->cars()[action.carId].state();
                if((state==CarState::Exited || state==CarState::Waiting) && completions.empty() && !model->board().IsPendingRefill()) break;
                if(frame==1599) return report;
            }
            int waiting=0;for(const auto& car:model->cars()) if(car.state()==CarState::Waiting) ++waiting;
            if(action.type==PlanActionType::Dispatch && offColor && model->cars()[action.carId].state()==CarState::Waiting) blockingWaits.insert(action.carId);
            report.peakWaiting=std::max(report.peakWaiting,waiting);
            if(model->slots().size()!=5 || model->slotExpandUses()!=level.config.maxSlotExpansions) return report;
        }
        report.blockingCars=static_cast<int>(resumedBlockers.size());
        report.won=model->CheckResult()==GameResult::Win;
        if(model->finalReport()) {
            report.loaded=model->finalReport()->loaded;report.removed=model->finalReport()->removedByProps;report.occupied=model->finalReport()->occupiedSlots;
        }
        report.won=report.won && report.loaded==64 && report.removed==0 && report.occupied==0;
        return report;
    }

    class ParkingTiler {
    public:
        bool Generate(std::mt19937_64& random) {
            p_cells.fill(0);p_remaining={12,8,4};p_cars.clear();p_holes.clear();p_nodes=0;
            return Fill(random);
        }
        const std::vector<ParkingCar>& cars() const {return p_cars;}
    private:
        bool Fill(std::mt19937_64& random) {
            if(++p_nodes>1000) return false;
            auto found=std::find(p_cells.begin(),p_cells.end(),0);
            if(found==p_cells.end()) return p_cars.size()==24 && p_holes.size()==2;
            int cell=static_cast<int>(found-p_cells.begin()),x=cell%13,y=cell/13;
            std::array<int,7> choices{0,1,2,3,4,5,6};std::shuffle(choices.begin(),choices.end(),random);
            for(int choice:choices) {
                if(choice==6) {
                    if(p_holes.size()==2) continue;
                    if(!p_holes.empty()) {int a=p_holes.front();if(a/13==y || a%13==x || ((a/13+a%13)&1)==((x+y)&1)) continue;}
                    p_cells[cell]=1;p_holes.push_back(cell);
                    if(Fill(random)) return true;
                    p_holes.pop_back();p_cells[cell]=0;continue;
                }
                int size=choice/2,capacity=size+2,w=choice%2?2:capacity,h=choice%2?capacity:2;
                if(!p_remaining[size] || x+w>13 || y+h>10) continue;
                bool free=true;for(int dy=0;dy<h;++dy) for(int dx=0;dx<w;++dx) if(p_cells[(y+dy)*13+x+dx]) free=false;
                if(!free) continue;
                for(int dy=0;dy<h;++dy) for(int dx=0;dx<w;++dx) p_cells[(y+dy)*13+x+dx]=1;
                --p_remaining[size];p_cars.push_back({x,y,w,h,choice%2?Direction::Up:Direction::Right});
                if(Fill(random)) return true;
                p_cars.pop_back();++p_remaining[size];
                for(int dy=0;dy<h;++dy) for(int dx=0;dx<w;++dx) p_cells[(y+dy)*13+x+dx]=0;
                if(p_nodes>1000) return false;
            }
            return false;
        }
        std::array<unsigned char,130> p_cells{};
        std::array<int,3> p_remaining{};
        std::vector<ParkingCar> p_cars;
        std::vector<int> p_holes;
        int p_nodes=0;
    };

    inline bool IsCrossParking(const RingLevelDefinition& level) {
        ParkingSolver solver(level);const auto& blockers=solver.blockers();
        int blocked=0,greenExits=0,critical[3]{};
        for(int id=0;id<24;++id) {
            if(blockers[id]) ++blocked;
            if(!blockers[id] && level.carColors[id]==Color::Green) ++greenExits;
            int color=level.carColors[id]==Color::Green?0:level.carColors[id]==Color::Yellow?1:level.carColors[id]==Color::Orange?2:3;
            for(int other=0;other<24;++other) if(color<3 && (blockers[id]&(1u<<other)) && level.carColors[id]!=level.carColors[other]) {++critical[color];break;}
        }
        if(blocked<16 || greenExits<2 || greenExits>3 || critical[0]<2 || critical[1]<2 || critical[2]<2) return false;
        int richRows=0;
        for(int y=0;y<10;++y) {
            std::set<Color> colors;
            for(int id=0;id<24;++id) if(level.parkingCars[id].y<=y && level.parkingCars[id].y+level.parkingCars[id].height>y) colors.insert(level.carColors[id]);
            if(colors.size()<2) return false;
            if(colors.size()>=3) ++richRows;
        }
        return richRows>=6;
    }

    inline bool CertifyParking(RingLevelDefinition& level,int requiredMinimum=1,int searchBudget=12000) {
        if(!IsCrossParking(level)) return false;
        ParkingSolver solver(level);
        auto flat=solver.Solve(requiredMinimum-1,3000);
        if(flat.solved || flat.exhausted) return false; //完整排除更低暂存解；预算耗尽不能充当难度证明
        for(int limit=requiredMinimum;limit<=3;++limit) {
            auto solution=solver.Solve(limit,searchBudget);
            if(solution.exhausted) {if(limit==3) return false;continue;} //较紧名额预算耗尽不证明无解，继续较宽上限认证。
            if(!solution.solved) continue;
            auto real=VerifyRingPlan(level,solution.actions);
            if(!real.won || real.blockingCars<requiredMinimum || real.resumes<requiredMinimum || real.peakWaiting<requiredMinimum || real.peakWaiting>3) return false;
            level.minimumWaiting=limit;level.peakWaiting=real.peakWaiting;level.winningPlan=std::move(solution.actions);
            level.winningSequence.clear();for(auto action:level.winningPlan) if(action.type==PlanActionType::Dispatch) level.winningSequence.push_back(action.carId);
            level.Validate();return true;
        }
        return false;
    }

    inline RingLevelDefinition GenerateRingLevel(const RingLevelDefinition& base,std::uint64_t seed) {
        constexpr Color colors[]{Color::Green,Color::Yellow,Color::Orange,Color::Red};
        int tilings=0,cross=0;
        for(int attempt=0;attempt<512;++attempt) {
            std::uint64_t candidateSeed=ReadableSeed(seed);
            if(attempt) candidateSeed=ReadableSeed(candidateSeed+0x9e3779b97f4a7c15ULL*attempt);
            std::mt19937_64 random(candidateSeed);ParkingTiler tiler;
            if(!tiler.Generate(random)) continue;
            ++tilings;
            auto level=base;level.seed=candidateSeed;level.config.seed=candidateSeed;level.requestedSeed=seed;level.generated=true;level.generationAttempts=attempt+1;
            level.parkingCars=tiler.cars();std::shuffle(level.parkingCars.begin(),level.parkingCars.end(),random);
            level.carColors.assign(24,Color::Green);level.carSizes.clear();
            for(const auto& car:level.parkingCars) level.carSizes.push_back(static_cast<CarSize>(std::max(car.width,car.height)-2));
            ParkingSolver topology(level);auto blockers=topology.blockers();std::uint32_t remaining=(1u<<24)-1;
            std::vector<int> order;
            while(remaining) {
                std::vector<int> free;
                for(int id=0;id<24;++id) if((remaining&(1u<<id)) && !(blockers[id]&remaining)) free.push_back(id);
                if(free.empty()) break;
                int id=free[random()%free.size()];order.push_back(id);remaining&=~(1u<<id);
            }
            if(remaining) continue;
            //平铺是热点：同一合法骨架尝试少量配色，避免仅因配色筛选失败就重做几何。
            //同种子重放从同一骨架/配色开始；actualSeed可直接交给CLI复现。
            for(int variant=0;variant<16;++variant) {
                for(int size=0;size<3;++size) {
                    std::vector<int> group;for(int id:order) if(static_cast<int>(level.carSizes[id])==size) group.push_back(id);
                    int perColor=size==0?3:size==1?2:1;
                    std::vector<Color> assignment;for(int i=0;i<static_cast<int>(group.size());++i) assignment.push_back(colors[i/perColor]);
                    std::shuffle(assignment.begin(),assignment.end(),random); //各体型内充分均匀打散，仍由实际seed确定性重放。
                    for(std::size_t i=0;i<group.size();++i) level.carColors[group[i]]=assignment[i];
                }
                if(IsCrossParking(level)) ++cross;
                if(CertifyParking(level,2)) return level;
            }
        }
        //发布的基准JSON本身也是完整认证的交叉盘；有限搜索耗尽时仍返回有真解的盘，
        //实际生效seed如实保留基准值，不伪称请求种子已经生成成功。
        auto fallback=base;fallback.requestedSeed=seed;fallback.generated=true;fallback.generationAttempts=512;
        if(!CertifyParking(fallback,2)) throw std::runtime_error("base parking is not a certified fallback; tilings="+std::to_string(tilings)+" cross="+std::to_string(cross));
        return fallback;
    }
}
