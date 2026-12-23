#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wb::drift {
inline double ramp(double x) {
    x=std::clamp(x,0.,1.);
    return x*x*(3.-2.*x);
}
// Proxy for steering effort, not measured rack torque. No mass writes.
inline double weight(double kg) {
    if (!std::isfinite(kg) || kg<300 || kg>12000) return 0;
    return std::clamp(std::log(kg/1500.)/std::log(2.),-1.,1.);
}
inline double coupling(double raw,double mass,double strength) {
    return raw - raw*(1.-raw)*0.32*weight(mass)*strength;
}
// Reduce spring demand before a fast rim crosses the alignment point.
// No extra torque, steering input, or stored command after a sample gap.
struct Catch {
    double previous=0,velocity=0;
    bool ready=false;
    double scale(double pos,double target,double dt,double slide) {
        if(!std::isfinite(pos)||!std::isfinite(target)||!std::isfinite(slide)||!(dt>0&&dt<.05)){
            *this={};return 1.;
        }
        if(!ready){previous=pos;ready=true;return 1.;}
        const double v=std::clamp((pos-previous)/dt,-1600.,1600.);
        previous=pos;
        velocity+=(v-velocity)*(1.-std::exp(-dt/.018));
        const double error=target-pos;
        if(error*velocity<=0 || error*v<=0)return 1.;
        const double approach=std::clamp((std::abs(velocity)-90.)/400.,0.,1.);
        const double proximity=std::clamp(1.-std::abs(error)/(12.+.095*std::abs(velocity)),0.,1.);
        return 1.-.65*proximity*approach*std::clamp(slide*2.,0.,1.);
    }
};
inline int assistChoice(unsigned saved){
    return saved<=3?int(saved):1; // retired Light Drift -> unassisted
}
inline double steeringAssist(int mode,double manual,double risk) {
    if (!mode) return manual;
    if (mode!=2 && mode!=3) return 0.;
    return (mode==2 ? .08 : .18) + (mode==2 ? .08 : .16)*risk;
}
// Approximate tandem partner: moving forward, sliding and facing roughly the same way.
inline bool tandem(double distance,double dz,double headingDelta,double side,double forward) {
    return distance>=.5 && distance<=25 && std::abs(dz)<3 && std::abs(headingDelta)<=55 &&
           forward>3 && std::isfinite(side) && std::isfinite(forward) &&
           std::hypot(side,forward)>=5.56 && std::abs(side)>.176327*forward;
}
inline double axleBalance(double front,double leftRear,double rightRear,double lock) {
    if (!std::isfinite(front) || !std::isfinite(leftRear) || !std::isfinite(rightRear) || !std::isfinite(lock)) return 1.;
    const double rear=.5*leftRear+.5*rightRear;
    // Avoid extra opposite lock when the fronts saturate first or lock.
    return (1.-.30*ramp((front-rear-.06)/.36))*(1.-.55*ramp(lock));
}
struct Run {
    double points=0, held=0, gap=0, peak=0, dwell=0;
    int links=0, direction=0, onset=0, mult=1;
    bool sliding=false;
};
struct Meter {
    Run run{}, last{};
    double best=0, endAge=10, brakeAge=10, kickAge=10, clutchAge=10;
    bool crashed=false, brakeDown=false, clutchDown=false;
    void clear() { *this={}; }
    void finish(bool crash) {
        last=run;
        if (!crash) best=std::max(best,run.points);
        crashed=crash;
        endAge=0;
        run={};
    }
    void step(double dt, double angle, double forward, double kmh, bool impact,
              bool handbrake, double clutch, double throttle, bool advanced) {
        if (!(dt>0 && dt<=.15) || !std::isfinite(angle) || !std::isfinite(forward) ||
            !std::isfinite(kmh) || kmh<0 || kmh>1500) { clear(); return; }
        endAge+=dt; brakeAge+=dt; kickAge+=dt; clutchAge+=dt;
        if (handbrake && !brakeDown) brakeAge=0;
        brakeDown=handbrake;
        if (clutch>.8 && !clutchDown) { clutchDown=true; clutchAge=0; }
        if (clutch<.25 && clutchDown) {
            if (clutchAge<.55 && throttle>.4) kickAge=0;
            clutchDown=false;
        }
        auto& r=run;
        if (impact) { if (r.points>0) finish(true); else r={}; return; }
        const double a=std::abs(angle);
        if (advanced && r.points>0 && forward<-2 && kmh>20) { finish(true); return; }
        r.sliding=forward>2 && kmh>=20 && a>=(advanced && r.sliding ? 7. : 10.) && a<=90;
        if (!r.sliding) {
            r.dwell=0;
            if (r.points>0 && (r.gap+=dt)>=1.5) finish(false);
            return;
        }
        const int sign=angle>0 ? 1 : -1;
        if (!r.direction) {
            r.direction=sign;
            r.onset=brakeAge<.65 ? 1 : kickAge<.65 ? 2 : 0;
        }
        // A flick across zero only counts after committing to the opposite slide.
        if (advanced && sign!=r.direction && a>=12) {
            r.dwell+=dt;
            if (r.dwell>=.16) {
                r.direction=sign; r.dwell=0; ++r.links;
            }
        } else r.dwell=0;
        r.peak=std::max(r.peak,a);
        r.gap=0;
        r.held+=dt;
        r.mult=std::min(5,1+int(r.held/2.)+std::min(2,r.links));
        r.points+=kmh*dt*.1*r.mult*(advanced ? std::min(a,50.)*(1.-ramp((a-55.)/30.)) : a);
    }
};
struct Motion {
    double massGain=1, accel=0, lastSpeed=0, lastAngle=0, rate=0, risk=0, pull=1;
    double balance=1;
    bool ready=false, recovery=false;
    void step(double dt,double speed,double angle,double yaw,double kg,double intensity,double axle=1.) {
        if (!(dt>0 && dt<=.15 && speed>2) || !std::isfinite(speed) ||
            !std::isfinite(angle) || !std::isfinite(yaw)) { *this={}; return; }
        if (ready) {
            accel+=(std::clamp((speed-lastSpeed)/dt,-11.,8.)-accel)*(1-std::exp(-dt/.22));
            rate+=(std::clamp((std::abs(angle)-lastAngle)/dt,-240.,240.)-rate)*(1-std::exp(-dt/.08));
        }
        ready=true; lastSpeed=speed; lastAngle=std::abs(angle);
        const double target=1.+intensity*(.12*weight(kg)-.08*accel/11.);
        massGain+=(target-massGain)*(1-std::exp(-dt/.30));
        balance+=(axle-balance)*(1.-std::exp(-dt/.12));
        risk=ramp((lastAngle-24.)/24.)*ramp((rate+std::abs(yaw)*.25-10.)/65.);
        recovery=lastAngle>6 && rate < -30;
        // Unwind before a transition. Soften the pull if the car spins past recovery.
        const double desired=(1.-.48*ramp((-rate-12.)/80.))*(1.-ramp((lastAngle-48.)/27.));
        pull+=(desired-pull)*(1.-std::exp(-dt/.055));
    }
};
}
