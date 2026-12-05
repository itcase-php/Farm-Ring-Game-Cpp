#include "RingGameView.hpp"
#include "UiText.hpp"
#include <set>

namespace farm {
    namespace {
        constexpr ::Color WhiteColor{255,255,255,255}, Ink{88,73,52,255}, Muted{133,115,82,255}, RoadColor{123,139,171,255};
        Vector2 V(Point2 p) { return {static_cast<float>(p.x),static_cast<float>(p.y)}; }
        float F(double value) { return static_cast<float>(value); }
        double Smooth(double t) { t=std::clamp(t,0.0,1.0); return t*t*(3-2*t); }
        bool Inside(CanvasPoint p, Rectangle rect) { return p.inside && CheckCollisionPointRec({p.x,p.y},rect); }
        void Button(Rectangle rect, bool active=true) {
            DrawRectangleRounded({rect.x,rect.y+5,rect.width,rect.height},0.22f,12,{178,154,116,255});
            DrawRectangleRounded(rect,0.22f,12,active ? ::Color{244,230,201,255} : ::Color{211,203,184,255});
            DrawRectangleRoundedLinesEx({rect.x+5,rect.y+5,rect.width-10,rect.height-10},0.20f,12,2,{219,196,159,255});
        }
    }
    RingGameView::RingGameView(const AssetStore& assets,const RingLevelDefinition& level) : v_assets(assets),v_level(level) {
        v_canvas=LoadRenderTexture(CanvasWidth,CanvasHeight);
        if(!IsRenderTextureValid(v_canvas)) throw std::runtime_error("Cannot create game canvas");
        SetTextureFilter(v_canvas.texture,TEXTURE_FILTER_BILINEAR);
        const char* fragment=R"(#version 330
            in vec2 fragTexCoord; in vec4 fragColor;
            uniform sampler2D texture0; uniform vec4 colDiffuse; uniform vec3 bodyTint;
            out vec4 finalColor;
            void main() {
                vec4 color=texture(texture0,fragTexCoord)*colDiffuse*fragColor;
                float hi=max(color.r,max(color.g,color.b)), lo=min(color.r,min(color.g,color.b));
                if(hi>0.20 && hi-lo>0.12) color.rgb=mix(color.rgb,bodyTint*(0.30+0.70*hi),0.97);
                finalColor=color;
            })";
        v_carShader=LoadShaderFromMemory(nullptr,fragment);
        if(!IsShaderValid(v_carShader)) throw std::runtime_error("Cannot create car shader");
        v_bodyLocation=GetShaderLocation(v_carShader,"bodyTint");
    }
    RingGameView::~RingGameView() { UnloadShader(v_carShader); UnloadRenderTexture(v_canvas); }
    void RingGameView::ShowState(const LevelModel& model) const {
        bool hadLayout=v_waitingTotal>0;
        v_model=&model;v_joinDirty=true;
        int total=static_cast<int>(model.slots().size());
        if(v_waitingTotal!=total) {
            v_waitingPrevious=v_waitingTotal?v_waitingTotal:total;
            v_waitingElapsed=v_waitingTotal?0:.25;v_waitingTotal=total;
        }
        v_joinOrigins.resize(model.cars().size());
        for(int id=0;id<static_cast<int>(model.cars().size());++id) {
            if(model.cars()[id].state()==CarState::Joining && model.motion(id).resumed) {
                if(!v_joinOrigins[id]) v_joinOrigins[id]=hadLayout && model.motion(id).resumeSlotCount==total?
                    WaitingSlotPosition(SlotIndex(id)):JoinOrigin(id);
            } else v_joinOrigins[id].reset();
        }
        if(v_nextCargoSlot.size()!=model.cars().size()) {
            v_nextCargoSlot.clear();for(const auto& car:model.cars()) v_nextCargoSlot.push_back(car.loaded());
            v_carBounce.assign(model.cars().size(),1);v_carBounceFrom.assign(model.cars().size(),0);
            v_slotPop.assign(model.cars().size(),std::array<double,4>{1,1,1,1});
        }
        if(!model.finalReport()) v_result.reset(); //从终局读回中途快照时，不能保留旧结算遮罩
    }
    void RingGameView::ShowResult(GameResult result) const { v_result=result; }
    void RingGameView::ShowSend(SendResult result) const {
        if(result==SendResult::Blocked) Message(u8"前方有车阻挡");
        if(result==SendResult::NoSlot) {
            bool moving=v_model && std::any_of(v_model->cars().begin(),v_model->cars().end(),[](const Car& car) {
                return car.state()==CarState::ExitingParking || car.state()==CarState::Joining ||
                    car.state()==CarState::Driving || car.state()==CarState::Leaving;
            });
            Message(moving?u8"候车位已满，等待在途车辆驶出":
                v_model && v_model->CanExpandSlot()?u8"候车位已满，可点绿+扩位或续跑高亮车":u8"候车位已满，可点高亮车续跑或用道具");
        }
        if(result==SendResult::Invalid) Message(u8"当前不能发车或续跑");
    }
    void RingGameView::Message(std::string text) const { v_message=std::move(text); v_messageTime=2.2; }
    void RingGameView::PlayPick(int carId,const std::vector<Fruit>& fruits,std::function<void()> done) const {
        if(carId>=0) for(const auto& fruit:fruits) {
            if(fruit.cellId<0 || fruit.cellId>=16 || fruit.color!=v_model->cars()[carId].color())
                throw std::logic_error("car pickup must originate on unlocked inner ring with matching color");
            ++v_carPicks;v_maxPickCell=std::max(v_maxPickCell,fruit.cellId);
        }
        int first=carId>=0?v_nextCargoSlot.at(carId):0;
        if(carId>=0) v_nextCargoSlot[carId]+=static_cast<int>(fruits.size());
        for(const auto& fruit:fruits) v_ripples.push_back({v_level.geometry.FruitPosition(fruit.cellId),v_level.geometry.sizes[fruit.cellId/16],0});
        v_picks.push_back({carId,first,fruits,0,std::move(done)});
    }
    void RingGameView::PlayRefill(const RefillBatch& batch,std::function<void(int)> done) const {
        //各波只沿同方位落入相邻内圈，时长不再包含横向借位的计算
        v_refills.push_back({batch,0,v_level.config.refillDuration,std::move(done)});
        for(const auto& move:batch.moves) v_fruitJelly.erase(move.fruitId);
    }
    void RingGameView::CancelAnimations() {
        v_picks.clear();v_refills.clear();v_nextCargoSlot.clear();v_carBounce.clear();v_carBounceFrom.clear();v_slotPop.clear();
        v_particles.clear();v_ripples.clear();v_waitingTotal=0;v_waitingPrevious=0;v_waitingElapsed=.25;
        v_blockedNudge.clear();v_blockerFlash.clear();
        v_fruitJelly.clear();v_joinOrigins.clear();
    }
    void RingGameView::Reset() {
        CancelAnimations(); v_result.reset(); v_model=nullptr; v_target.reset(); v_swapCar=-1;v_paused=false; v_message.clear();v_messageTime=0;
        v_carPicks=0;v_maxPickCell=-1;
        v_visualTime=0;v_rules=false;v_hover={0,0,false};
    }
    void RingGameView::Advance(double dt) {
        if(v_paused || v_rules) return;
        v_visualTime+=dt;
        for(auto it=v_fruitJelly.begin();it!=v_fruitJelly.end();) {
            it->second+=dt;
            if(it->second>=.34 || !FindFruit(it->first)) it=v_fruitJelly.erase(it);else ++it;
        }
        for(auto& time:v_blockedNudge) time+=dt;
        for(auto& time:v_blockerFlash) time+=dt;
        v_messageTime=std::max(0.0,v_messageTime-dt);
        v_waitingElapsed=std::min(.25,v_waitingElapsed+dt);v_joinDirty=true;
        for(auto& time:v_carBounce) time+=dt;
        for(auto& slots:v_slotPop) for(auto& time:slots) time+=dt;
        for(auto& spark:v_particles) {
            spark.elapsed+=dt;spark.position.x+=spark.velocity.x*dt;spark.position.y+=spark.velocity.y*dt;
            spark.velocity.y+=210*dt;
        }
        v_particles.erase(std::remove_if(v_particles.begin(),v_particles.end(),[](const auto& p) {return p.elapsed>=p.life;}),v_particles.end());
        for(auto& ripple:v_ripples) ripple.elapsed+=dt;
        v_ripples.erase(std::remove_if(v_ripples.begin(),v_ripples.end(),[](const auto& p) {return p.elapsed>=.22;}),v_ripples.end());
        if(v_result) return; //终局只收尾装载特效，不再产生逻辑回调
        std::vector<std::function<void()>> completions;
        auto picks=std::move(v_picks); v_picks.clear();
        for(auto& pick:picks) {
            pick.elapsed+=dt;
            if(pick.elapsed+1e-8>=v_level.config.pickDuration) {
                if(pick.carId>=0) for(int i=0;i<static_cast<int>(pick.fruits.size());++i) LandCargo(pick.carId,pick.firstSlot+i);
                completions.push_back(std::move(pick.done));
            }
            else v_picks.push_back(std::move(pick));
        }
        auto refills=std::move(v_refills); v_refills.clear();
        for(auto& refill:refills) {
            refill.elapsed+=dt;
            int maxWave=1;
            for(const auto& move:refill.batch.moves) maxWave=std::max(maxWave,move.wave);
            if(refill.elapsed+1e-8>=maxWave*refill.waveDuration) {
                for(const auto& move:refill.batch.moves) v_fruitJelly[move.fruitId]=0;
                auto done=std::move(refill.done); int id=refill.batch.refillId;
                completions.push_back([done,id]() { done(id); });
            } else v_refills.push_back(std::move(refill));
        }
        //先移除已经完成的表现记录，再调用控制器；回调产生的新批次不会使遍历失效
        for(auto& done:completions) done();
    }
    int RingGameView::ColorIndex(Color color) {
        if(color==Color::Green) return 0;
        if(color==Color::Yellow) return 1;
        if(color==Color::Orange) return 2;
        return 3;
    }
    ::Color RingGameView::BodyColor(Color color) {
        static constexpr ::Color palette[]{{101,203,44,255},{242,201,42,255},{240,132,39,255},{224,68,60,255}};
        return palette[ColorIndex(color)];
    }
    void RingGameView::Text(const char* text,float x,float y,float size,::Color color,bool art) const {
        DrawTextEx(art?v_assets.artFont():v_assets.chineseFont(),text,{x,y},size,art?0.5f:1.0f,color);
    }
    float RingGameView::CenteredX(const char* text,float size,bool art,float center) const {
        return center-MeasureTextEx(art?v_assets.artFont():v_assets.chineseFont(),text,size,art?.5f:1.0f).x/2;
    }
    void RingGameView::CenteredText(const char* text,float y,float size,::Color color,bool art) const {
        Text(text,CenteredX(text,size,art),y,size,color,art);
    }
    double RingGameView::GuidancePulse() const { return .5+.5*std::sin(v_visualTime*3.2); }
    void RingGameView::PlayBlockedNudge(int id) {
        if(!v_model || (v_model->cars()[id].state()!=CarState::Parked && v_model->cars()[id].state()!=CarState::Waiting)) return;
        bool waiting=v_model->cars()[id].state()==CarState::Waiting;
        if(!waiting && v_model->parking().CanExit(id)) return;
        if(v_blockedNudge.size()!=v_model->cars().size()) {
            v_blockedNudge.assign(v_model->cars().size(),1);v_blockerFlash.assign(v_model->cars().size(),1);
        }
        v_blockedNudge[id]=0;
        if(waiting) return; //未露色候车仅轻晃自身，不扫描停车格或改动名额。
        const auto& lot=static_cast<const ParkingLot&>(v_model->parking());
        auto saved=lot.Save();const auto& car=saved.positions[id];
        //只扫描车头到边界的格子，最近接触车先闪；预约区仍由模型判定，动画绝不提交位置。
        for(int step=0;step<std::max(v_level.geometry.columns,v_level.geometry.rows);++step) {
            bool horizontal=car.direction==Direction::Right || car.direction==Direction::Left;
            for(int side=0;side<(horizontal?car.height:car.width);++side) {
                int x=car.x+side,y=car.y+side;
                switch(car.direction) {
                    case Direction::Right:x=car.x+car.width+step;break;
                    case Direction::Left:x=car.x-1-step;break;
                    case Direction::Up:y=car.y+car.height+step;break;
                    case Direction::Down:y=car.y-1-step;break;
                }
                if(x<0 || y<0 || x>=v_level.geometry.columns || y>=v_level.geometry.rows) continue;
                int cell=y*v_level.geometry.columns+x;
                int owner=saved.cells[cell]>=0?saved.cells[cell]:saved.reservations[cell];
                if(owner>=0 && owner!=id) {v_blockerFlash[owner]=0;return;}
            }
        }
    }
    void RingGameView::Sprite(const std::string& name,Rectangle bounds,float opacity) const {
        auto texture=v_assets.texture(name);
        float scale=std::min(bounds.width/texture.width,bounds.height/texture.height);
        float w=texture.width*scale,h=texture.height*scale;
        DrawTexturePro(texture,{0,0,F(texture.width),F(texture.height)},
            {bounds.x+(bounds.width-w)/2,bounds.y+(bounds.height-h)/2,w,h},{0,0},0,Fade(WhiteColor,opacity));
    }
    void RingGameView::CarSprite(const std::string& name,Rectangle bounds,::Color body,float rotation) const {
        const float tint[]{body.r/255.0f,body.g/255.0f,body.b/255.0f};
        SetShaderValue(v_carShader,v_bodyLocation,tint,SHADER_UNIFORM_VEC3);
        auto texture=v_assets.texture(name);
        float scale=std::min(bounds.width/texture.width,bounds.height/texture.height);
        float w=texture.width*scale,h=texture.height*scale;
        //保留官方八向透视，只补足相邻方向之间的小角度，不用单张车图整圈硬旋转
        BeginShaderMode(v_carShader);
        DrawTexturePro(texture,{0,0,F(texture.width),F(texture.height)},
            {bounds.x+bounds.width/2,bounds.y+bounds.height/2,w,h},{w/2,h/2},rotation,WhiteColor);
        EndShaderMode();
    }
    void RingGameView::DrawFruit(Color color,Point2 p,double size,float opacity,double squash,float brightness) const {
        auto texture=v_assets.texture(v_assets.fruitNames()[ColorIndex(color)]);
        double scale=std::min(size/texture.width,size*1.2/texture.height);
        double w=texture.width*scale*squash,h=texture.height*scale/squash;
        auto light=static_cast<unsigned char>(255*brightness);
        DrawTexturePro(texture,{0,0,F(texture.width),F(texture.height)},
            {F(p.x-w/2),F(p.y-h/2),F(w),F(h)},{0,0},0,Fade(::Color{light,light,light,255},opacity));
    }
    Point2 RingGameView::WaitingSlotPosition(int slot) const {
        auto target=v_level.geometry.WaitingPosition(slot,v_waitingTotal);
        return slot<v_waitingPrevious?Lerp(v_level.geometry.WaitingPosition(slot,v_waitingPrevious),target,Smooth(v_waitingElapsed/.25)):target;
    }
    Point2 RingGameView::JoinOrigin(int id) const {
        if(id<static_cast<int>(v_joinOrigins.size()) && v_joinOrigins[id]) return *v_joinOrigins[id];
        int count=v_model->motion(id).resumeSlotCount;
        auto target=v_level.geometry.WaitingPosition(SlotIndex(id),count?count:static_cast<int>(v_model->slots().size()));
        if(count>v_level.config.slotCount && v_model->slotExpandTime()>=0) {
            double t=Smooth((v_model->motion(id).joinStart-v_model->slotExpandTime())/.25);
            return Lerp(v_level.geometry.WaitingPosition(SlotIndex(id),count-1),target,t);
        }
        return target;
    }
    Rectangle RingGameView::WaitingBounds(int slot) const {
        auto p=WaitingSlotPosition(slot);return {F(p.x-51),F(p.y-35),102,70};
    }
    int RingGameView::SlotIndex(int id) const {
        if(v_model) for(int i=0;i<static_cast<int>(v_model->slots().size());++i) if(v_model->slots()[i]==id) return i;
        return 0;
    }
    void RingGameView::ComputeJoinDistances() const {
        if(!v_joinDirty) return;
        v_joinDirty=false;v_joinDistances.assign(v_model->cars().size(),0);
        const auto& lot=static_cast<const ParkingLot&>(v_model->parking());
        std::vector<int> queue;
        for(int id=0;id<static_cast<int>(v_model->cars().size());++id)
            if(v_model->cars()[id].state()==CarState::Joining) queue.push_back(id);
        std::sort(queue.begin(),queue.end(),[&](int a,int b) { return v_model->motion(a).roadStart<v_model->motion(b).roadStart; });
        std::optional<double> previous;
        double shared=v_level.geometry.MergeTailLength();
        for(int id:queue) {
            const auto& motion=v_model->motion(id);
            Point2 source=motion.resumed?JoinOrigin(id):
                v_level.geometry.ParkingCenter(lot.positions()[id],lot.ExitDistance(id));
            auto path=v_level.geometry.JoinPath(source,motion.resumed);
            bool queued=motion.roadStart>motion.joinStart+v_level.config.joinDuration+1e-8;
            double span=queued?std::max(v_level.config.joinDuration,motion.roadStart-motion.joinStart):v_level.config.joinDuration;
            double traveled=ApproachDistance(path.length(),v_model->time()-motion.joinStart,span,
                motion.resumed?0:v_level.config.exitSpeed*v_level.geometry.cellSize,v_level.config.roadSpeed);
            double remaining=path.length()-traveled;
            //排队车把启动分配到真实预约窗口；非排队曲线保持原样，安全距离仍由共同尾段约束。
            //入口中前车尚未到共同尾段时，后车先停在尾段外；进入队列后至少保持100像素
            if(previous) remaining=std::max(remaining,std::min(*previous,shared)+100);
            remaining=std::min(remaining,path.length());
            v_joinDistances[id]=path.length()-remaining;previous=remaining;
        }
    }
    PathPose RingGameView::BaseCarPose(int id) const {
        const auto& geometry=v_level.geometry;
        const auto& car=v_model->cars()[id]; const auto& motion=v_model->motion(id);
        const auto& lot=static_cast<const ParkingLot&>(v_model->parking());
        const auto& parked=lot.positions()[id];
        if(car.state()==CarState::Parked || car.state()==CarState::ExitingParking) {
            double angle=parked.direction==Direction::Left?3.14159265359:
                         parked.direction==Direction::Up?-1.57079632679:parked.direction==Direction::Down?1.57079632679:0;
            return {geometry.ParkingCenter(parked,lot.progress(id)),angle};
        }
        if(car.state()==CarState::Joining) {
            Point2 source=motion.resumed ? JoinOrigin(id) : geometry.ParkingCenter(parked,lot.ExitDistance(id));
            auto path=geometry.JoinPath(source,motion.resumed);
            ComputeJoinDistances();return path.At(v_joinDistances[id]);
        }
        if(car.state()==CarState::Waiting) return {WaitingSlotPosition(SlotIndex(id)),0};
        if(car.state()==CarState::Returning) {
            auto path=geometry.ReturnPath(SlotIndex(id),v_waitingTotal);
            auto pose=path.At(ApproachDistance(path.length(),v_model->time()-motion.waitStart,v_level.config.returnDuration,v_level.config.roadSpeed,0));
            if(v_waitingElapsed<.25) {
                auto old=geometry.ReturnPath(SlotIndex(id),v_waitingPrevious);
                auto before=old.At(ApproachDistance(old.length(),v_model->time()-motion.waitStart,v_level.config.returnDuration,v_level.config.roadSpeed,0));
                double t=Smooth(v_waitingElapsed/.25);pose={Lerp(before.position,pose.position,t),LerpAngle(before.angle,pose.angle,t)};
            }
            return pose;
        }
        if(car.state()==CarState::Leaving) {
            double endTime=motion.roadStart+v_level.config.roadLength/v_level.config.roadSpeed;
            if(v_model->time()>endTime) {
                double t=Smooth((v_model->time()-endTime)/v_level.config.leaveDuration);
                auto end=geometry.road.At(geometry.road.length());
                return {Lerp(end.position,{end.position.x+std::cos(end.angle)*180,end.position.y+std::sin(end.angle)*180},t),end.angle};
            }
        }
        return geometry.road.At(v_model->RoadDistance(id));
    }
    PathPose RingGameView::CarPose(int id) const {
        auto pose=BaseCarPose(id);pose.position.y+=CarBounce(id);
        if(v_model->cars()[id].state()==CarState::Waiting && id<static_cast<int>(v_blockedNudge.size()) && v_blockedNudge[id]<.18)
            pose.position.x+=2.2*std::sin(36*v_blockedNudge[id])*(1-v_blockedNudge[id]/.18);
        if(v_model->cars()[id].state()==CarState::Parked && id<static_cast<int>(v_blockedNudge.size()) && v_blockedNudge[id]<.18) {
            double time=v_blockedNudge[id],distance=time<.055?6.5*Smooth(time/.055):6.5*(1-Smooth((time-.055)/.125));
            auto direction=static_cast<const ParkingLot&>(v_model->parking()).positions()[id].direction;
            switch(direction) {
                case Direction::Right:pose.position.x+=distance;break;
                case Direction::Left:pose.position.x-=distance;break;
                case Direction::Up:pose.position.y-=distance;break;
                case Direction::Down:pose.position.y+=distance;break;
            }
        }
        return pose;
    }
    Rectangle RingGameView::CarBounds(int id) const {
        auto pose=CarPose(id); const auto& car=v_model->cars()[id];
        const auto& parked=static_cast<const ParkingLot&>(v_model->parking()).positions()[id];
        double roadLength=car.Save().size==CarSize::Large?84:car.Save().size==CarSize::Medium?72:60;
        double length=roadLength,width=43;
        if(car.state()==CarState::Parked || car.state()==CarState::ExitingParking) {
            double w=parked.width*v_level.geometry.cellSize*0.96,h=parked.height*v_level.geometry.cellSize*0.96;
            if(car.state()==CarState::ExitingParking) {
                const auto& lot=static_cast<const ParkingLot&>(v_model->parking());
                //显示尺寸随出库距离渐变；完整逻辑车身及车尾预约仍按原网格释放。
                double t=Smooth(lot.progress(id)/lot.ExitDistance(id));
                bool horizontal=parked.direction==Direction::Left || parked.direction==Direction::Right;
                w=w*(1-t)+(horizontal?roadLength:43)*t;
                h=h*(1-t)+(horizontal?43:roadLength)*t;
            }
            return {F(pose.position.x-w/2),F(pose.position.y-h/2),F(w),F(h)};
        } else if(car.state()==CarState::Joining && v_model->motion(id).resumed) {
            ComputeJoinDistances();
            double t=Smooth(v_joinDistances[id]/160); //随实际离位路程缩放，排队未动时保留候车尺寸。
            length=98*(1-t)+roadLength*t;width=56*(1-t)+43*t;
        } else if(car.state()==CarState::Returning) {
            double t=Smooth((v_model->time()-v_model->motion(id).waitStart)/0.35);
            length=roadLength*(1-t)+98*t;width=43*(1-t)+56*t;
        } else if(car.state()==CarState::Waiting) { length=98;width=56; }
        double angle=std::fmod(pose.angle+6.28318530718,6.28318530718);
        int octant=static_cast<int>(std::floor(angle/0.785398163397+0.5))%8;
        if(octant==2 || octant==6) std::swap(length,width);
        if(octant%2==1) width=length;
        return {F(pose.position.x-length/2),F(pose.position.y-width/2),F(length),F(width)};
    }
    int RingGameView::DisplayedLoad(int id) const {
        int loaded=v_model->cars()[id].loaded();
        for(const auto& pick:v_picks) if(pick.carId==id) loaded-=static_cast<int>(pick.fruits.size());
        return std::max(0,loaded);
    }
    Point2 RingGameView::CargoPosition(int id,int slot) const {
        auto pose=CarPose(id);int capacity=v_model->cars()[id].Save().capacity;
        double x=slot%2?12.5:-12.5,y=0,lift=0;
        if(capacity==3 && slot==2) {x=0;lift=16;}
        if(capacity==4) {x=slot%2?10.5:-10.5;y=slot<2?5:-3;lift=slot<2?0:18;}
        //部分跟随车体纵轴投影，斜行有明确转角，竖行仍保留可读横距；高度不随车头翻转。
        double turn=.40*std::sin(2*pose.angle),c=std::cos(turn),s=std::sin(turn);
        return {pose.position.x+c*x-s*y,pose.position.y-10-(capacity==4?2:0)+.55*(s*x+c*y)-lift};
    }
    double RingGameView::CargoFruitSize(int id) const { int capacity=v_model->cars()[id].Save().capacity;return capacity==2?23:capacity==3?25:26; }
    double RingGameView::SlotScale(int id,int slot) const {
        double t=v_slotPop.at(id).at(slot);
        if(t>=.18) return 1;
        //落地第一帧仍为1，随后迅速到1.28，再压至0.88回到1，飞果与堆叠无尺寸断层。
        if(t<.03) return 1+.28*Smooth(t/.03);
        if(t<.10) return 1.28-.40*Smooth((t-.03)/.07);
        return .88+.12*Smooth((t-.10)/.08);
    }
    double RingGameView::CarBounce(int id) const {
        if(id>=static_cast<int>(v_carBounce.size()) || v_carBounce[id]>=.16) return 0;
        double t=v_carBounce[id];
        if(t<.03) return v_carBounceFrom[id]+(3-v_carBounceFrom[id])*Smooth(t/.03);
        double u=(t-.03)/.13;
        return 3*std::exp(-3*u)*std::cos(4*u)*(1-Smooth(u));
    }
    std::vector<int> RingGameView::CargoOrder(int id,int loaded) const {
        std::vector<int> order;for(int slot=0;slot<loaded;++slot) order.push_back(slot);
        int capacity=v_model->cars()[id].Save().capacity;
        std::sort(order.begin(),order.end(),[&](int a,int b) {
            int layerA=capacity==3?(a==2?1:0):(capacity==4 && a>=2?1:0);
            int layerB=capacity==3?(b==2?1:0):(capacity==4 && b>=2?1:0);
            if(layerA!=layerB) return layerA<layerB;
            auto pa=CargoPosition(id,a),pb=CargoPosition(id,b);
            return pa.y!=pb.y?pa.y<pb.y:a<b;
        });
        return order;
    }
    std::vector<int> RingGameView::MovingCarOrder() const {
        std::vector<int> order;
        for(int id=0;id<static_cast<int>(v_model->cars().size());++id) {
            auto state=v_model->cars()[id].state();
            if(state!=CarState::Parked && state!=CarState::ExitingParking && state!=CarState::Exited) order.push_back(id);
        }
        std::sort(order.begin(),order.end(),[&](int a,int b) {
            auto ya=std::llround(CarPose(a).position.y*1e6),yb=std::llround(CarPose(b).position.y*1e6);
            return ya!=yb?ya<yb:a<b;
        });
        return order;
    }
    std::vector<int> RingGameView::ParkedCarOrder() const {
        std::vector<int> order;
        for(int id=0;id<static_cast<int>(v_model->cars().size());++id)
            if(v_model->cars()[id].state()==CarState::Parked || v_model->cars()[id].state()==CarState::ExitingParking) order.push_back(id);
        std::sort(order.begin(),order.end(),[&](int a,int b) {
            auto ya=std::llround(CarPose(a).position.y*1e6),yb=std::llround(CarPose(b).position.y*1e6);
            return ya!=yb?ya<yb:a<b;
        });
        return order;
    }
    Point2 RingGameView::FlightPosition(const FlyingPick& pick,int index,double progress) const {
        auto start=v_level.geometry.FruitPosition(pick.fruits[index].cellId);
        auto target=pick.carId>=0?CargoPosition(pick.carId,pick.firstSlot+index):Point2{pick.carId==-1?180.0:450.0,1520};
        return Bezier(start,{start.x,start.y-90},{target.x,target.y-100},target,Smooth(progress));
    }
    double RingGameView::FlightSize(const FlyingPick& pick,int index,double progress) const {
        double t=Smooth(progress),target=pick.carId>=0?CargoFruitSize(pick.carId):14;
        return (v_level.geometry.sizes[pick.fruits[index].cellId/16]*(1-t)+target*t)*(1+.16*std::sin(3.141592653589793*t));
    }
    void RingGameView::LandCargo(int id,int slot) {
        if(v_audioHandler) v_audioHandler(AudioCue::Land);
        auto p=CargoPosition(id,slot);
        v_carBounceFrom[id]=CarBounce(id);v_carBounce[id]=0;v_slotPop[id][slot]=0;
        for(int i=0;i<6;++i) {
            double a=i*6.28318530718/6;
            auto color=i%2?BodyColor(v_model->cars()[id].color()) : ::Color{255,218,105,255};
            v_particles.push_back({p,{std::cos(a)*36,std::sin(a)*30-32},0,.30+.02*(i%3),color});
        }
    }
    bool RingGameView::SwapCandidate(int id) const {
        if(v_model->cars()[id].state()!=CarState::Parked) return false;
        if(v_swapCar>=0) return id==v_swapCar || !v_model->PropTargets(PropType::CarSwap,{v_swapCar,id}).empty();
        for(int other=0;other<static_cast<int>(v_model->cars().size());++other)
            if(!v_model->PropTargets(PropType::CarSwap,{id,other}).empty()) return true;
        return false;
    }
    float RingGameView::BlockerFlash(int id) const {
        return id<static_cast<int>(v_blockerFlash.size()) && v_blockerFlash[id]<.38?F(.7*(1-v_blockerFlash[id]/.38)):0;
    }
    void RingGameView::DrawCar(int id) const {
        const auto& car=v_model->cars()[id];
        if(car.state()==CarState::Exited) return;
        auto pose=CarPose(id); auto bounds=CarBounds(id);
        bool free=car.state()==CarState::Parked && v_model->parking().CanExit(id);
        bool ready=car.state()==CarState::Waiting && v_model->canResume(id);
        if(ready) {
            auto bay=WaitingBounds(SlotIndex(id));double pulse=GuidancePulse();
            DrawRectangleRoundedLinesEx(bay,.3f,12,F(2+1.2*pulse),Fade(::Color{115,164,54,255},F(.55+.4*pulse)));
            float ax=bay.x+bay.width-9,ay=bay.y+9-F(2*pulse);
            DrawLineEx({ax,ay+7},{ax,ay},2,{103,145,45,230});
            DrawLineEx({ax-3,ay+3},{ax,ay},2,{103,145,45,230});DrawLineEx({ax+3,ay+3},{ax,ay},2,{103,145,45,230});
        }
        if(free) {
            DrawRectangleRounded({bounds.x-1,bounds.y-1,bounds.width+2,bounds.height+2},.25f,12,{255,247,210,205});
            DrawRectangleRoundedLinesEx(bounds,.25f,12,1.5f,{216,183,102,210});
        }
        if(!v_target && !v_rules && !v_paused && !v_result && (free || ready) && HitCar(v_hover)==id)
            DrawRectangleRoundedLinesEx({bounds.x-2,bounds.y-2,bounds.width+4,bounds.height+4},.22f,12,2.5f,{239,190,78,245});
        if(BlockerFlash(id)>0)
            DrawRectangleRoundedLinesEx({bounds.x-2,bounds.y-2,bounds.width+4,bounds.height+4},.22f,12,2.5f,Fade(::Color{211,109,76,255},BlockerFlash(id)));
        if(v_target==PropType::CarSwap && SwapCandidate(id)) {
            DrawRectangleRoundedLinesEx({bounds.x-3,bounds.y-3,bounds.width+6,bounds.height+6},0.2f,10,
                id==v_swapCar?5.0f:2.0f,id==v_swapCar?::Color{255,237,128,255}: ::Color{112,191,214,190});
            if(id!=v_swapCar && HitCar(v_hover)==id)
                DrawRectangleRoundedLinesEx({bounds.x-4,bounds.y-4,bounds.width+8,bounds.height+8},.2f,10,3.5f,{244,203,99,255});
        }
        constexpr int headings[]{7,6,4,2,0,1,3,5};
        double a=std::fmod(pose.angle+6.28318530718,6.28318530718);
        int octant=static_cast<int>(std::floor(a/0.785398163397+0.5))%8;
        int base=car.Save().size==CarSize::Small?16:car.Save().size==CarSize::Large?8:0;
        double residual=std::atan2(std::sin(pose.angle-octant*0.785398163397),std::cos(pose.angle-octant*0.785398163397));
        CarSprite(TextFormat("textures/car_%02i.png",base+headings[octant]),bounds,BodyColor(car.color()),F(residual*180/3.14159265359));
        if(car.state()==CarState::Parked || car.state()==CarState::ExitingParking) {
            DrawCircleV(V({pose.position.x,pose.position.y+13}),12,{255,249,221,235});
            const char* capacity=TextFormat("%i",car.Save().capacity);
            Text(capacity,CenteredX(capacity,17,true,F(pose.position.x)),F(pose.position.y+5),17,Ink,true);
        } else {
            //托盘随车顶朝向投影，直立果塔保留横向开口，八向行驶均能看清底层两颗。
            Vector2 tray[4];constexpr Point2 corners[]{{-24,-11},{24,-11},{24,11},{-24,11}};
            for(int i=0;i<4;++i) {
                double c=std::cos(pose.angle),s=std::sin(pose.angle);
                tray[i]=V({pose.position.x+c*corners[i].x-s*corners[i].y,pose.position.y-4+.55*(s*corners[i].x+c*corners[i].y)});
            }
            DrawTriangle(tray[0],tray[2],tray[1],{61,43,25,155});DrawTriangle(tray[0],tray[3],tray[2],{61,43,25,155});
            DrawLineEx(tray[2],tray[3],3.5f,{44,30,18,155});
            int loaded=DisplayedLoad(id);
            for(int slot:CargoOrder(id,loaded)) {
                auto p=CargoPosition(id,slot);double pop=SlotScale(id,slot),size=CargoFruitSize(id)*pop;
                DrawEllipse(static_cast<int>(p.x+1),static_cast<int>(p.y+3),F(size*.48),F(size*.32),{52,35,21,125});
                DrawFruit(car.color(),p,size,1,1+(pop-1)*.35);
            }
            DrawRectangleRounded({F(pose.position.x-22),F(pose.position.y+11),44,20},.5f,8,{52,42,30,185});
            const char* load=TextFormat("%i/%i",loaded,car.Save().capacity);
            Text(load,CenteredX(load,14,true,F(pose.position.x)),F(pose.position.y+13),14,WhiteColor,true);
        }
    }
    const Fruit* RingGameView::FindFruit(int id) const {
        for(const auto& fruit:v_model->board().fruits()) if(fruit.id==id) return &fruit;
        return nullptr;
    }
    CanvasPoint RingGameView::mousePoint() const {
        auto viewport=CanvasViewport::Fit(GetScreenWidth(),GetScreenHeight()); auto p=GetMousePosition();
        return viewport.FromScreen(p.x,p.y);
    }
    int RingGameView::HitCar(CanvasPoint p) const {
        if(!v_model) return -1;
        for(int id=static_cast<int>(v_model->cars().size())-1;id>=0;--id) {
            auto state=v_model->cars()[id].state();
            if(state==CarState::Parked) {
                //车图缩小后仍可点击完整原车位，不能把边缘点选变得更苛刻。
                const auto& parked=static_cast<const ParkingLot&>(v_model->parking()).positions()[id];
                auto center=v_level.geometry.ParkingCenter(parked);
                double w=parked.width*v_level.geometry.cellSize,h=parked.height*v_level.geometry.cellSize;
                if(Inside(p,{F(center.x-w/2),F(center.y-h/2),F(w),F(h)})) return id;
            } else if(state==CarState::Waiting && Inside(p,WaitingBounds(SlotIndex(id)))) return id;
        }
        return -1;
    }
    int RingGameView::HitFruit(CanvasPoint p) const {
        if(!p.inside || !v_model) return -1;
        auto drawn=FruitDrawList();
        for(auto it=drawn.rbegin();it!=drawn.rend();++it) {
            const auto& fruit=*it->fruit;
            bool animating=std::any_of(v_refills.begin(),v_refills.end(),[&](const FallingRefill& refill) {
                return std::any_of(refill.batch.moves.begin(),refill.batch.moves.end(),[&](const RefillMove& move) {return move.fruitId==fruit.id;});
            });
            if(animating || v_model->board().IsCellLocked(fruit.cellId)) continue;
            if(CheckCollisionPointCircle({p.x,p.y},V(it->position),F(v_level.geometry.sizes[fruit.cellId/16]*0.45))) return fruit.id;
        }
        return -1;
    }
    int RingGameView::HitProp(CanvasPoint p) const {
        for(int i=0;i<3;++i) if(Inside(p,PropBounds(i))) return i;
        return -1;
    }
    Rectangle RingGameView::PropBounds(int index) const {
        return {75.0f+index*270,v_target==static_cast<PropType>(index)?1477.0f:1480.0f,210,95};
    }
    bool RingGameView::HitRules(CanvasPoint point) const {
        return point.inside && CheckCollisionPointCircle({point.x,point.y},V(RulesButtonCenter),RulesButtonRadius);
    }
    bool RingGameView::HitAudio(CanvasPoint point) const {
        return point.inside && CheckCollisionPointCircle({point.x,point.y},V(AudioButtonCenter),AudioButtonRadius);
    }
    bool RingGameView::HitPauseButton(CanvasPoint point) const {
        return point.inside && CheckCollisionPointCircle({point.x,point.y},V(PauseButtonCenter),PauseButtonRadius);
    }
    bool RingGameView::HitPause(CanvasPoint point) const { return Inside(point,PauseResumeRect); }
    bool RingGameView::HitPauseRestart(CanvasPoint point) const { return Inside(point,PauseRestartRect); }
    bool RingGameView::HitPauseNextRound(CanvasPoint point) const { return Inside(point,PauseNextRoundRect); }
    bool RingGameView::HitPauseExit(CanvasPoint point) const { return Inside(point,PauseExitRect); }
    bool RingGameView::HitRulesClose(CanvasPoint point) const {
        return point.inside && CheckCollisionPointCircle({point.x,point.y},V(RulesCloseCenter),RulesCloseRadius);
    }
    bool RingGameView::CloseRules(CanvasPoint point) const {
        return !Inside(point,RulesCard) || HitRulesClose(point);
    }
    std::vector<int> RingGameView::PreviewTargets() const {
        if(!v_target || *v_target==PropType::CarSwap) return {};
        int id=HitFruit(v_hover);const auto* fruit=FindFruit(id);
        if(!fruit || (*v_target==PropType::Ufo && fruit->cellId>=16)) return {};
        return v_model->PropTargets(*v_target,*v_target==PropType::Ufo?std::vector<int>{static_cast<int>(fruit->color),id}:std::vector<int>{id});
    }
    bool RingGameView::HitExpand(CanvasPoint p) const {
        auto origin=v_level.geometry.CounterPosition(474,538);double scale=v_level.geometry.CounterScale();
        return Inside(p,{F(origin.x),F(origin.y),F(40*scale),F(48*scale)});
    }
    double RingGameView::FruitSquash(int id) const {
        for(const auto& refill:v_refills) for(const auto& move:refill.batch.moves) if(move.fruitId==id) {
            double t=std::clamp(refill.elapsed/refill.waveDuration-(move.wave-1),0.0,1.0);
            return 1-.09*std::sin(6.28318530718*t)*std::sin(3.14159265359*t);
        }
        auto jelly=v_fruitJelly.find(id);if(jelly==v_fruitJelly.end()) return 1;
        double t=jelly->second;
        return 1+.14*std::exp(-8.8*t)*std::sin(24*t)*(1-Smooth((t-.24)/.10));
    }
    std::vector<RingGameView::FruitDraw> RingGameView::FruitDrawList() const {
        const auto& geometry=v_level.geometry;
        std::vector<FruitDraw> fruits;
        std::set<int> animated;
        for(const auto& refill:v_refills) for(const auto& move:refill.batch.moves) animated.insert(move.fruitId);
        for(int ring=3;ring>=0;--ring) for(const auto& fruit:v_model->board().fruits()) {
            if(fruit.cellId/16!=ring || animated.count(fruit.id)) continue;
            fruits.push_back({&fruit,geometry.FruitPosition(fruit.cellId),geometry.sizes[ring],static_cast<double>(ring)});
        }
        //一颗果蔬可能跨多波移动，按当前波次查它的位置，静态最终格位不能抢先显示
        for(const auto& refill:v_refills) {
            double progress=refill.elapsed/refill.waveDuration;
            int wave=static_cast<int>(progress)+1;
            double t=progress-std::floor(progress);
            //起落两端的速度与加速度都归零，逐波交接不生硬急停，也不越过目标格。
            t=t+.15*t*(1-t);t=t*t*t*(t*(t*6-15)+10);
            std::set<int> drawn;
            for(const auto& initial:refill.batch.moves) {
                if(!drawn.insert(initial.fruitId).second) continue;
                const Fruit* fruit=FindFruit(initial.fruitId); if(!fruit) continue;
                Point2 p=geometry.FruitPosition(initial.fromCell);
                double size=geometry.sizes[initial.fromCell/16],depth=initial.fromCell/16;
                for(const auto& move:refill.batch.moves) if(move.fruitId==initial.fruitId) {
                    if(move.wave<wave) {
                        p=geometry.FruitPosition(move.toCell);size=geometry.sizes[move.toCell/16];depth=move.toCell/16;
                    } else if(move.wave==wave) {
                        p=geometry.RefillPosition(move.fromCell,move.toCell,t);
                        size=geometry.sizes[move.fromCell/16]*(1-t)+geometry.sizes[move.toCell/16]*t;
                        depth=(move.fromCell/16)*(1-t)+(move.toCell/16)*t;
                    }
                }
                fruits.push_back({fruit,p,size,depth});
            }
        }
        //真正的2.5D画家顺序：下方压上方，左右对称。微像素量化只稳定浮点同Y/同深度，
        //不是把层级改成格号；静态与补位共用此序，波次结束也不会重新换一套遮挡。
        std::sort(fruits.begin(),fruits.end(),[](const auto& a,const auto& b) {
            auto ya=std::llround(a.position.y*1e6),yb=std::llround(b.position.y*1e6);
            if(ya!=yb) return ya<yb;
            auto da=std::llround(a.depth*1e6),db=std::llround(b.depth*1e6);
            return da!=db?da>db:a.fruit->id<b.fruit->id;
        });
        return fruits;
    }
    void RingGameView::DrawScene() {
        const auto& geometry=v_level.geometry;
        auto preview=PreviewTargets();
        ClearBackground({235,223,190,255});
        DrawRectangleGradientV(0,0,CanvasWidth,CanvasHeight,{242,231,203,255},{222,208,169,255});
        //现有官方道路PNG直接铺设；只有资源包缺失的连接口与路沿按参考色补绘
        //低对比椭圆果阵投影床先落地（无缝三角带沿radialAspectY轮廓绘制，避免空槽留下重影圆瓣），道路仍覆盖其内沿。
        constexpr double pi=3.14159265358979323846;
        double endRad=geometry.endAngles[0]*pi/180.0;
        double inner=geometry.radii[0]-geometry.sizes[0]*0.42;
        double outer=geometry.radii[3]+geometry.sizes[3]*0.48;
        constexpr int segs=96;
        for(int layer=0;layer<4;++layer) {
            double feather=5.0*(4-layer);
            std::vector<Vector2> strip; strip.reserve((segs+1)*2);
            for(int i=0;i<=segs;++i) {
                double a=pi-endRad+i*(pi+2.0*endRad)/segs;
                double c=std::cos(a),s=std::sin(a)*geometry.radialAspectY;
                strip.push_back(V({geometry.center.x+2+c*(outer+feather),geometry.center.y+5+s*(outer+feather)}));
                strip.push_back(V({geometry.center.x+2+c*(inner-feather),geometry.center.y+5+s*(inner-feather)}));
            }
            DrawTriangleStrip(strip.data(),static_cast<int>(strip.size()),
                {139,108,68,static_cast<unsigned char>(2+layer)});
        }
        auto origin=geometry.RoadDrawOrigin();
        Sprite(v_assets.roadName(),{F(origin.x),F(origin.y),F(geometry.roadRenderWidth),F(658*geometry.RoadScale())});
        DistancePath merge;geometry.AppendMergeTail(merge);
        DrawLineEx({840,F(geometry.parkingY)},V(merge.points.front()),F(geometry.RoadStroke()),RoadColor);
        DrawCircleV({840,F(geometry.parkingY)},F(geometry.RoadStroke()/2),RoadColor); //上半在原竖线内部，仅为下端增加圆帽。
        for(std::size_t i=1;i<merge.points.size();++i) {
            DrawLineEx(V(merge.points[i-1]),V(merge.points[i]),F(geometry.RoadStroke()),RoadColor);
            DrawCircleV(V(merge.points[i]),F(geometry.RoadStroke()/2),RoadColor);
        }
        for(const auto& ripple:v_ripples) {
            double t=ripple.elapsed/.22,radius=ripple.size*(.25+.20*t);
            DrawRing(V(ripple.position),F(radius),F(radius+1.8*(1-t)),0,360,32,Fade(::Color{255,236,155,255},F(.45*(1-t))));
        }
        for(const auto& drawn:FruitDrawList()) {
            const auto& fruit=*drawn.fruit;auto point=drawn.position;int ring=fruit.cellId/16;
            double squash=FruitSquash(fruit.id),shadowScale=1+(squash-1)*.65;
            point.y+=(1-1/squash)*drawn.size*.18; //仅渲染锚底微沉；逻辑射线、命中与端点保持不动。
            //接触投影随地面果/补位果移动；飞果在后面的独立通道绘制，不携带地面阴影。
            auto shadow=Point2{point.x+0.03*drawn.size,point.y+0.08*drawn.size};
            DrawEllipse(static_cast<int>(shadow.x),static_cast<int>(shadow.y),F(drawn.size*0.52*shadowScale),F(drawn.size*0.58),{96,68,36,30});
            DrawEllipse(static_cast<int>(shadow.x),static_cast<int>(shadow.y),F(drawn.size*0.45*shadowScale),F(drawn.size*0.51),{78,52,26,38});
            DrawFruit(fruit.color,point,drawn.size,1,squash,v_target==PropType::Ufo && ring>0?.82f:1.0f);
            if(std::find(preview.begin(),preview.end(),fruit.id)!=preview.end()) {
                auto color=v_target==PropType::Claw?::Color{211,133,67,235}: ::Color{255,224,119,245};
                DrawRing(V(point),F(drawn.size*.46),F(drawn.size*.46+2.5),0,360,40,color);
                if(v_target==PropType::Ufo && HitFruit(v_hover)==fruit.id)
                    DrawRing(V(point),F(drawn.size*.53),F(drawn.size*.53+3),0,360,48,{255,249,218,235});
                if(v_target==PropType::Claw) {
                    float r=F(drawn.size*.54);
                    DrawLineEx({F(point.x-r),F(point.y)},{F(point.x-r+7),F(point.y)},2,color);
                    DrawLineEx({F(point.x+r-7),F(point.y)},{F(point.x+r),F(point.y)},2,color);
                }
            }
        }
        //路沿提前收口，给左右道路口留出车身宽度；右侧不能横挡Merge Gate引道
        const Vector2 walls[][2]{{V(geometry.leftCurb[0]),V(geometry.leftCurb[1])},
                                 {V(geometry.rightCurb[0]),V(geometry.rightCurb[1])}};
        for(const auto& wall:walls) {
            auto beam=[&](Vector2 offset,float width,::Color color) {
                Vector2 a{wall[0].x+offset.x,wall[0].y+offset.y},b{wall[1].x+offset.x,wall[1].y+offset.y};
                DrawLineEx(a,b,width,color);DrawCircleV(a,width/2,color);DrawCircleV(b,width/2,color);
            };
            beam({2,17},27,{90,66,36,75});beam({1,13},23,{74,52,26,135});
            beam({0,9},21,{165,138,92,255});beam({0,0},21,{233,210,158,255});
            beam({0,-4},7,{248,234,194,145});
        }
        //蓝色计数牌只读已预约名额；发车前严格0/5，满载车实际驶出才减一
        int occupied=0; for(auto id:v_model->slots()) if(id) ++occupied;
        float counterScale=F(geometry.CounterScale());
        auto counterRect=[&](Rectangle r) { auto p=geometry.CounterPosition(r.x,r.y);return Rectangle{F(p.x),F(p.y),r.width*counterScale,r.height*counterScale}; };
        auto shadow=geometry.CounterPosition(451,630);
        DrawEllipse(static_cast<int>(shadow.x),static_cast<int>(shadow.y),90*counterScale,17*counterScale,{141,132,101,45});
        DrawRectangleRounded(counterRect({376,608,13,31}),0.25f,8,{76,86,163,255});
        DrawRectangleRounded(counterRect({510,608,13,31}),0.25f,8,{76,86,163,255});
        DrawRectangleRounded(counterRect({360,520,180,100}),0.28f,14,{201,192,157,255});
        DrawRectangleRounded(counterRect({365,516,170,95}),0.26f,14,{254,244,204,255});
        DrawRectangleRounded(counterRect({373,525,154,77}),0.18f,12,{105,105,219,255});
        DrawRectangleRounded(counterRect({381,534,138,58}),0.12f,12,{57,66,132,255});
        auto label=geometry.CounterPosition(389,543);
        Text(TextFormat("%i/%i",occupied,static_cast<int>(v_model->slots().size())),F(label.x),F(label.y),43*counterScale,WhiteColor,true);
        bool canExpand=v_model->CanExpandSlot();
        DrawRectangleRounded(counterRect({474,538,40,48}),0.18f,8,canExpand?::Color{75,179,50,255}: ::Color{137,143,127,255});
        DrawRectangleRounded(counterRect({478,540,35,40}),0.18f,8,canExpand?::Color{115,209,78,255}: ::Color{171,177,159,255});
        DrawRectangleRounded(counterRect({491,546,7,29}),0.25f,8,Fade(WhiteColor,canExpand?1.0f:.55f));
        DrawRectangleRounded(counterRect({481,557,29,7}),0.25f,8,Fade(WhiteColor,canExpand?1.0f:.55f));
        if(canExpand && occupied==5 && v_model->slots().size()==5)
            DrawRectangleRounded(counterRect({474,538,40,48}),.18f,8,Fade(WhiteColor,F(.06+.14*GuidancePulse())));
        if(canExpand && !v_target && !v_rules && !v_paused && !v_result && HitExpand(v_hover))
            DrawRectangleRoundedLinesEx(counterRect({474,538,40,48}),.18f,8,2,{255,227,138,255});
        for(int slot=0;slot<static_cast<int>(v_model->slots().size());++slot) {
            float fade=slot>=v_waitingPrevious?F(Smooth(v_waitingElapsed/.25)):1;
            auto holder=v_model->slots()[slot];
            if(holder && v_model->cars()[*holder].state()==CarState::Waiting && v_model->canResume(*holder))
                DrawRectangleRounded(WaitingBounds(slot),.3f,12,{231,245,160,240}); //地面底板先于所有车辆，不能盖住进出车。
            DrawRectangleRoundedLinesEx(WaitingBounds(slot),0.15f,8,2,Fade(::Color{198,180,141,180},fade));
        }
        //停车网格的坐标与ParkingLot完全一致，不能另外摆一套只好看的车位
        double x=geometry.parkingX,y=geometry.parkingY,w=geometry.columns*geometry.cellSize,h=geometry.rows*geometry.cellSize;
        DrawRectangleRounded({F(x-12),F(y-7),F(w+24),F(h+18)},0.04f,12,{178,154,113,255});
        DrawRectangleRounded({F(x-8),F(y-12),F(w+16),F(h+18)},0.04f,12,{233,219,185,255});
        for(int col=0;col<=geometry.columns;++col) DrawLineEx(V({x+col*geometry.cellSize,y}),V({x+col*geometry.cellSize,y+h}),1,{213,195,156,45});
        for(int row=0;row<=geometry.rows;++row) DrawLineEx(V({x,y+row*geometry.cellSize}),V({x+w,y+row*geometry.cellSize}),1,{213,195,156,45});
        for(int id:ParkedCarOrder()) DrawCar(id);
        for(int id:MovingCarOrder()) DrawCar(id);
        DrawProps();
        //果蔬飞向运动中的车辆挂点，结束前车顶格子仍显示上一次落地的数量
        for(const auto& pick:v_picks) {
            double t=std::clamp(pick.elapsed/v_level.config.pickDuration,0.0,1.0);
            for(std::size_t i=0;i<pick.fruits.size();++i) {
                const auto& fruit=pick.fruits[i];auto p=FlightPosition(pick,static_cast<int>(i),t);
                double size=FlightSize(pick,static_cast<int>(i),t);
                float glow=F(std::sin(3.141592653589793*t));
                DrawCircleV(V(p),F(size*.66),Fade(::Color{255,227,133,255},glow*.11f));
                for(int tail=4;tail>=1;--tail) {
                    auto point=FlightPosition(pick,static_cast<int>(i),std::max(0.0,t-.035*tail));
                    DrawCircleV(V(point),F(3.6-.55*tail),Fade(::Color{255,222,120,255},glow*(.34f-.055f*tail)));
                }
                DrawFruit(fruit.color,p,size);
            }
        }
        for(const auto& spark:v_particles) {
            float fade=F(1-spark.elapsed/spark.life),radius=4.5f*fade;
            auto color=Fade(spark.color,fade);auto p=V(spark.position);
            DrawCircleV(p,radius*1.7f,Fade(color,.16f));
            DrawLineEx({p.x-radius,p.y},{p.x+radius,p.y},1.7f,color);
            DrawLineEx({p.x,p.y-radius},{p.x,p.y+radius},1.7f,color);
            DrawCircleV(p,1.2f*fade,Fade(::Color{255,248,207,255},fade));
        }
        DrawRectangleRounded({ProgressPill.x,ProgressPill.y+4,ProgressPill.width,ProgressPill.height},.55f,12,{174,150,109,75});
        DrawRectangleRounded(ProgressPill,.55f,12,{249,238,208,255});
        DrawRectangleRoundedLinesEx({ProgressPill.x+3,ProgressPill.y+3,ProgressPill.width-6,ProgressPill.height-6},.55f,12,1.2f,{220,199,157,190});
        const char* progress=TextFormat("%i / 64",64-v_model->board().RemainingTargets());
        Text(progress,CenteredX(progress,24,true,ProgressPill.x+ProgressPill.width/2),ProgressPill.y+9,24,Ink,true);
        CenteredText("P  PAUSE    R  RETRY    N  NEW    H  RULES    M  MUTE",1460,17,Muted,true);
        if(v_messageTime>0) {
            float messageWidth=MeasureTextEx(v_assets.chineseFont(),v_message.c_str(),18,1).x+28;
            DrawRectangleRounded({(CanvasWidth-messageWidth)/2,914,messageWidth,28},.5f,10,{251,242,218,245});
            Text(v_message.c_str(),(CanvasWidth-messageWidth)/2+14,919,18,Ink);
        }
        if(v_target) {
            const char* prompt=*v_target==PropType::Ufo?u8"飞碟：点内圈果，向两侧收最多6颗，再点道具取消":
                *v_target==PropType::Claw?u8"机械爪：点未锁定水果，再点道具取消":u8"置换：依次选两辆停车车辆，再点道具取消";
            Text(prompt,(CanvasWidth-MeasureTextEx(v_assets.chineseFont(),prompt,19,1).x)/2,887,19,Ink);
        }
        else if(v_paused && !v_result && !v_rules) {
            DrawRectangle(0,0,CanvasWidth,CanvasHeight,{58,49,35,70});
            Button(PauseCard);
            CenteredText(u8"游戏暂停",PauseCard.y+58,30,Ink);
            CenteredText(u8"按 P / Esc 或再点暂停继续",PauseCard.y+99,18,Muted);
            auto drawPauseOption=[&](Rectangle rect,bool hovered,const char* label,::Color ink) {
                Button(rect);
                if(hovered) DrawRectangleRoundedLinesEx(rect,.22f,12,2.5f,{232,185,77,245});
                float height=MeasureTextEx(v_assets.chineseFont(),label,24,1).y;
                CenteredText(label,rect.y+(rect.height-height)/2,24,ink);
            };
            drawPauseOption(PauseResumeRect,HitPause(v_hover),u8"继续游戏",Ink);
            drawPauseOption(PauseRestartRect,HitPauseRestart(v_hover),u8"重试本局",Ink);
            drawPauseOption(PauseNextRoundRect,HitPauseNextRound(v_hover),u8"更换新局",Ink);
            drawPauseOption(PauseExitRect,HitPauseExit(v_hover),u8"退出游戏",::Color{156,86,63,255});
        }
        //放在暂停遮罩之后便于再点恢复，仍留在终局与规则卡片之下。
        DrawCircleV(V({PauseButtonCenter.x,PauseButtonCenter.y+4}),PauseButtonRadius+1,{174,150,109,95});
        DrawCircleV(V(PauseButtonCenter),PauseButtonRadius,{249,238,208,255});
        DrawRing(V(PauseButtonCenter),PauseButtonRadius-4,PauseButtonRadius-2,0,360,48,{220,199,157,190});
        if(!v_result && !v_rules && (HitPauseButton(v_hover) || (v_paused && !v_target)))
            DrawRing(V(PauseButtonCenter),PauseButtonRadius,PauseButtonRadius+2,0,360,48,{232,185,77,245});
        float px=F(PauseButtonCenter.x),py=F(PauseButtonCenter.y);
        DrawRectangleRounded({px-9,py-11,6,22},.4f,6,Ink);
        DrawRectangleRounded({px+3,py-11,6,22},.4f,6,Ink);
        if(v_result) {
            DrawRectangle(0,0,CanvasWidth,CanvasHeight,{58,49,35,95});
            Button({185,650,530,280});
            CenteredText(*v_result==GameResult::Win?"LEVEL CLEAR":"TRY AGAIN",687,43,Ink,true);
            CenteredText(*v_result==GameResult::Win?u8"果蔬已全部收集":u8"无可用发车、续跑或道具目标",762,23,Ink);
            if(*v_result==GameResult::Lose)
                CenteredText(TextFormat(u8"候车位 %i/%i · 剩余扩位 %i",occupied,static_cast<int>(v_model->slots().size()),v_model->slotExpandUses()),800,19,Muted);
            const char* prompt=*v_result==GameResult::Win?u8"点击任意处开启随机新局":u8"点击任意处重试本局，N换新盘";
            CenteredText(prompt,844,21,Ink);
        }
        if(v_rules) DrawRules();
        DrawCircleV(V({RulesButtonCenter.x,RulesButtonCenter.y+4}),RulesButtonRadius+1,{174,150,109,95});
        DrawCircleV(V(RulesButtonCenter),RulesButtonRadius,{249,238,208,255});
        DrawRing(V(RulesButtonCenter),RulesButtonRadius-4,RulesButtonRadius-2,0,360,48,{220,199,157,190});
        if(HitRules(v_hover)) DrawRing(V(RulesButtonCenter),RulesButtonRadius,RulesButtonRadius+2,0,360,48,{232,185,77,245});
        float questionWidth=MeasureTextEx(v_assets.artFont(),"?",32,.5f).x;
        Text("?",F(RulesButtonCenter.x-questionWidth/2),F(RulesButtonCenter.y-19),32,Ink,true);
        //放在弹层之后，规则、暂停和结算时仍能清楚看到并点击全局音频开关。
        DrawCircleV(V({AudioButtonCenter.x,AudioButtonCenter.y+4}),AudioButtonRadius+1,{174,150,109,95});
        DrawCircleV(V(AudioButtonCenter),AudioButtonRadius,{249,238,208,255});
        DrawRing(V(AudioButtonCenter),AudioButtonRadius-4,AudioButtonRadius-2,0,360,48,{220,199,157,190});
        if(HitAudio(v_hover)) DrawRing(V(AudioButtonCenter),AudioButtonRadius,AudioButtonRadius+2,0,360,48,{232,185,77,245});
        float ax=F(AudioButtonCenter.x),ay=F(AudioButtonCenter.y);
        DrawRectangleRounded({ax-13,ay-5,7,10},.2f,6,{124,96,51,255});
        DrawTriangle({ax-7,ay-5},{ax-7,ay+5},{ax+2,ay+12},{177,138,69,255});
        DrawTriangle({ax-7,ay-5},{ax+2,ay+12},{ax+2,ay-12},{177,138,69,255});
        if(v_audioAvailable && !v_muted) {
            DrawRing({ax+1,ay},8,10,-55,55,20,{124,96,51,255});
            DrawRing({ax+1,ay},14,16,-55,55,24,{177,138,69,255});
        } else DrawLineEx({ax-16,ay+15},{ax+17,ay-15},3,{159,101,71,255});
    }
    void RingGameView::DrawRules() const {
        DrawRectangle(0,0,CanvasWidth,CanvasHeight,{58,49,35,100});
        Button(RulesCard);
        CenteredText(u8"环形农场 · 规则",369,30,Ink);
        DrawCircleV(V(RulesCloseCenter),RulesCloseRadius,{235,218,179,255});
        DrawRing(V(RulesCloseCenter),RulesCloseRadius-1,RulesCloseRadius+1,0,360,40,
            HitRulesClose(v_hover)?::Color{230,177,69,255}: ::Color{213,188,144,180});
        const char* close=u8"×";float closeWidth=MeasureTextEx(v_assets.chineseFont(),close,25,1).x;
        Text(close,F(RulesCloseCenter.x-closeWidth/2),F(RulesCloseCenter.y-16),25,Ink);
        float y=426;
        for(int section=0;section<3;++section) {
            Text(RuleTitles[section],139,y,26,{124,96,51,255});y+=42;
            for(const char* line:RuleLines[section]) if(line) {Text(line,139,y,23,Ink);y+=34;}
            if(section<2) DrawLineEx({139,y+10},{761,y+10},1,{185,156,108,55});
            y+=20;
        }
        CenteredText(u8"H / F1 / Esc 或点击卡片外关闭",1040,19,Muted);
    }
    void RingGameView::DrawProps() const {
        constexpr const char* icons[]{"props/ufo.png","props/claw.png","props/car_swap.png"};
        for(int i=0;i<3;++i) {
            int uses=v_model->propUses(static_cast<PropType>(i));
            bool active=uses>0 && !v_result;
            auto bounds=PropBounds(i);Button(bounds,active);
            bool selected=v_target==static_cast<PropType>(i);
            if(selected || ((!v_paused || v_target) && !v_rules && active && HitProp(v_hover)==i && v_model->HasValidPropTarget(static_cast<PropType>(i))))
                DrawRectangleRoundedLinesEx(bounds,.22f,12,selected?3.5f:2.0f,{229,177,65,255});
            //PNG保留重绘的渐变和金属细节；SVG与来源说明随项目一起交付
            Sprite(icons[i],{bounds.x+33,bounds.y+4,130,86},uses>0?1.0f:0.38f);
            DrawCircle(258+i*270,static_cast<int>(bounds.y+21),14,{255,247,222,245});
            Text(TextFormat("%i",uses),252.0f+i*270,bounds.y+10,22,Ink,true);
            if(v_target && !selected) DrawRectangleRounded(bounds,.22f,12,{114,103,77,35});
        }
        Text(u8"飞碟",158,1582,18,Ink);Text(u8"机械爪",418,1582,18,Ink);Text(u8"车辆置换",682,1582,18,Ink);
    }
    void RingGameView::Draw() {
        if(!v_model) return;
        BeginTextureMode(v_canvas);DrawScene();EndTextureMode();
        auto viewport=CanvasViewport::Fit(GetScreenWidth(),GetScreenHeight());
        BeginDrawing();ClearBackground({74,65,50,255});
        DrawTexturePro(v_canvas.texture,{0,0,F(CanvasWidth),-F(CanvasHeight)},
            {viewport.x,viewport.y,viewport.width,viewport.height},{0,0},0,WhiteColor);
        EndDrawing();
    }
}
