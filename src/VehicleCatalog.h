#pragma once
#include <string>
#include <cstdint>
#include <fstream>
#include <filesystem>
#include <map>
#include <cstring>
#include <charconv>
namespace wb::cars {
// Low half of MurmurHash3 x64/128, seed zero, on little-endian Windows.
inline uint64_t key(std::string name) {
    for(char& c:name)if(c>='A'&&c<='Z')c+=32;
    auto rot=[](uint64_t x,int n){return (x<<n)|(x>>(64-n));};
    constexpr uint64_t a=0x87c37b91114253d5ULL,b=0x4cf5ad432745937fULL;
    uint64_t x=0,y=0;
    for(size_t i=0;i<name.size();i+=16){
        auto n=name.size()-i;
        uint64_t l=0,h=0;
        std::memcpy(&l,name.data()+i,n<8?n:8);
        if(n>8)std::memcpy(&h,name.data()+i+8,n<16?n-8:8);
        x^=rot(l*a,31)*b;
        if(n>=16)x=(rot(x,27)+y)*5+0x52dce729;
        y^=rot(h*b,33)*a;
        if(n>=16)y=(rot(y,31)+x)*5+0x38495ab5;
    }
    x^=name.size();y^=name.size();x+=y;y+=x;
    auto mix=[](uint64_t v){
        v=(v^(v>>33))*0xff51afd7ed558ccdULL;
        v=(v^(v>>33))*0xc4ceb9fe1a85ec53ULL;
        return v^(v>>33);
    };
    return mix(x)+mix(y);
}
enum class Kind {unknown,road,excluded};
struct Catalog {
    std::map<uint64_t,Kind> models;
    explicit Catalog(const std::filesystem::path& path) {
        std::ifstream file(path);
        std::string row;
        for(int i=0;i<4096&&std::getline(file,row);++i) add(row);
    }
    void add(const std::string& row){
        const auto p=row.find('|');
        if(row.empty()||row[0]=='#'||p==std::string::npos||row.size()>180)return;
        const auto q=row.find('|',p+1);
        auto name=row.substr(p+1,q-p-1),category=row.substr(0,p);
        if(name.empty())return;
        uint64_t id=key(name);
        if(q!=std::string::npos){
            if(row.compare(q+1,2,"0x")!=0)return;
            auto end=row.data()+row.size();
            auto r=std::from_chars(row.data()+q+3,end,id,16);
            if(r.ec!=std::errc{}||r.ptr!=end)return;
        }
        if(!id)return;
        for(auto s:{"Boats","Helicopters","Motorcycles & Bicycles","Planes","Trailers & Trains"})
            if(category==s)models[id]=Kind::excluded;
        for(auto s:{"Coupes & Sedans","Muscle","Sports","Sports Classics","Super","SUVs & Pickups","Vans & Buses"})
            if(category==s)models.emplace(id,Kind::road);
    }
    Kind lookup(uint64_t id)const{
        auto it=models.find(id);
        return it==models.end()?Kind::unknown:it->second;
    }
};
// Stock upshifts describe game behaviour only. Never feed this into mode selection.
struct Observation {
    uint64_t model=0,last=0,since=0;
    int stable=0,candidate=0,shifts=0;
    bool step(uint64_t now,uint64_t id,int gear,bool stock){
        if(!stock||!id||id!=model||now<last||now-last>500){
            *this={};
            if(!stock||!id)return false;
            model=id;
        }
        last=now;
        if(gear!=candidate){candidate=gear;since=now;}
        if(now-since<300)return false;
        if(gear<=0){stable=0;return false;}
        bool up=stable>0&&gear==stable+1;
        stable=gear;
        return up&&shifts<2&&++shifts==2;
    }
};
}
