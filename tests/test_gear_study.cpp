#ifdef NDEBUG
#undef NDEBUG
#endif
#include "WheelBridge.cpp"
#include <cassert>
#include <filesystem>
#include <sstream>
int main(){
    using namespace wb::study;
    auto d=std::filesystem::temp_directory_path()/("wb-gears-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    assert(std::filesystem::create_directory(d));
    g_dir=d.wstring()+wchar_t(std::filesystem::path::preferred_separator);
    buildMenu();bool found=false;
    // In a folder of the menu, with the advanced settings shown.
    g_showAdvanced=true;
    for(g_group=g_groupFirst;g_group<int(g_items.size());++g_group)
        for(auto index:visibleItems())if(g_items[index].action==kActGearStudy)found=true;
    g_group=-1;g_showAdvanced=false;
    assert(found);
    toggleRoadCapture(false,false,true);assert(!roadState);
    g_driving=true;g_roadCar=true;g_carModel=kModelFuto;g_driverSession=32;
    toggleRoadCapture(false,false,true);assert(roadState==1&&gearSlot.enabled);
    toggleRoadCapture(false,false,true);assert(roadState==0&&!gearSlot.enabled);
    toggleRoadCapture(false,false,true);
    toggleRoadCapture(true);assert(gearSlot.enabled);
    Natives n{};
    n.exists=[](uint64_t)->BOOL{return FALSE;};
    Entity car{2,3};
    uint8_t data[256]{};
    float ratios[]={-3,0,3.25,2.1,1.5};
    auto ptr=ratios;
    std::memcpy(data+kGbRatios,&ptr,sizeof ptr);
    g_playerGbPub=data;
    const auto start=qpcNow();
    LARGE_INTEGER freq;QueryPerformanceFrequency(&freq);
    Sample s{32,start,reinterpret_cast<uintptr_t>(data),2,2,5,2,0,false,100,700,.4f};
    auto tick=[&](int ms){
        s.tick=start+ms*freq.QuadPart/1000;
        gearSlot.offer(s);gearboxTick(n,car,13,s.tick);
    };
    s.session=30;tick(10);assert(!roadCount);
    s.session=32;s.count=17;tick(15);assert(!roadCount);s.count=5;
    g_menuOpen=true;tick(20);g_menuOpen=false;assert(!roadCount);
    tick(50);assert(roadCount==1&&studyRows[0].ratio[2]==3.25);
    tick(50);assert(roadCount==1);
    s.wanted=3;tick(70);tick(110);s.engaged=3;tick(160);
    assert(roadCount==4&&std::abs(studyRows[3].delay-90)<.01);
    s.wanted=4;tick(180);s.engaged=4;tick(500);assert(studyRows[5].delay<0);
    s.wanted=3;tick(520);s.manual=true;g_manualActive=true;s.engaged=3;
    std::memset(data+kGbRatios,0,sizeof ptr);tick(550);
    assert(!studyRows[7].ratios&&studyRows[7].delay<0);
    assert(roadCount==8);
    g_driverSession=33;tick(580); // direct car switch
    assert(!gearSlot.enabled);
    for(int i=0;i<500&&roadState==2;++i)Sleep(10);
    assert(roadState==3);roadCaptureStatus();
    assert(!roadState);
    int files=0;
    for(auto& f:std::filesystem::directory_iterator(d)){
        files++;
        std::ifstream file(f.path());std::string line;
        int lines=0;
        while(std::getline(file,line)){
            assert(std::count(line.begin(),line.end(),',')==44);
            if(lines==1)assert(line.find("0x4C4015FEB328AF2C,0.000,stock,13.0000,954.93") == 0);
            if(lines==4)assert(line.find(",2,2,90.000000,")!=std::string::npos);
            if(lines==8)assert(line.find(",manual,")!=std::string::npos);
            assert(line.find("nan")==std::string::npos);
            lines++;
        }
        assert(lines==9);file.close();std::filesystem::remove(f.path());
    }
    assert(files==1);std::filesystem::remove(d);
    toggleRoadCapture(false,false,true);finishRoadCapture();
    assert(!roadState&&!gearSlot.enabled);
    toggleRoadCapture(true);assert(!gearRun&&longRun&&roadState==1);
    puts("Gearbox recorder menu, data, CSV, shift timing, stale input and session isolation passed");
}
