#pragma once
#include "TyreFeel.h"
#include <cmath>
#include <cstdio>
#include <string>

namespace wb::stability {
// Diagnostics only. Wheel order follows TyreFeel. Torque units unverified.
constexpr int stride=tyre::kWheelStride/sizeof(float);
constexpr int count=3*stride+13;
struct Wheel {
    float drive,transfer,reaction,brake,aux,lat,lon,road,spin;
};
struct Frame {
    bool valid=false,movingData=false,accelValid=false,hb=false;
    float rx=-1,ry=-1,forward=0,side=0,yawLeft=0,accelLeft=0;
    unsigned buttons=0;
    Wheel wheels[4]{};
    bool decode(const float (&channels)[count],const tyre::Sample& forces){
        valid=false;
        if(!tyre::plausible(forces))return false;
        for(int i=0;i<4;++i){
            auto p=channels+i*stride;
            for(int k=8;k<=12;++k)
                if(!std::isfinite(p[k])||std::abs(p[k])>150000)return false;
            if(!std::isfinite(p[0])||!std::isfinite(p[1])||std::abs(p[0])>2000||std::abs(p[1])>3000)return false;
            wheels[i]={p[8],p[9],p[10],p[11],p[12],float(forces.lat[i]),float(forces.lon[i]),p[0],p[1]};
        }
        return valid=true;
    }
    void motion(double vxRight,double vy,double rateLeft,double dt,const Frame* prev){
        movingData=std::isfinite(vxRight)&&std::isfinite(vy)&&std::isfinite(rateLeft)&&
            std::abs(vxRight)<300&&std::abs(vy)<300&&std::abs(rateLeft)<1500;
        if(!movingData)return;
        forward=float(vy);side=float(vxRight);yawLeft=float(rateLeft);
        if(prev&&prev->movingData&&dt>=.002&&dt<=.15){
            accelLeft=float((rateLeft-prev->yawLeft)/dt);
            accelValid=true;
        }
    }
};
inline void header(std::string& csv){
    csv+=",wheel_data_valid,motion_valid,accel_valid,hb_sent,pad_rx,pad_ry,pad_face_mask,forward_ms,right_ms,yaw_left_dps,yaw_accel_left_dps2";
    for(auto name:{"fl","fr","rl","rr"})
        for(auto field:{"drive_raw","transfer_raw","reaction_raw","brake_raw","aux_raw","lat_n","lon_n","road_rad_s","spin_rad_s"})
            csv+=","+std::string(name)+"_"+field;
    csv+=",brake_right_minus_left_raw,drive_right_minus_left_raw,lon_right_minus_left_n";
}
inline bool append(std::string& csv,const Frame& f){
    char b[256];
    int n=std::snprintf(b,sizeof b,",%d,%d,%d,%d,%.5f,%.5f,%u,%.4f,%.4f,%.4f,%.4f",
        int(f.valid),int(f.movingData),int(f.accelValid),int(f.hb),f.rx,f.ry,f.buttons,
        f.forward,f.side,f.yawLeft,f.accelLeft);
    if(n<0||size_t(n)>=sizeof b)return false;
    csv.append(b,n);
    if(!f.valid){csv.append(39,',');return true;}
    double brakes=0,drive=0,lon=0;
    for(int i=0;i<4;++i){
        const auto& w=f.wheels[i];
        const int sign=i%2?1:-1;
        brakes+=sign*std::abs(w.brake);drive+=sign*w.drive;lon+=sign*w.lon;
        n=std::snprintf(b,sizeof b,",%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.4f,%.4f",
            w.drive,w.transfer,w.reaction,w.brake,w.aux,w.lat,w.lon,w.road,w.spin);
        if(n<0||size_t(n)>=sizeof b)return false;
        csv.append(b,n);
    }
    n=std::snprintf(b,sizeof b,",%.3f,%.3f,%.3f",brakes,drive,lon);
    if(n<0||size_t(n)>=sizeof b)return false;
    csv.append(b,n);return true;
}
}
