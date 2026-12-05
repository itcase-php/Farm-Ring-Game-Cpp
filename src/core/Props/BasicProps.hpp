#pragma once
#include "FarmGame.hpp"

namespace farm {
    class UfoStrategy final : public IPropStrategy {
    public:
        PropType type() const override { return PropType::Ufo; }
        bool HasValidTarget(const PropContext& context) const override {
            for (int point = 0; point < context.board.RoadPointCount(); ++point)
                if (!context.board.FindReachable(point).empty()) return true;
            return false;
        }
        std::vector<int> SelectTargets(const PropContext& context, const std::vector<int>& requested) const override {
            if ((requested.size() != 1 && requested.size() != 2) || requested[0] < 0 || requested[0] > 6) return {};
            std::vector<Fruit> fruits;
            for (int point = 0; point < context.board.RoadPointCount(); ++point)
                for (const auto& fruit : context.board.FindReachable(point))
                    if (static_cast<int>(fruit.color) == requested[0] && !context.board.IsCellLocked(fruit.cellId)) fruits.push_back(fruit);
            std::sort(fruits.begin(), fruits.end(), [](const Fruit& a, const Fruit& b) { return a.cellId < b.cellId; });
            fruits.erase(std::unique(fruits.begin(), fruits.end(), [](const Fruit& a,const Fruit& b) {return a.id==b.id;}),fruits.end());
            if(requested.size()==2) {
                //只在真正临路且解锁的同色候选中找锚点，外圈/不存在/锁定/异色ID均不能进入选择。
                auto anchor=std::find_if(fruits.begin(),fruits.end(),[&](const Fruit& fruit) {return fruit.id==requested[1];});
                if(anchor==fruits.end()) return {};
                int index=static_cast<int>(anchor-fruits.begin()),left=index-1,right=index+1,leftCount=0,rightCount=0;
                std::vector<Fruit> selected{*anchor};
                while(selected.size()<6 && (left>=0 || right<static_cast<int>(fruits.size()))) {
                    bool takeLeft=right>=static_cast<int>(fruits.size());
                    if(left>=0 && right<static_cast<int>(fruits.size())) {
                        int dLeft=anchor->cellId-fruits[left].cellId,dRight=fruits[right].cellId-anchor->cellId;
                        takeLeft=dLeft<dRight || (dLeft==dRight && leftCount<=rightCount);
                    }
                    if(takeLeft) {selected.push_back(fruits[left--]);++leftCount;}
                    else {selected.push_back(fruits[right++]);++rightCount;}
                }
                std::sort(selected.begin(),selected.end(),[](const Fruit& a,const Fruit& b) {return a.cellId<b.cellId;});
                std::vector<int> ids;for(const auto& fruit:selected) ids.push_back(fruit.id);
                return ids;
            }
            std::vector<int> ids;
            for (const auto& fruit : fruits) {
                if (std::find(ids.begin(), ids.end(), fruit.id) != ids.end()) continue;
                ids.push_back(fruit.id);
                if (ids.size() == 6) break; //只收临路、解锁、同色的前6颗，选择顺序可复现
            }
            return ids;
        }
    };
    class ClawStrategy final : public IPropStrategy {
    public:
        PropType type() const override { return PropType::Claw; }
        bool HasValidTarget(const PropContext& context) const override {
            for (const auto& fruit : context.board.fruits())
                if (!context.board.IsCellLocked(fruit.cellId)) return true;
            return false;
        }
        std::vector<int> SelectTargets(const PropContext& context, const std::vector<int>& requested) const override {
            if (requested.size() != 1) return {};
            for (const auto& fruit : context.board.fruits())
                if (fruit.id == requested[0] && !context.board.IsCellLocked(fruit.cellId)) return requested;
            return {}; //任意圈精准移除1颗，不能对已经被动画锁定的格子重复使用
        }
    };
    //车辆置换保持车型与朝向；选择合法性和残局救场能力分别验证，后者必须证明真实出库口。
    class CarSwapStrategy final : public IPropStrategy {
    public:
        PropType type() const override { return PropType::CarSwap; }
        bool HasValidTarget(const PropContext& context) const override {
            for (int first = 0; first < static_cast<int>(context.cars.size()); ++first) {
                if (context.cars[first].state() != CarState::Parked) continue;
                for (int second = first+1; second < static_cast<int>(context.cars.size()); ++second)
                    if (context.cars[second].state() == CarState::Parked && context.parking.CanSwap(first, second)) return true;
            }
            return false;
        }
        std::vector<int> SelectTargets(const PropContext& context, const std::vector<int>& requested) const override {
            if (requested.size() != 2) return {};
            for (int id : requested)
                if (id < 0 || id >= static_cast<int>(context.cars.size()) || context.cars[id].state() != CarState::Parked) return {};
            return context.parking.CanSwap(requested[0], requested[1]) ? requested : std::vector<int>{};
        }
        bool ChangesParking() const override { return true; }
        //仅在克隆停车场上尝试，判负查询不得改变车位、预约或道具库存。
        bool HasParkingExit(const PropContext& context) const override {
            for(int first=0;first<static_cast<int>(context.cars.size());++first) {
                if(context.cars[first].state()!=CarState::Parked) continue;
                for(int second=first+1;second<static_cast<int>(context.cars.size());++second) {
                    auto targets=SelectTargets(context,{first,second});if(targets.empty()) continue;
                    auto copy=context.parking.Clone();if(!ApplyParking(*copy,targets)) continue;
                    for(int id=0;id<static_cast<int>(context.cars.size());++id)
                        if(context.cars[id].state()==CarState::Parked && copy->CanExit(id)) return true;
                }
            }
            return false;
        }
        bool ApplyParking(DispatchSource& parking, const std::vector<int>& targets) const override {
            return targets.size() == 2 && parking.SwapCars(targets[0], targets[1]);
        }
    };
    inline std::vector<std::shared_ptr<const IPropStrategy>> BasicPropStrategies() {
        return {std::make_shared<UfoStrategy>(), std::make_shared<ClawStrategy>(), std::make_shared<CarSwapStrategy>()};
    }
}
