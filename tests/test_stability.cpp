#ifdef NDEBUG
#undef NDEBUG
#endif
#include "StabilityStudy.h"
#include <algorithm>
#include <cassert>
using namespace wb::stability;
int main(){
    float raw[count]{};
    wb::tyre::Sample s{};
    Frame f;
    assert(!f.decode(raw,s));
    for(int i=0;i<4;i++){
        s.load[i]=3500;
        s.lon[i]=120+i;
        raw[i*stride+8]=100+i;
        raw[i*stride+11]=-10.f*i;
    }
    assert(f.decode(raw,s)&&f.wheels[3].drive==103&&f.wheels[2].brake==-20);
    f.motion(3,15,-25,0,nullptr);
    Frame n;
    n.motion(2,15,-20,.05,&f);
    assert(n.accelValid&&n.accelLeft==100);
    n={};n.motion(2,15,-20,.2,&f);assert(!n.accelValid);
    n={};n.motion(NAN,15,-20,.05,&f);assert(!n.movingData);
    std::string h,a,b;
    header(h);assert(append(a,f)&&append(b,n));
    for(auto* st:{&h,&a,&b})assert(std::count(st->begin(),st->end(),',')==50);
    assert(a.find(",20.000,2.000,2.000")!=std::string::npos);
    raw[stride+8]=NAN;assert(!f.decode(raw,s)&&!f.valid);
    raw[stride+8]=1e8f;assert(!f.decode(raw,s));
    puts("Stability channels, signs, timing and missing values passed");
}
