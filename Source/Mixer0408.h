#pragma once
#include <array>
#include <cmath>
#include <algorithm>
namespace lb::mixer {
struct PeakEq {
    double b0=1,b1=0,b2=0,a1=0,a2=0;
    std::array<double,2> z1{},z2{};
    bool configure(double rate,double hz,double db,double q) noexcept {
        if(!std::isfinite(rate)||rate<8000||rate>192000||!std::isfinite(hz)||hz<20||hz>=rate*.49||
           !std::isfinite(db)||std::abs(db)>18||!std::isfinite(q)||q<.1||q>20)return false;
        if(db==0){b0=1;b1=b2=a1=a2=0;reset();return true;}
        const double w=6.283185307179586*hz/rate,A=std::pow(10.,db/40.),alpha=std::sin(w)/(2*q),d=1+alpha/A;
        b0=(1+alpha*A)/d;b1=-2*std::cos(w)/d;b2=(1-alpha*A)/d;a1=b1;a2=(1-alpha/A)/d;
        return true;
    }
    void reset() noexcept {z1.fill(0);z2.fill(0);}
    float process(int ch,float x) noexcept {
        if(ch<0||ch>1)return 0;
        const double y=b0*x+z1[ch];
        z1[ch]=b1*x-a1*y+z2[ch];z2[ch]=b2*x-a2*y;
        return static_cast<float>(y);
    }
};
}
