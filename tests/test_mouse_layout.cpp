#include "MouseLayout.h"
#include <cstdio>
#include <initializer_list>
#define CHECK(x) do {if(!(x)){std::printf("Failed line %d\n",__LINE__);return 1;}}while(0)
int main(){
    using namespace wb::layout;
    CHECK(safe(0,false,false)&&!safe(-.2f,false,false)&&!safe(NAN,false,false));
    CHECK(!safe(0,true,false)&&!safe(0,false,true));
    Input in;
    in.sample(1,120);CHECK(!in.pressed&&!in.steps);
    in.sample(0,180);CHECK(!in.steps);
    in.sample(0,240);CHECK(in.steps==1);
    in.sample(0,0);CHECK(in.steps==-2);
    in.sample(0,INT32_MIN);CHECK(!in.steps);
    const Place start[]={{75,65,20},{1,70,14},{20,70,14}};
    Editor e; e.start(start,3);
    double ratios[kPanels]={1.,1.,1.,1.,1.,1.8,1.,2.};
    in.sample(1,0);e.move(0,.7f,.6f,in,ratios);
    CHECK(e.drag==0 && e.p[0].x==75);
    in.sample(1,0);e.move(-1,.2f,.1f,in,ratios);
    CHECK(std::abs(e.p[0].x-25)<.0001 && std::abs(e.p[0].y-15)<.0001);
    in.sample(0,0);e.move(-1,.3f,.1f,in,ratios);CHECK(e.drag==-1);
    for(int i=0;i<3;i++) {
        auto r=box(i,e.p[i],ratios[i]);
        in.sample(0,(i+1)*120);
        e.move(i,.3f,.1f,in,ratios);
        auto b=box(i,e.p[i],ratios[i]);
        CHECK(b.h>r.h && b.hit(b.x+.001f,b.y+.001f));
        for(double ratio:{.42,1.15,2.455,4.47,6.0})
            for(double edge:{-20.,0.,50.,100.,140.}){
                Place p{edge,edge,200};
                snap(i,p,ratio);
                auto q=box(i,p,ratio);
                CHECK(q.x>=-.0001&&q.y>=-.0001&&q.x+q.w<=1.0001&&q.y+q.h<=1.0001);
            }
    }
    // Telemetry blocks move on their own: dragging the G-meter leaves the pedals.
    {
        Editor t; t.start(start,3);
        Input mi; mi.sample(0,0);
        mi.sample(1,0); t.move(GMeter,.21f,.71f,mi,ratios);
        mi.sample(1,0); t.move(-1,.61f,.31f,mi,ratios);
        CHECK(std::abs(t.p[GMeter].x-60)<.001 && std::abs(t.p[GMeter].y-30)<.001);
        CHECK(t.p[Inputs].x==1 && t.p[Inputs].y==70);
    }
    // Joined strip: blocks follow each other, skipping hidden ones.
    {
        const bool shown[kTeleParts]={true,false,true,true,true,true};
        const Place s0=stripPlace({2,50,10},0,shown,2.), s2=stripPlace({2,50,10},2,shown,2.), s3=stripPlace({2,50,10},3,shown,2.);
        CHECK(s0.x==2 && std::abs(s2.x-7.2)<1e-9 && std::abs(s3.x-12.4)<1e-9 && s3.y==50 && s3.size==10);
        const Place s5=stripPlace({2,50,10},5,shown,2.);   // after the wide graph
        CHECK(std::abs(s5.x-(2+3*5.2+9.2))<1e-9);
    }
    puts("Mouse layout: click, wheel, drag, boundaries, speed and INI precision passed");
}
