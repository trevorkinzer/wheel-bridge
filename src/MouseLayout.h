#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wb::layout {
struct Rect {
    float x=0,y=0,w=0,h=0;
    bool hit(float u,float v) const {return u>=x && u<x+w && v>=y && v<y+h;}
};
struct Place {double x=0,y=0,size=0;};
// The speedometer, then each telemetry block on its own (they can sit
// apart), then the old radio slot (kept for the box maths).
enum Panel {Dial,Inputs,GMeter,Drift,Tyres,Graph,Radar,Radio,kPanels};
constexpr int kTeleParts=6;   // Inputs..Radar
inline Rect box(int i,Place p,double ratio) {
    const float h=float(p.size*.01),w=float(h*ratio);
    return {float(p.x*.01)-(i==Dial?w*.5f:i==Radio?w:0),
            float(p.y*.01)-(i==Dial?h*.5f:0),w,h};
}
inline void fit(int i,Place& p,double ratio) {
    const double minimum=i==Dial?10.:6., maximum=i==Dial?70.:i==Radio?16.:40.;
    const double limit=i==Radio?std::floor(980./ratio)*.1:std::floor(98./ratio);
    p.size=std::clamp(p.size,minimum,std::max(minimum,std::min(maximum,limit)));
    const double w=p.size*ratio, h=p.size;
    const double left=i==Dial?w/2:i==Radio?w:0, top=i==Dial?h/2:0;
    p.x=std::clamp(p.x,left,std::max(left,100-w+left));
    p.y=std::clamp(p.y,top,100-h+top);
}
inline void snap(int i,Place& p,double ratio){
    // Match the INI precision and round inward at the display edges.
    fit(i,p,ratio);
    const double w=p.size*ratio,h=p.size;
    const double left=i==Dial?w/2:i==Radio?w:0,top=i==Dial?h/2:0;
    const double k=i==Dial?1.:10.;
    auto snapValue=[k](double v,double lo,double hi){
        double a=std::ceil(lo*k),b=std::floor(hi*k);
        return std::clamp(std::round(v*k),a,std::max(a,b))/k;
    };
    p.x=snapValue(p.x,left,100-w+left);
    p.y=snapValue(p.y,top,100-h+top);
}
// Telemetry blocks joined in one strip: block k's place, from the strip's
// top-left and height (% of the screen), the shown blocks and the aspect.
inline Place stripPlace(Place strip,int part,const bool shown[kTeleParts],double aspect){
    double x=strip.x;
    for(int k=0;k<part;k++) if(shown[k]) x+=strip.size*(k==Graph-Inputs?1.84:1.04)/aspect;
    return {x,strip.y,strip.size};
}
inline bool safe(float speed,bool blocked,bool phone) {
    return std::isfinite(speed) && std::abs(speed)<.15f && !blocked && !phone;
}
struct Input {
    bool ready=false;
    unsigned held=0, pressed=0;
    int last=0, partial=0, steps=0;
    void sample(unsigned buttons,int wheel) {
        pressed=ready?buttons&~held:0;
        const auto delta=static_cast<int64_t>(wheel)-last;
        partial+=ready&&delta>=-2400&&delta<=2400?int(delta):0;
        steps=std::clamp(partial/120,-5,5);
        partial%=120;
        last=wheel;held=buttons;ready=true;
    }
};
struct Editor {
    bool active=false;
    int drag=-1,selected=0;
    float dx=0,dy=0;
    Place p[kPanels]{};
    void start(const Place* in,int n){
        // Field by field: GCC 13 fails on *this=Editor{} here (internal compiler error).
        active=true; drag=-1; selected=0; dx=dy=0;
        for(int i=0;i<kPanels;i++) p[i]=i<n?in[i]:Place{};
    }
    void move(int hover,float x,float y,const Input& in,const double ratio[kPanels]){
        if(!(in.held&1)) drag=-1;
        if(hover>=0 && (in.pressed&1)) {
            selected=drag=hover;
            dx=float(p[drag].x)-100*x;dy=float(p[drag].y)-100*y;
        }
        if(drag>=0) {
            p[drag].x=100*x+dx;p[drag].y=100*y+dy;
            fit(drag,p[drag],ratio[drag]);
        }
        if(hover>=0 && in.steps && drag<0) {
            selected=hover;
            auto& item=p[hover];
            const Place old=item;
            item.size+=in.steps*(hover==Radio?.5:1.);
            fit(hover,item,ratio[hover]);
            if(hover!=Dial) {
                item.x=old.x+(hover==Radio?1:-1)*(item.size-old.size)*ratio[hover]/2;
                item.y=old.y-(item.size-old.size)/2;
                fit(hover,item,ratio[hover]);
            }
        }
    }
};
}
