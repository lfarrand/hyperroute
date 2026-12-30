// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bench_multimodal_diag.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::bench_diag {
namespace {
using Matrix = std::array<double, 9>;
constexpr double infinity = std::numeric_limits<double>::infinity();

bool finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

double denominator(const Matrix& h, Vec2 p) { return h[6]*p.x + h[7]*p.y + h[8]; }

Vec2 map_point(const Matrix& h, Vec2 p) {
    const double w = denominator(h,p);
    return {(h[0]*p.x+h[1]*p.y+h[2])/w, (h[3]*p.x+h[4]*p.y+h[5])/w};
}

Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix out{};
    for(int i=0;i<3;++i)
        for(int j=0;j<3;++j)
            for(int k=0;k<3;++k) out[3*i+j]+=a[3*i+k]*b[3*k+j];
    return out;
}

// One-sided Jacobi SVD. Rotate A itself, avoiding the squared condition
// number of A^T A. Column order and sweep limit are fixed even for ties.
template<std::size_t N>
struct Svd {
    using Row = std::array<double,N>;
    std::vector<Row> a;
    std::array<Row,N> v{};
    Row square{};
    bool solve() {
        for(std::size_t i=0;i<N;++i) v[i][i]=1;
        for(int sweep=0;sweep<64;++sweep) {
            bool changed=false;
            for(std::size_t i=0;i<N;++i) for(std::size_t j=i+1;j<N;++j) {
                double x=0,y=0,z=0;
                for(const auto& r:a) {
                    x+=r[i]*r[i]; y+=r[j]*r[j]; z+=r[i]*r[j];
                }
                if(std::abs(z)<=1e-14*std::sqrt(x*y) || std::min(x,y)<1e-30) continue;
                const double tau=(y-x)/(2*z);
                const double t=std::copysign(1.0,tau)/(std::abs(tau)+std::sqrt(1+tau*tau));
                const double c=1/std::sqrt(1+t*t), s=c*t;
                auto rotate=[&](Row& r) {
                    const double u=r[i];
                    r[i]=c*u-s*r[j]; r[j]=s*u+c*r[j];
                };
                for(auto& r:a) rotate(r);
                for(auto& r:v) rotate(r);
                changed=true;
            }
            if(!changed) {
                for(const auto& r:a) for(std::size_t i=0;i<N;++i) square[i]+=r[i]*r[i];
                return true;
            }
        }
        return false;
    }
};

struct Frame {
    Vec2 center{};
    double scale=0;
    Vec2 normalize(Vec2 p) const {return (p-center)*scale;}
    Matrix forward() const {return {scale,0,-center.x*scale,0,scale,-center.y*scale,0,0,1};}
    Matrix inverse() const {return {1/scale,0,center.x,0,1/scale,center.y,0,0,1};}
};

Frame frame(std::span<const Fiducial> points, Vec2 Fiducial::*member) {
    Frame f;
    for(const auto& p:points) f.center=f.center+p.*member;
    f.center=f.center*(1.0/points.size());
    double distance=0;
    for(const auto& p:points) distance+=norm(p.*member-f.center);
    if(distance>0) f.scale=std::sqrt(2.0)*points.size()/distance;
    return f;
}

// Minimize forward transfer error, fixing the largest coefficient instead
// of assuming h33 != 0. Backtracking never accepts a worse fit.
double error(const Matrix& h, std::span<const Fiducial> points) {
    double sum=0;
    for(const auto& p:points) {
        const Vec2 d=map_point(h,p.pixel)-p.mm;
        sum+=dot(d,d);
    }
    return sum;
}

bool refine(Matrix& h, std::span<const Fiducial> points) {
    const auto pivot=std::max_element(h.begin(),h.end(),[](double x,double y){return std::abs(x)<std::abs(y);});
    std::array<int,8> free{};
    for(int k=0,j=0;k<9;++k) if(&h[k]!=&*pivot) free[j++]=k;
    for(int step=0;step<12;++step) {
        Svd<8> jac;
        std::vector<double> rhs;
        for(const auto& p:points) {
            const auto [x,y]=p.pixel;
            const double w=denominator(h,p.pixel);
            if(std::abs(w)<1e-10) return false;
            const auto [u,v]=map_point(h,p.pixel);
            auto row=[&](const Matrix& gradient,double d) {
                auto& r=jac.a.emplace_back();
                for(int i=0;i<8;++i) r[i]=gradient[free[i]]/w;
                rhs.push_back(d);
            };
            row({x,y,1,0,0,0,-u*x,-u*y,-u},p.mm.x-u);
            row({0,0,0,x,y,1,-v*x,-v*y,-v},p.mm.y-v);
        }
        if(!jac.solve()) return false;
        const auto [lo,hi]=std::minmax_element(jac.square.begin(),jac.square.end());
        if(!(*lo>1e-16 * *hi)) return false;
        std::array<double,8> delta{};
        for(int i=0;i<8;++i) {
            double dot_product=0;
            for(std::size_t j=0;j<rhs.size();++j) dot_product+=jac.a[j][i]*rhs[j];
            for(int k=0;k<8;++k) delta[k]+=jac.v[k][i]*(dot_product/jac.square[i]);
        }
        const double before=error(h,points);
        bool improved=false;
        for(double scale=1;scale>=1.0/128;scale*=0.5) {
            Matrix candidate=h;
            for(int k=0;k<8;++k) candidate[free[k]]+=delta[k]*scale;
            if(error(candidate,points)<before) {
                h=candidate; improved=true; break;
            }
        }
        if(!improved) break;
    }
    return true;
}
} // namespace

std::optional<Vec2> Registration::project(Vec2 pixel) const {
    if(status!=RegistrationStatus::Aligned || !(denominator(h_,pixel)>0)) return {};
    const Vec2 mm=map_point(h_,pixel);
    if(!finite(mm)) return {};
    return mm;
}

Registration register_image(std::span<const Fiducial> points,double limit) {
    Registration result;
    result.residuals_mm.assign(points.size(),infinity);
    if(points.size()<4) return result;
    const Frame from=frame(points,&Fiducial::pixel), to=frame(points,&Fiducial::mm);
    if(!(from.scale>0 && to.scale>0 && std::isfinite(from.scale) && std::isfinite(to.scale))) return result;
    Svd<9> dlt;
    std::vector<Fiducial> normalized;
    for(const auto& p:points) {
        const Vec2 a=from.normalize(p.pixel), b=to.normalize(p.mm);
        normalized.push_back({a,b});
        dlt.a.push_back({a.x,a.y,1,0,0,0,-b.x*a.x,-b.x*a.y,-b.x});
        dlt.a.push_back({0,0,0,a.x,a.y,1,-b.y*a.x,-b.y*a.y,-b.y});
    }
    if(!dlt.solve()) return result;
    auto values=dlt.square;
    const auto axis=std::min_element(values.begin(),values.end())-values.begin();
    std::sort(values.begin(),values.end());
    // Require eight independent constraints and a separated null direction.
    if(!(values[1]>1e-16*values[8] && values[0]<0.99*values[1])) return result;
    Matrix h{};
    for(int k=0;k<9;++k) h[k]=dlt.v[k][axis];
    if(!refine(h,normalized)) return result;
    const double det=h[0]*(h[4]*h[8]-h[5]*h[7])-h[1]*(h[3]*h[8]-h[5]*h[6])+h[2]*(h[3]*h[7]-h[4]*h[6]);
    if(std::abs(det)<1e-10) return result;
    if(h[8]<0) for(double& v:h) v=-v;
    result.h_=multiply(to.inverse(),multiply(h,from.forward()));
    double sum=0,peak=0;
    bool same_side=true;
    for(std::size_t i=0;i<points.size();++i) {
        const auto& p=points[i];
        same_side &= denominator(result.h_,p.pixel)>1e-10;
        const double d=norm(map_point(result.h_,p.pixel)-p.mm);
        if(!std::isfinite(d)) return result;
        result.residuals_mm[i]=d;
        peak=std::max(peak,d);
        sum+=d*d;
    }
    result.max_residual_mm=peak;
    result.rms_residual_mm=std::sqrt(sum/points.size());
    if(same_side && std::isfinite(limit) && peak<=limit) result.status=RegistrationStatus::Aligned;
    return result;
}

