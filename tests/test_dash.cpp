#include "DashTools.h"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if(!(x)) {std::fprintf(stderr,"Failed at line %d\n",__LINE__);return 1;} } while(0)
int main() {
    using namespace wb::dash;
    Light sensor;
    for(int i=0;i<10;i++) CHECK(sensor.push(190)==1);
    CHECK(sensor.push(10)==1 && sensor.push(10)==1);
    for(int i=0;i<22;i++) sensor.push(i%4?18:240);
    CHECK(sensor.level<.01 && dim(sensor.level,65)>=.65);
    for(int i=0;i<12;i++) sensor.push(180);
    CHECK(sensor.level>.99);
    for(int i=0;i<15;i++) sensor.push(0);
    CHECK(sensor.level==1 && sensor.push(-1)==1 && sensor.n==0);
    CHECK(preview(true,true,false,false,0));
    CHECK(!preview(false,true,false,false,0) && !preview(true,false,false,false,0));
    CHECK(!preview(true,true,true,false,0) && !preview(true,true,false,true,0));
    CHECK(!preview(true,true,false,false,-.2) && !preview(true,true,false,false,1));
    CHECK(!preview(true,true,false,false,NAN));
    CHECK(rev(0)<.11 && rev(2)>.99);
    std::vector<int> vals={2,145,0,300,50,4095};
    auto code=encode(vals);
    CHECK(decode(code,vals.size())==vals);
    for(size_t i=0;i<code.size();i++){
        auto bad=code;
        bad[i]=bad[i]=='0'?'1':'0';
        CHECK(decode(bad,vals.size()).empty());
    }
    CHECK(decode(code,5).empty() && decode(code+"0",6).empty());
    CHECK(encode({-1}).empty() && encode({4096}).empty());
    std::puts("Adaptive HUD, parked preview and WB1 tests passed.");
}
