#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace wb::dash {
// Five rolling samples, one from each region. No colour or framebuffer history.
struct Light {
    int samples[5]{}, n=0, index=0;
    double level=1;
    void reset() { *this=Light{}; }
    double push(int luma) {
        if(luma<0 || luma>255) { reset(); return level; }
        samples[index]=luma;
        index=(index+1)%5;
        if(n<5 && ++n<5) return level;
        int a[5];
        std::copy_n(samples,5,a);
        std::sort(a,a+5);
        // Some swap chains expose only black to GDI. Leave the dial readable.
        if(!a[4]) return level=1;
        const double target=std::clamp((a[2]-28.0)/86.0,0.,1.);
        if(std::abs(target-level)>.055 || target==0 || target==1)
            level+=(target-level)*(target>level?.48:.28);
        return level;
    }
};
inline bool preview(bool page,bool enabled,bool blocked,bool phone,double speed) {
    return page && enabled && !blocked && !phone && std::isfinite(speed) && std::abs(speed)<.15;
}
inline double rev(double seconds) { return .55-.45*std::cos(seconds*1.55); }
inline double dim(double light,double minimum) {
    return (minimum+(100-minimum)*std::clamp(light,0.,1.))/100.;
}
// Versioned fixed-order values. Checksum catches copy mistakes. Only local
// field bounds authorize changes, never trust the sender's values.
inline unsigned check(const std::string& s) {
    unsigned v=0;
    for(unsigned char ch:s) v=(v*131+ch)&65535;
    return v;
}
inline std::string encode(const std::vector<int>& v) {
    static constexpr char digits[]="0123456789ABCDEF";
    std::string s="WB1-";
    for(int x:v) {
        if(x<0||x>4095) return {};
        for(int b:{8,4,0}) s+=digits[(x>>b)&15];
    }
    unsigned c=check(s);
    s+='-';
    for(int b:{12,8,4,0}) s+=digits[(c>>b)&15];
    return s;
}
inline std::vector<int> decode(const std::string& s,size_t count) {
    if(count>100 || s.size()!=9+3*count || s.compare(0,4,"WB1-")) return {};
    std::vector<int> v(count);
    for(size_t i=0;i<count*3;i++) {
        const char c=s[4+i];
        const int d=c>='0'&&c<='9'?c-'0':c>='A'&&c<='F'?c-'A'+10:-1;
        if(d<0) return {};
        v[i/3]=v[i/3]*16+d;
    }
    if(encode(v)!=s) return {};
    return v;
}
}
