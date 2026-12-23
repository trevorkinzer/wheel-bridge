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
// How a slide ended. Only Controlled, Recovered and Stopped runs can set a
// personal best; a spin or an impact loses the points; Interrupted (a bad or
// missing sample, a pause) keeps what was shown but never sets a best.
enum class Outcome { None, Controlled, Recovered, Stopped, Spin, Impact, Interrupted };
inline const char* outcomeName(Outcome o) {
    switch (o) {
        case Outcome::Controlled: return "controlled exit";
        case Outcome::Recovered: return "recovered";
        case Outcome::Stopped: return "stopped";
        case Outcome::Spin: return "spin";
        case Outcome::Impact: return "impact";
        case Outcome::Interrupted: return "interrupted";
        default: return "";
    }
}
constexpr int kScoringVersion = 2;   // 2: outcomes; spins and interruptions never set a best
struct Run {
    double points=0, held=0, gap=0, peak=0, dwell=0;
    double entryKmh=0, exitKmh=0, lastKmh=0;
    double angleTime[19]{};          // time at each 5 degree band of |angle| (0..95), for the sustained range
    int links=0, direction=0, onset=0, mult=1;
    bool sliding=false;
    Outcome outcome=Outcome::None;
    // The angle held for the middle 80% of the slide's time (a spin's brief
    // spike or a flick's crossing barely moves it).
    void sustained(double& lo, double& hi) const {
        double total=0; for (double t:angleTime) total+=t;
        lo=hi=0; if (!(total>0)) return;
        double acc=0; bool haveLo=false;
        for (int b=0;b<19;++b) {
            acc+=angleTime[b];
            if (!haveLo && acc>=.1*total) { lo=b*5.; haveLo=true; }
            if (acc>=.9*total) { hi=b*5.+5.; return; }
        }
        hi=95;
    }
};
struct Meter {
    Run run{}, last{};
    double best=0, endAge=10, brakeAge=10, kickAge=10, clutchAge=10;
    bool crashed=false, brakeDown=false, clutchDown=false;
    int spins=0, impacts=0, interrupted=0;
    // A new drive: the run and history go, the best stays (the caller keeps it per car).
    void clear() { const double b=best; *this={}; best=b; }
    void finish(Outcome how) {
        run.outcome=how;
        run.exitKmh=run.lastKmh;
        last=run;
        const bool counts=how==Outcome::Controlled || how==Outcome::Recovered || how==Outcome::Stopped;
        if (counts) best=std::max(best,run.points);
        crashed=how==Outcome::Spin || how==Outcome::Impact;
        if (how==Outcome::Spin) ++spins;
        if (how==Outcome::Impact) ++impacts;
        if (how==Outcome::Interrupted) ++interrupted;
        endAge=0;
        run={};
    }
    void finish(bool crash) { finish(crash ? Outcome::Impact : Outcome::Controlled); }
    // A bad sample, a pause or a gap: a run in progress ends as Interrupted
    // (shown, never a best); the next valid sample starts afresh.
    void interrupt() { if (run.points>0) finish(Outcome::Interrupted); else run={}; }
    void step(double dt, double angle, double forward, double kmh, bool impact,
              bool handbrake, double clutch, double throttle, bool advanced) {
        if (!(dt>0 && dt<=.15) || !std::isfinite(angle) || !std::isfinite(forward) ||
            !std::isfinite(kmh) || kmh<0 || kmh>1500) { interrupt(); return; }
        endAge+=dt; brakeAge+=dt; kickAge+=dt; clutchAge+=dt;
        if (handbrake && !brakeDown) brakeAge=0;
        brakeDown=handbrake;
        if (clutch>.8 && !clutchDown) { clutchDown=true; clutchAge=0; }
        if (clutch<.25 && clutchDown) {
            if (clutchAge<.55 && throttle>.4) kickAge=0;
            clutchDown=false;
        }
        auto& r=run;
        if (impact) { if (r.points>0) finish(Outcome::Impact); else r={}; return; }
        const double a=std::abs(angle);
        // Spinning: going backwards, or turned past 100 degrees, with a run going.
        if (r.points>0 && ((advanced && forward<-2 && kmh>20) || (a>100 && kmh>8) || (forward<-.5 && a>60))) {
            finish(Outcome::Spin); return;
        }
        r.sliding=forward>2 && kmh>=20 && a>=(advanced && r.sliding ? 7. : 10.) && a<=90;
        if (!r.sliding) {
            r.dwell=0;
            if (r.points>0) {
                r.gap+=dt;
                if (kmh<12 && forward<2) { finish(Outcome::Stopped); return; }
                if (r.gap>=1.5) finish(r.peak>60 ? Outcome::Recovered : Outcome::Controlled);
            }
            return;
        }
        const int sign=angle>0 ? 1 : -1;
        if (!r.direction) {
            r.direction=sign;
            r.onset=brakeAge<.65 ? 1 : kickAge<.65 ? 2 : 0;
            r.entryKmh=kmh;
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
        r.lastKmh=kmh;
        r.angleTime[std::clamp(int(a/5.),0,18)]+=dt;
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
