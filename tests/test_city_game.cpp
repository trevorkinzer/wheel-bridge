#ifdef NDEBUG
#undef NDEBUG
#endif
#include "WheelBridge.cpp"
#include <cassert>
#include <filesystem>
int main(){
    auto d=std::filesystem::temp_directory_path()/("wb-city-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    assert(std::filesystem::create_directory(d));
    g_dir=d.wstring()+wchar_t(std::filesystem::path::preferred_separator);
    setTransmissionModel(kModelFuto);
    assert(manualForModel(true)&&storeTransmission(2)&&!manualForModel(true));
    setTransmissionModel(kModelElegy);
    assert(manualForModel(true)&&!manualForModel(false)&&storeTransmission(1));
    setTransmissionModel(kModelFuto);assert(!manualForModel(true));
    setTransmissionModel(kModelElegy);assert(manualForModel(false));
    g_excludedVehicle=true;assert(!manualForModel(true));g_excludedVehicle=false;
    std::filesystem::remove(iniFile());std::filesystem::remove(d);
    float fields[]={-.35f,-.6f,0,.35f};
    auto sample=SteeringSample::decode(fields);
    assert(sample.valid&&std::abs(sample.angle-20.0535f)<.001f&&sample.input==.6f);
    fields[3]=-.35f;assert(!SteeringSample::decode(fields).valid);
    fields[3]=.35f;fields[1]=NAN;assert(!SteeringSample::decode(fields).valid);
    fields[1]=1.5f;assert(!SteeringSample::decode(fields).valid);
    g_wheelPaused=true;g_studyPadX=32768;g_studyPadAt=GetTickCount64();
    g_studyStick=1;roadState=1;roadCount=0;longRun=true;
    wb::road::Model road{};
    captureRoad(10,5,0,0,nullptr,false,road,true);
    assert(roadCount==1&&g_roadRows[0].controller&&g_roadRows[0].padValid);
    assert(std::abs(g_roadRows[0].padX)<.001&&g_roadRows[0].stick==0&&!g_roadRows[0].observed.valid);
    g_studyPadAt=0;captureRoad(10.03,5,0,0,nullptr,false,road,true);
    assert(!g_roadRows[1].padValid);
    g_wheelPaused=false;roadState=0;roadCount=0;longRun=false;g_studyStick=0;
    Natives n{};
    static int commands=0;
    n.init=[](uint64_t id){assert(id==kSetVehicleEngineOn);commands++;};
    n.push=[](uint64_t){};
    n.call=[]()->uint64_t*{return nullptr;};
    n.exists=[](uint64_t)->BOOL{return FALSE;};
    n.engineControl=true;
    Entity car{1,2};g_car.veh=car;g_driving=true;
    // Controller-first recording must refresh positions without voting based
    // on an idle wheel, reusing the old car or changing any gears.
    alignas(8) uint8_t data[256]{},saved[256]{};
    gbInt(data,kGbCount)=7;gbInt(data,kGbFirst)=1;gbInt(data,kGbEngaged)=2;
    std::memcpy(saved,data,sizeof data);
    wb::hook::Regs regs{};regs.rcx=reinterpret_cast<uintptr_t>(data);
    uint64_t snap[8]={1234};
    g_driving=true;g_roadCar=true;g_wheelPaused=true;g_manualActive=true;g_lastCarGb=data;
    for(int i=0;i<20;++i)gearCore(&regs,snap);
    assert(!g_playerGbPub.load()&&g_cands[0].gb==data&&g_cands[0].updates==20&&g_cands[0].score==0);
    assert(g_cands[0].hasRegs&&g_cands[0].regs[0]==1234);
    g_playerGb=data;g_playerGbPub=data;g_wantMineRegs=true;gearCore(&regs,snap);
    assert(g_mineRegsGb==data&&!g_wantMineRegs&&std::memcmp(data,saved,sizeof data)==0);
    forgetPlayerGearbox();g_wheelPaused=false;
    uint8_t gb{};g_playerGbPub=&gb;
    g_cfg.gear.stall=true;g_cfg.engineKeyOnly=true;g_cfg.carButton[kFnEngine]=35;
    g_roadCar=true;g_manualActive=true;g_wheelConnected=true;g_hasClutch=true;
    g_neutral=false;g_heldGearNo=1;g_engineRadS=80;g_simCoupling=1;
    uint64_t now=10000;
    auto frames=[&](int count){
        while(count--){now+=20;g_pedalsAt=now;g_revsAt=now;stallLogic(n,car,0,now);}
    };
    frames(300);assert(!commands);
    g_clutchPct=100;g_clutchIn=true;frames(20);
    g_menuOpen=true;g_clutchPct=0;g_clutchIn=false;frames(90);assert(!commands);
    g_menuOpen=false;g_roadCar=false;frames(100);assert(!commands);
    g_roadCar=true;frames(100);assert(commands==1&&g_stalled);
    g_clutchPct=100;g_clutchIn=true;g_padThrottle=.5;frames(50);assert(commands==1&&g_stalled);
    g_cfg.engineKeyOnly=false;frames(20);assert(commands==1);
    g_padThrottle=0;frames(5);g_padThrottle=.5;frames(10);
    assert(commands==2&&!g_stalled);
    puts("Saved gearbox, seat entry, menu, non-car, stall and restart passed");
}
