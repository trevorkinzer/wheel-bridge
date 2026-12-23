#include "Drift2.h"
#include "WheelMapping.h"
#include <cstdio>
#include <limits>
#define CHECK(x) do { if(!(x)) {std::printf("Drift test failed line %d\n",__LINE__);return 1;} } while(false);
using namespace wb::drift;
int main(){
    const double nan=std::numeric_limits<double>::quiet_NaN();
    CHECK(steeringAssist(4,1.,1.)==0 && assistChoice(4)==1 && assistChoice(2)==2)
    wb::DriftFeedback small;small.step(1,15,0,.05,true);CHECK(small.amount>0 && small.amount<.3)
    for(int hz:{20,30,60,144,240}){
        wb::DriftFeedback shared,legacy,mirror;
        const double dt=1./hz;
        for(int i=0;i<hz/5;i++){
            shared.step(5,15,0,dt,true);legacy.step(5,15,0,dt);
            mirror.step(-5,15,0,dt,true);
            CHECK(shared.amount>legacy.amount && shared.target>legacy.target)
            CHECK(std::abs(shared.target+mirror.target)<1e-8 && shared.amount==mirror.amount)
        }
        for(int i=0;i<hz/8;i++)shared.step(-5,15,0,dt,true);
        CHECK(shared.target<0 && shared.amount>.84)
        for(int i=0;i<hz;i++)shared.step(0,15,0,dt,true);
        CHECK(shared.amount<.001 && std::abs(shared.target)<.01)
        shared.step(5,15,0,dt,true);shared.step(5,-2,0,dt,true);
        CHECK(!shared.amount && !shared.target)
        shared.step(nan,15,0,dt,true);CHECK(!shared.amount)
    }
    for(int hz:{60,125,250,500}){
        Catch a,b;
        double dt=1./hz,scale=1;
        for(double x=0;x<90;x+=dt*500){
            scale=a.scale(x,90,dt,1);
            CHECK(scale>=.35 && scale<=1 && scale==b.scale(-x,-90,dt,1))
        }
        CHECK(scale<.7)
        CHECK(a.scale(95,90,dt,1)==1 && a.scale(100,120,.3,1)==1)
        CHECK(a.scale(nan,90,dt,1)==1 && !a.ready)
    }
    CHECK(weight(0)==0 && weight(nan)==0 && weight(1500)==0 && weight(3000)==1)
    CHECK(steeringAssist(0,.9,.7)==.9 && steeringAssist(1,1,1)==0)
    CHECK(steeringAssist(2,1,1)<steeringAssist(3,0,1) && steeringAssist(3,0,1)<=.35)
    CHECK(tandem(9,0,-30,4,14) && !tandem(26,0,0,4,14))
    CHECK(!tandem(9,4,0,4,14) && !tandem(9,0,150,4,14) && !tandem(9,0,0,0,14))
    CHECK(!tandem(9,0,0,4,-14) && !tandem(9,0,0,nan,14))
    CHECK(axleBalance(1,.4,.5,1)<.4 && axleBalance(.3,1,1,0)==1)
    CHECK(axleBalance(nan,1,1,0)==1)
    Motion blend;
    for(int i=0;i<60;i++) blend.step(.02,15,15,10,0,0,.4);
    CHECK(blend.balance<.41)
    for(int i=0;i<60;i++) blend.step(.02,15,15,10,0,0);
    CHECK(blend.balance>.99 && blend.massGain==1)
    for(double kg:{0.,350.,1200.,1500.,2300.,8000.,nan}){
        double prev=0;
        for(int i=0;i<=1000;++i){
            double raw=i*.001, c=coupling(raw,kg,1);
            CHECK(c>=prev && c<=1 && coupling(raw,kg,0)==raw)
            prev=c;
        }
        CHECK(prev==1 && coupling(0,kg,1)==0)
    }
    CHECK(coupling(.5,2800,1)<coupling(.5,1000,1))
    for(double hz:{20.,30.,60.,144.,240.}){
        Meter m;
        auto frame=[&](double a){m.step(1/hz,a,14,60,false,false,0,.8,true);};
        frame(0);
        for(int i=0;i<hz;++i)frame(30);
        CHECK(std::abs(m.run.points-180)<1e-6 && m.run.links==0)
        frame(-15); frame(15); CHECK(m.run.links==0)
        for(int i=0;i<hz;++i)frame(-30);
        CHECK(m.run.links==1 && m.run.mult>=2)
        for(int i=0;i<2*hz;++i)frame(0);
        CHECK(m.best>300 && !m.run.points && !m.crashed && m.last.links==1)
        frame(35); m.step(.02,30,12,60,true,false,0,.8,true);
        CHECK(m.crashed && !m.run.points && m.best>300)
        frame(28); m.step(.02,80,-9,55,false,false,0,.8,true);
        CHECK(m.crashed && !m.run.points)
        frame(20); frame(nan); CHECK(!m.run.points)
        frame(25); m.step(.3,25,12,60,false,false,0,.8,true); CHECK(!m.run.points)
        Motion dyn;
        for(int i=0;i<2*hz;++i) dyn.step(1/hz,16,10,10,3000,1);
        CHECK(dyn.massGain>1.11 && dyn.massGain<=1.12)
        for(int i=0;i<.25*hz;++i) dyn.step(1/hz,16,10.+160.*i/hz,90,3000,1);
        CHECK(dyn.risk>.75)
        for(int i=0;i<.2*hz;++i) dyn.step(1/hz,16,50.-160.*i/hz,10,3000,1);
        CHECK(dyn.recovery && dyn.pull<.9)
        dyn.step(.02,-1,0,0,1000,1); CHECK(!dyn.ready && dyn.massGain==1 && !dyn.risk)
    }
    Meter r;
    r.step(.02,0,10,36,false,true,0,.7,true);
    r.step(.02,20,10,36,false,false,0,.7,true);CHECK(r.run.onset==1)
    r.clear();r.step(.02,0,10,36,false,false,1,.7,true);
    r.step(.02,20,10,36,false,false,0,.7,true);CHECK(r.run.onset==2)
    std::puts("Drift 2 passed at 20, 30, 60, 144 and 240 Hz");
}
