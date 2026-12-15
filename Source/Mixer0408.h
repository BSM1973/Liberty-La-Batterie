#pragma once
#include <array>
#include <cmath>
#include <algorithm>
namespace lb::mixer {
struct PeakEq {
    double b0=1,b1=0,b2=0,a1=0,a2=0;
    std::array<double,2> z1{},z2{};
    std::array<double,5> target{1,0,0,0,0};
    int remaining=0;bool configured=false;
    bool configure(double rate,double hz,double db,double q) noexcept {
        if(!std::isfinite(rate)||rate<8000||rate>192000||!std::isfinite(hz)||hz<20||hz>=rate*.49||
           !std::isfinite(db)||std::abs(db)>18||!std::isfinite(q)||q<.1||q>20)return false;
        if(db==0){target={1,0,0,0,0};if(!configured){b0=1;b1=b2=a1=a2=0;configured=true;}else remaining=std::max(1,int(rate*.01));return true;}
        const double w=6.283185307179586*hz/rate,A=std::pow(10.,db/40.),alpha=std::sin(w)/(2*q),d=1+alpha/A;
        target={(1+alpha*A)/d,-2*std::cos(w)/d,(1-alpha*A)/d,-2*std::cos(w)/d,(1-alpha/A)/d};
        if(!configured){b0=target[0];b1=target[1];b2=target[2];a1=target[3];a2=target[4];configured=true;remaining=0;}
        else remaining=std::max(1,int(rate*.01));
        return true;
    }
    void reset() noexcept {z1.fill(0);z2.fill(0);configured=false;remaining=0;}
    void advance() noexcept {if(remaining>0){const double n=remaining--;b0+=(target[0]-b0)/n;b1+=(target[1]-b1)/n;b2+=(target[2]-b2)/n;a1+=(target[3]-a1)/n;a2+=(target[4]-a2)/n;}}
    float process(int ch,float x) noexcept {
        if(ch<0||ch>1)return 0;
        if(ch==0)advance(); // stereo calls must be interleaved L/R
        const double y=b0*x+z1[ch];
        z1[ch]=b1*x-a1*y+z2[ch];z2[ch]=b2*x-a2*y;
        return static_cast<float>(y);
    }
};
}
