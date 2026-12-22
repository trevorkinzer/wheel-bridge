#include "SimFeel.h"
#include "InputPolicy.h"
#include <cassert>
#include <cstdio>
using namespace wb::sim;
int main() {
    assert(wb::extraHardware(L"oddor-gear",0,0));
    assert(wb::extraHardware(L"usb",0x478A,0x7353));
    assert(wb::extraHardware(L"simaker-handbrake",0x102A,0x1888));
    assert(!wb::extraHardware(L"other-gear",0x478A,0x7354));
    assert(!wb::extraHardware(L"moza r5 base",0x346E,4));
    assert(wb::extraHardware(L"",0x0483,0xA3D7) && wb::extraHardware(L"",0x3670,0x0A04));
    assert(!wb::extraHardware(L"",0x0483,0xA3DF) && !wb::extraHardware(L"",0x0483,0x5740));   // pedals; another maker's chip
    assert(wb::simDevice(0x0483,0xA3DF)==wb::SimDevice::Pedals && wb::simDevice(0x3670,0x0A04)==wb::SimDevice::Handbrake);
    assert(wb::simWheel(0x0483,0xA355)->strong && !wb::simWheel(0x11FF,0x3245)->strong);
    assert(!wb::simWheel(0x0483,0x5740) && !wb::simWheel(0x1209,1) && !wb::simWheel(0x3670,0x0A04));
    assert(wb::simWheelProfile(L"Asetek") && !wb::simWheelProfile(L"Logitech") && !wb::simWheelProfile(L"MOZA"));
    for (const auto& w : wb::kSimWheels) assert(w.pid && wb::simWheel(w.vid,w.pid)==&w && wb::simDevice(w.vid,w.pid)==wb::SimDevice::None);
    for (const auto& d : wb::kSimDevices) assert(wb::simDevice(d.vid,d.pid)==d.kind);
    {
        const auto first = [](const wchar_t* p, double r, double a) { return wb::firstCentering(p,{r,a}); };
        assert(first(L"Simucube",55,90).rollingReturn==100 && first(L"Simucube",55,90).fullForceAngle==60);
        assert(first(L"Simucube",60,90).rollingReturn==60 && first(L"Simucube",55,120).fullForceAngle==120);   // the user's own stay
        assert(first(L"VRS",55,90).rollingReturn==55 && first(L"VRS",55,90).fullForceAngle==90);
    }
    assert(wb::padBaseline(6,true,false) && wb::padBaseline(7,true,true));
    assert(wb::padBaseline(9,false,false) && !wb::padBaseline(7,true,false));
    {
        Rack rack;
        int active = 0;
        for (int i=1;i<=250;i++)
            active += std::abs(rack.step(i/500.,i%4==0?.016:0,.3,.2)) > 1e-6;
        assert(active==243);
        assert(rack.step(.1,.5,.3,.2)==0);
        ClutchLag lag;
        lag.step(0,.8,.004,.5);
        const double k=lag.step(1,.8,.004,.5);
        assert(k>0 && k<.04 && lag.step(1,.8,0,.5)==k);
        assert(lag.step(0,.8,0,.5)==0);
        Scrub scrub;
        const double v=scrub.step(1.2,20,.01,.5);
        assert(v!=0 && scrub.step(1.2,20,0,.5)==v);
        assert(scrub.step(1.2,20,.01,0)==0);
        Transfer transfer;
        transfer.step(20,.01,.5);
        const double w=transfer.step(19,.01,.5);
        assert(w>1 && transfer.step(19,0,.5)==w);
        assert(transfer.step(19,.3,.5)==1);
        assert(wetFactor(1,40,1,.5)<wetFactor(1,10,1,.5));
        assert(wetFactor(1,40,1,.5)!=wetFactor(1,40,2,.5));
        assert(wetFactor(.5,40,1,.5)==wetFactor(.5,10,1,.5));
        assert(wetFactor(0,40,1,.5)==1 && wetFactor(1,40,1,0)==1);
    }
    // Rack: turning right (pos up) gives a force down; at rest none.
    { Rack r; double f = 0; for (int i = 0; i < 200; ++i) f = r.step(i * 0.002, 0.004, 1.0, 0.0);
      assert(f < -0.08 && f > -0.13);
      Rack s; for (int i = 0; i < 200; ++i) f = s.step(0.3, 0.004, 1.0, 1.0);
      assert(std::fabs(f) < 1e-6);
      assert(r.step(NAN, 0.004, 1, 1) == 0); }
    // Scrub: nothing under the limit, a buzz past it at speed, none parked.
    { Scrub s; double m = 0; for (int i = 0; i < 500; ++i) m = std::max(m, std::fabs(s.step(0.8, 20, 0.004, 1)));
      assert(m < 1e-9);
      Scrub t; m = 0; for (int i = 0; i < 500; ++i) m = std::max(m, std::fabs(t.step(1.2, 20, 0.004, 1)));
      assert(m > 0.05 && m <= 0.10001);
      Scrub u; m = 0; for (int i = 0; i < 500; ++i) m = std::max(m, std::fabs(u.step(1.2, 1, 0.004, 1)));
      assert(m < 1e-9); }
    // Transfer: braking hard is heavier, accelerating lighter.
    { Transfer t; double k = 1; for (int i = 0; i < 100; ++i) k = t.step(30 - i * 0.08, 0.01, 1.0);
      assert(k > 1.3 && k <= 1.451);
      Transfer u; for (int i = 0; i < 100; ++i) k = u.step(10 + i * 0.04, 0.01, 1.0);
      assert(k < 0.9 && k >= 0.69); }
    // Engine braking: off throttle in 2nd at high revs, not on the throttle, not in neutral.
    { assert(engineBrake(0, 1, 2, 0.8, 20, 1) > 0.15);
      assert(engineBrake(0.5, 1, 2, 0.8, 20, 1) == 0);
      assert(engineBrake(0, 1, -1, 0.8, 20, 1) == 0);
      assert(engineBrake(0, 1, 6, 0.8, 20, 1) < engineBrake(0, 1, 2, 0.8, 20, 1));
      assert(engineBrake(0, 0, 2, 0.8, 20, 1) == 0); }
    // Clutch: a dump takes time to bite; pressing the pedal is instant.
    { ClutchLag c; c.out = 0; double o = c.step(1, 0.8, 0.01, 1);
      assert(o > 0 && o < 0.2);
      for (int i = 0; i < 200; ++i) o = c.step(1, 0.8, 0.01, 1);
      assert(o > 0.99);
      assert(c.step(0.1, 0.8, 0.01, 1) == 0.1);
      ClutchLag off; off.out = 0; assert(off.step(1, 0.8, 0.01, 0) == 1); }
    // Wet roads: dry is unchanged, wet is lighter, aquaplaning only at speed.
    { assert(wetFactor(0, 40, 1, 1) == 1.0);
      assert(wetFactor(1, 10, 1, 1) < 0.85 && wetFactor(1, 10, 1, 1) > 0.8);
      double lo = 1; for (int i = 0; i < 1000; ++i) lo = std::min(lo, wetFactor(1, 40, i * 0.05, 1));
      assert(lo < 0.5 && lo >= 0.3);
      assert(wetFactor(1, 40, 1, 0) == 1.0); }
    std::puts("sim: all tests passed");
}
