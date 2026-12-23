#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wb::city {
// Chassis forward axis, obtained from two points one metre apart.
// Pitch is a proxy for the grade, including some suspension pitch.
inline double grade(double dx,double dy,double dz) {
    const double run=std::hypot(dx,dy), length=std::hypot(run,dz);
    if(!std::isfinite(length)||length<.95||length>1.05||run<.88)return 0;
    return std::clamp(dz/run,-.35,.35);
}
inline double direction(int gear){return gear==0?-1.:1.;}
inline double freeRev(double throttle,double pedal,double bite,double coupling) {
    return pedal>=bite?throttle:throttle*coupling;
}
// The idle assist only adds throttle. No brake or hill hold. Back off the
// instant the driver brakes, opens the clutch or unloads the driven wheels.
struct TakeUp {
    double out=0;
    double step(double target,double dt,double speed,bool newGear) {
        // Only soften rising torque in the slipping zone at walking pace.
        // Never delay clutch disengagement or slow a drift kick at speed.
        if(newGear || target<out || !(dt>0 && dt<.15) || speed>=3 || target>=.98)
            return out=target;
        return out=std::min(target,out+dt*5.);
    }
};
struct Creep {
    double out=0;
    int previous=-1;
    double step(double dt,int gear,double request,double slope,double brake,bool inhibited) {
        if(gear!=previous){out=0;previous=gear;}
        if(inhibited || !(dt>=0 && dt<=.15) || !(request>0) || brake>.02 ||
           !std::isfinite(slope) || !std::isfinite(request))return out=0;
        const double load=slope*direction(gear);
        const double gradeScale=std::clamp(1.-std::abs(load)*(load<0?12.:8.),0.,1.);
        return out=std::min(request*gradeScale,out+dt*(gear==0?.32:.48));
    }
};
struct Input {
    int gear=-1;
    double speed=0,forward=0,gas=0,brake=0,coupling=0;
    double grade=0,kg=0,rad=0,hill=1;
    bool creeping=false;
};
struct Load {
    double reserve=1,previous=0,lowTime=0;
    int gear=-1;
    uint64_t last=0;
    void reset(){*this=Load{};}
    bool step(uint64_t now,const Input& s) {
        if(s.gear<0 || s.gear>15 || !std::isfinite(s.speed)||!std::isfinite(s.forward)||
           !std::isfinite(s.gas)||!std::isfinite(s.brake)||!std::isfinite(s.coupling)||
           !std::isfinite(s.grade)||!std::isfinite(s.kg)||!std::isfinite(s.rad)||!std::isfinite(s.hill)||
           s.gas<0||s.gas>1||s.coupling<0||s.coupling>1||s.rad<0){
            reset();return false;
        }
        const double dt=last && now>=last?(now-last)*.001:0;
        if(gear!=s.gear || !last || dt>.2 || now<last) {
            reset();gear=s.gear;previous=s.coupling;last=now;return false;
        }
        if(dt<=0)return false;
        last=now;
        const double c=s.coupling;
        const double takeup=std::max(0.,c-previous);
        previous=c;
        // Reserve is a dimensionless approximation of flywheel energy.
        // Only actual unloaded revs can bank energy for a later clutch drop.
        const double bank=1.+std::clamp((s.rad-100.)/210.,0.,1.)*.95;
        if(c<.04) {
            reserve=bank;lowTime=0;return false;
        }
        const int n=std::max(1,s.gear);
        const double kmh=std::abs(s.speed)*3.6;
        const double idleSpeed=n==1?(s.gear==0?4.5:5.5):6.*(n-1)+4.;
        // No stall on a fast slide or spun car. At walking pace account
        // for rolling against the selected gear, including backing uphill.
        if(kmh>=idleSpeed){reserve=1;lowTime=0;return false;}
        const double dir=direction(s.gear);
        const double forward=dir*s.forward;
        const double uphill=std::clamp(s.grade*dir,-.25,.30)*std::clamp(s.hill,0.,1.5);
        const double mass=s.kg>=300&&s.kg<=12000?std::clamp(std::sqrt(s.kg/1450.),.78,1.38):1.;
        const double braking=std::clamp(s.brake*3.,0.,1.);
        const double mismatch=std::clamp(1.-forward*3.6/idleSpeed,0.,1.25);
        const double rollback=std::clamp(-forward*1.6,0.,1.);
        // Approximate clutch demand relative to idle torque. A real slope
        // adds m*g*sin(angle). Coefficients here are gameplay estimates.
        // Taller gears multiply the demand like their ratio (HillPhysics.h:
        // 2nd ~1.65x, 3rd ~2.4x of 1st), so a hill start in 2nd is hard work.
        static const double ratio[]={1.,1.,1.65,2.4,3.2,4.,4.8,5.6};
        const double road=std::max(.28,(1.05+4.6*uphill)*ratio[std::min(n,7)]+.46*rollback+.62*braking);
        const double load=mass*road*mismatch*c;
        const double idle=s.creeping && n==1 && braking==0 ? 1.12*mass : .58;
        // With the clutch fully up the engine turns with the wheels: stopped
        // or crawling in gear it can't rev, so throttle adds little. Only a
        // slipping clutch lets revs (and the flywheel's banked energy) work.
        const double locked=std::clamp((c-.6)/.3,0.,1.);
        const double turn=std::clamp(kmh/idleSpeed,.15,1.);
        const double engine=idle+3.65*s.gas*(1.-locked*(1.-turn));
        const double rpmPenalty=std::clamp((55.-s.rad)/55.,0.,1.)*.36*c;
        // Abrupt engagement spends the reserve. Smooth releases spread the
        // load over time, allowing the engine to recover between increments.
        const double shock=std::max(0.,takeup-1.7*dt)*mismatch*
            (1.48+uphill*2.+.17*(n-1))*mass*std::max(.05,1.-2.65*s.gas);
        reserve=std::clamp(reserve+dt*2.7*(engine-load-rpmPenalty)-shock,0.,std::max(bank,reserve));
        if(c<.32 || reserve>.24 || engine>load+rpmPenalty+.1)lowTime=0;
        else lowTime+=dt;
        return lowTime>=.13;
    }
};
}
