#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <cstdio>
namespace wb::study {
struct Sample {
    uint64_t session=0;
    int64_t tick=0;
    uintptr_t owner=0;
    int engaged=0,wanted=0,count=0,first=0,reverse=0;
    bool manual=false;
    float engine=0,top=0,gas=0;
    int gear(int i) const {
        if(i<0||i>=count)return -2;
        return i==reverse?0:i>=first?i-first+1:-1;
    }
    bool valid()const{
        return count>=2&&count<=16&&first>=0&&first<count&&gear(engaged)!=-2&&
            std::isfinite(engine)&&engine>=0&&engine<5000&&std::isfinite(top)&&top>0&&top<5000;
    }
};
// Non-blocking single slot. Never allocate, write files or wait in the gearbox callback.
struct Slot {
    std::atomic<bool> enabled{false};
    std::atomic_flag busy=ATOMIC_FLAG_INIT;
    Sample last;
    void offer(const Sample& s){
        if(busy.test_and_set(std::memory_order_acquire))return;
        last=s;
        busy.clear(std::memory_order_release);
    }
    bool copy(Sample& s){
        if(busy.test_and_set(std::memory_order_acquire))return false;
        s=last;
        busy.clear(std::memory_order_release);
        return true;
    }
};
struct Timing {
    int target=-2,source=-2;
    double start=0,last=-1;
    uintptr_t owner=0;
    bool manual=false;
    double step(const Sample& s,double ms){
        if(owner!=s.owner||manual!=s.manual||ms-last>150||ms<last){
            target=-2;owner=s.owner;manual=s.manual;
        }
        last=ms;
        int a=s.gear(s.engaged),b=s.gear(s.wanted);
        if(a<0||b<0){target=-2;return -1;}
        if(a!=b){
            if(target!=b||source!=a){target=b;source=a;start=ms;}
            return -1;
        }
        const double result=a==target?ms-start:-1;
        target=-2;
        return result;
    }
};
struct Row {
    double ms=0,delay=-1;
    uint64_t model=0;
    Sample s;
    float speed=0,gas=0,brake=0,clutch=0,coupling=0,kg=0,pitch=0;
    bool tyre=false,air=false,stall=false,ratios=false,pedals=false,hasClutch=false;
    float road[4]{},spin[4]{},ratio[16]{};
};
inline std::string header(){
    std::string h="model,ms,control,speed_ms,rpm,top_rpm,engaged,wanted,request_to_engage_ms,game_throttle,pedal_gas,pedal_brake,clutch_pedal_pct,bridge_coupling,mass_kg,chassis_grade_pct,airborne,stalled,slots,first_slot,reverse_slot";
    for(int i=0;i<16;i++)h+=",ratio_slot"+std::to_string(i);
    for(int i=0;i<4;i++)h+=",road_raw"+std::to_string(i)+",spin_raw"+std::to_string(i);
    return h+"\r\n";
}
inline void append(std::string& out,const Row& r){
    const auto& s=r.s;
    char buf[144];
    std::snprintf(buf,sizeof buf,"0x%016llX,%.3f,%s,%.4f,%.2f,%.2f,%d,%d",
        static_cast<unsigned long long>(r.model),r.ms,s.manual?"manual":"stock",
        r.speed,s.engine*9.549296586,s.top*9.549296586,s.gear(s.engaged),s.gear(s.wanted));
    out+=buf;
    auto number=[&](double n,bool ok=true){
        out+=',';
        if(!ok||!std::isfinite(n))return;
        std::snprintf(buf,sizeof buf,"%.6f",n);out+=buf;
    };
    number(r.delay,r.delay>=0);number(s.gas);number(r.gas,r.pedals);number(r.brake,r.pedals);
    number(r.clutch,r.pedals&&r.hasClutch);number(r.coupling,s.manual&&r.pedals&&r.hasClutch);
    number(r.kg,r.kg>0);number(r.pitch);
    std::snprintf(buf,sizeof buf,",%d,%d,%d,%d,%d",int(r.air),int(r.stall),s.count,s.first,s.reverse);
    out+=buf;
    for(int i=0;i<16;i++)number(r.ratio[i],r.ratios&&i<s.count&&std::abs(r.ratio[i])<100);
    for(int i=0;i<4;i++){number(r.road[i],r.tyre);number(r.spin[i],r.tyre);}
    out+="\r\n";
}
}
