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
    Editor e; e.start({75,65,20},{1,70,14},{98,5,10});
    double ratios[]={1.,3.,2.};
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
    puts("Mouse layout: click, wheel, drag, boundaries, speed and INI precision passed");
}
